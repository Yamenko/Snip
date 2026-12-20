// snip — менеджер сниппетов.
// Автономный тест хранилища SnippetStore (без UI): запускается через ctest
// или напрямую. Использует временный файл БД и удаляет его после проверок.

#include "SnippetStore.h"
#include "Transfer.h"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

// Мягкая проверка: не прерывает тест, чтобы увидеть все расхождения сразу.
#define CHECK(condition)                                                           \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(condition)) {                                                        \
            ++g_failures;                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                          \
    } while (false)

bool hasTag(const Snippet& snippet, const std::string& tag) {
    for (const std::string& current : snippet.tags) {
        if (current == tag) {
            return true;
        }
    }
    return false;
}

bool hasBookmark(const std::vector<Bookmark>& bookmarks, int id, const std::string& name) {
    for (const Bookmark& b : bookmarks) {
        if (b.id == id && b.name == name) {
            return true;
        }
    }
    return false;
}

void removeDbFiles(const std::filesystem::path& db_path) {
    std::error_code ec;
    const std::string base = db_path.string();
    std::filesystem::remove(db_path, ec);
    std::filesystem::remove(base + "-journal", ec);
    std::filesystem::remove(base + "-wal", ec);
    std::filesystem::remove(base + "-shm", ec);
}

// Создаёт БД старого формата (без колонки position) для проверки миграции.
void createLegacyDb(const std::filesystem::path& db_path) {
    sqlite3* db = nullptr;
    if (sqlite3_open(db_path.string().c_str(), &db) != SQLITE_OK) {
        sqlite3_close(db);
        return;
    }
    const char* sql =
        "CREATE TABLE snippets (id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, "
        "body TEXT NOT NULL, created_at INTEGER, last_used INTEGER, use_count INTEGER DEFAULT 0);"
        "CREATE TABLE tags (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT UNIQUE);"
        "CREATE TABLE snippet_tags (snippet_id INTEGER, tag_id INTEGER, "
        "FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE, "
        "FOREIGN KEY(tag_id) REFERENCES tags(id) ON DELETE CASCADE);"
        "INSERT INTO snippets(title, body, created_at, last_used, use_count) "
        "VALUES ('Legacy', 'echo legacy', 1, 0, 0);";
    sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
}

} // namespace

int main() {
    namespace fs = std::filesystem;

    const fs::path db_path = fs::temp_directory_path() / "snip_store_test.db";
    removeDbFiles(db_path);
    createLegacyDb(db_path);

    // --- Проверки до инициализации ---
    {
        SnippetStore closed;
        CHECK(!closed.isOpen());
        CHECK(closed.add("Title", "body", {}) == -1);
        CHECK(closed.search("x").empty());
        CHECK(!closed.lastError().empty());
        CHECK(closed.getSetting("key", "def") == "def");
        CHECK(!closed.setSetting("key", "value"));
        CHECK(!closed.addLog("x", "y"));
        CHECK(closed.countLogs(false) == 0);
        CHECK(closed.getLogs(0, 10, false).empty());
    }

    SnippetStore store;
    CHECK(store.init(db_path.string()));
    CHECK(store.isOpen());
    CHECK(store.lastError().empty());

    // --- Миграция старой БД: добавляется колонка position, данные сохраняются ---
    {
        const std::vector<Snippet> legacy = store.getAll();
        CHECK(legacy.size() == 1);
        if (legacy.size() == 1) {
            CHECK(legacy[0].title == "Legacy");
            CHECK(legacy[0].body == "echo legacy");
        }
        CHECK(!legacy.empty() && store.remove(legacy[0].id));
    }

    // --- Валидация входных данных ---
    CHECK(store.add("", "echo hi", {}) == -1);
    CHECK(store.add("   ", "echo hi", {}) == -1);
    CHECK(store.add("Без тела", "", {}) == -1);
    CHECK(!store.lastError().empty());

    // --- Добавление сниппетов ---
    // Теги с пробелами, пустым элементом и дубликатом должны нормализоваться.
    const int id1 = store.add("Grep TODO", "grep -rn 'TODO' .", {"linux", " grep ", "", "linux"});
    CHECK(id1 > 0);
    CHECK(store.lastError().empty());

    const int id2 = store.add("Git status", "git status -sb", {"git"});
    CHECK(id2 > 0);

    const int id3 = store.add("Поиск файлов", "find . -name '*.cpp'", {"linux", "find"});
    CHECK(id3 > 0);
    CHECK(id1 != id2 && id2 != id3 && id1 != id3);

    // --- getAll: ручной порядок (новые сниппеты добавляются в конец) ---
    std::vector<Snippet> all = store.getAll();
    CHECK(all.size() == 3);
    if (all.size() == 3) {
        CHECK(all[0].id == id1);
        CHECK(all[0].title == "Grep TODO");
        CHECK(all[0].body == "grep -rn 'TODO' .");
        CHECK(all[0].use_count == 0);
        CHECK(all[0].created_at > 0);
        CHECK(all[0].last_used == 0);
        CHECK(all[0].tags.size() == 2);
        CHECK(hasTag(all[0], "grep"));
        CHECK(hasTag(all[0], "linux"));

        CHECK(all[1].id == id2);
        CHECK(all[1].tags.size() == 1);
        CHECK(hasTag(all[1], "git"));

        CHECK(all[2].id == id3);
        CHECK(all[2].title == "Поиск файлов");
        CHECK(all[2].body == "find . -name '*.cpp'");
        CHECK(all[2].tags.size() == 2);
        CHECK(hasTag(all[2], "linux"));
        CHECK(hasTag(all[2], "find"));
    }

    // --- search: название, тело, регистр (ASCII и кириллица), пустой запрос ---
    {
        std::vector<Snippet> r = store.search("git");
        CHECK(r.size() == 1);
        if (r.size() == 1) {
            CHECK(r[0].id == id2);
            CHECK(r[0].tags.size() == 1);
        }

        r = store.search("GIT");
        CHECK(r.size() == 1 && r[0].id == id2);

        r = store.search("status -sb");
        CHECK(r.size() == 1 && r[0].id == id2);

        r = store.search("grep");
        CHECK(r.size() == 1 && r[0].id == id1);

        r = store.search("find");
        CHECK(r.size() == 1 && r[0].id == id3);

        // Кириллица: запрос в нижнем и верхнем регистре должен найти «Поиск файлов».
        r = store.search("поиск");
        CHECK(r.size() == 1 && r[0].id == id3);

        r = store.search("ПОИСК");
        CHECK(r.size() == 1 && r[0].id == id3);

        r = store.search("ФАЙЛОВ");
        CHECK(r.size() == 1 && r[0].id == id3);

        // Спецсимволы LIKE не должны работать как шаблоны (поиск идёт по подстроке).
        CHECK(store.search("%").empty());
        CHECK(store.search("_").empty());

        CHECK(store.search("нет-такого").empty());
        CHECK(store.lastError().empty());

        // Пустой запрос = все сниппеты.
        CHECK(store.search("").size() == 3);
    }

    // --- Настройки key-value (параметры окна и т.п.) ---
    CHECK(store.setSetting("window_x", "-100"));
    CHECK(store.setSetting("window_width", "1024"));
    CHECK(store.setSetting("window_width", "800")); // перезапись значения
    CHECK(store.getSetting("window_width", "0") == "800");
    CHECK(store.getSetting("missing", "fallback") == "fallback");

    // --- Переоткрытие БД: данные сохраняются, схема создаётся идемпотентно ---
    CHECK(store.init(db_path.string()));
    CHECK(store.isOpen());
    CHECK(store.lastError().empty());
    CHECK(store.getAll().size() == 3);
    CHECK(store.getSetting("window_width", "0") == "800");
    CHECK(store.getSetting("window_x", "") == "-100");

    // --- Повторное использование существующего тега ---
    const int id4 = store.add("Second linux", "uname -a", {"linux", "linux"});
    CHECK(id4 > 0);
    {
        const std::vector<Snippet> r = store.search("uname");
        CHECK(r.size() == 1);
        if (r.size() == 1) {
            CHECK(r[0].id == id4);
            CHECK(r[0].tags.size() == 1);
            CHECK(hasTag(r[0], "linux"));
        }
    }

    // --- Счётчик использований (ручной порядок при этом не меняется) ---
    CHECK(store.incrementUse(id2));
    CHECK(store.incrementUse(id2));
    CHECK(store.incrementUse(id3));
    CHECK(!store.incrementUse(999999));
    CHECK(!store.lastError().empty());
    {
        const std::vector<Snippet> ordered = store.getAll();
        CHECK(ordered.size() == 4);
        if (ordered.size() == 4) {
            CHECK(ordered[0].id == id1 && ordered[0].use_count == 0);
            CHECK(ordered[1].id == id2 && ordered[1].use_count == 2 && ordered[1].last_used > 0);
            CHECK(ordered[2].id == id3 && ordered[2].use_count == 1);
            CHECK(ordered[3].id == id4 && ordered[3].use_count == 0);
        }
    }

    // --- Редактирование: меняются название, тело и теги ---
    CHECK(store.update(id1, "Grep FIXME", "grep -rn 'FIXME' .", {"grep", "fixme", "grep"}));
    CHECK(store.search("TODO").empty());
    CHECK(store.search("FIXME").size() == 1);
    {
        const std::vector<Snippet> r = store.search("GreP");
        CHECK(r.size() == 1);
        if (r.size() == 1) {
            CHECK(r[0].id == id1);
            CHECK(r[0].tags.size() == 2);
            CHECK(hasTag(r[0], "grep") && hasTag(r[0], "fixme"));
            CHECK(!hasTag(r[0], "linux"));
        }
    }
    CHECK(!store.update(999999, "Title", "body", {}));
    CHECK(!store.update(id1, "", "body", {}));

    // --- Удаление ---
    CHECK(store.remove(id4));
    CHECK(store.search("uname").empty());
    CHECK(!store.remove(id4));
    CHECK(store.remove(id3));
    CHECK(store.search("ФАЙЛОВ").empty());
    {
        const std::vector<Snippet> left = store.getAll();
        CHECK(left.size() == 2);
        if (left.size() == 2) {
            CHECK(left[0].id == id1);
            CHECK(left[1].id == id2);
        }
    }

    // --- Закладки (именованные коллекции сниппетов) ---
    {
        std::vector<Bookmark> bms = store.getBookmarks();
        CHECK(bms.size() == 1);
        CHECK(!bms.empty() && bms[0].name == "Общие");
        const int b_default = bms.empty() ? 0 : bms[0].id;

        CHECK(store.addBookmark("   ") == -1);
        const int b_git = store.addBookmark("Git");
        const int b_linux = store.addBookmark("Linux");
        CHECK(b_git > 0 && b_linux > 0 && b_git != b_linux &&
              b_git != b_default && b_linux != b_default);
        CHECK(store.addBookmark("Git") == -1); // дубликат названия
        CHECK(!store.lastError().empty());

        CHECK(store.renameBookmark(b_linux, "Система"));
        CHECK(!store.renameBookmark(b_linux, "Git")); // дубликат названия
        CHECK(!store.renameBookmark(999999, "Другая"));
        bms = store.getBookmarks();
        CHECK(bms.size() == 3);
        CHECK(hasBookmark(bms, b_linux, "Система"));

        // Новый сниппет сразу попадает в указанную закладку.
        const int sid = store.add("ls", "ls -la", {"linux"}, b_linux);
        CHECK(sid > 0);
        const std::vector<Snippet> in_linux = store.getBookmarkSnippets(b_linux, "");
        CHECK(in_linux.size() == 1);
        if (in_linux.size() == 1) {
            CHECK(in_linux[0].id == sid);
            CHECK(in_linux[0].body == "ls -la");
        }
        CHECK(store.getBookmarkSnippets(b_linux, "ls -la").size() == 1);
        CHECK(store.getBookmarkSnippets(b_linux, "нет-такого").empty());
        CHECK(store.getBookmarkSnippets(b_git, "").empty());
        CHECK(store.getBookmarkSnippets(b_default, "").empty());

        // Второй сниппет и ручной порядок (как после перетаскивания).
        const int sid2 = store.add("pwd", "pwd", {}, b_linux);
        CHECK(sid2 > 0);
        {
            const std::vector<Snippet> two = store.getBookmarkSnippets(b_linux, "");
            CHECK(two.size() == 2);
            if (two.size() == 2) {
                CHECK(two[0].id == sid);
                CHECK(two[1].id == sid2);
            }
        }
        CHECK(store.reorderBookmark(b_linux, {sid2, sid}));
        {
            const std::vector<Snippet> reordered = store.getBookmarkSnippets(b_linux, "");
            CHECK(reordered.size() == 2);
            if (reordered.size() == 2) {
                CHECK(reordered[0].id == sid2);
                CHECK(reordered[1].id == sid);
            }
        }
        CHECK(!store.reorderBookmark(b_git, {sid})); // sid не входит в закладку Git
        CHECK(store.getAll().size() == 4);           // sid2 + sid + id2 + id1

        // Привязка к несуществующей закладке — ошибка и откат транзакции.
        CHECK(store.add("bad", "bad", {}, 999999) == -1);
        CHECK(store.search("bad").empty());

        // Удаление закладки переносит её сниппеты в другую закладку.
        CHECK(store.removeBookmark(b_linux));
        CHECK(!store.removeBookmark(b_linux));
        CHECK(store.getBookmarkSnippets(b_linux, "").empty());
        const std::vector<Snippet> moved = store.getBookmarkSnippets(b_default, "ls -la");
        CHECK(moved.size() == 1 && moved[0].id == sid);
        {
            const std::vector<Snippet> moved_all = store.getBookmarkSnippets(b_default, "");
            CHECK(moved_all.size() == 2);
            if (moved_all.size() == 2) {
                CHECK(moved_all[0].id == sid2);
                CHECK(moved_all[1].id == sid);
            }
        }

        // Последнюю закладку удалить нельзя.
        CHECK(store.removeBookmark(b_git));
        CHECK(!store.removeBookmark(b_default));
        CHECK(store.getBookmarks().size() == 1);
    }

    // --- Логи (таблица logs): время, уровень, действие, сообщение, ошибка ---
    {
        CHECK(store.addLog("add", "Добавлен сниппет A"));
        CHECK(store.addLog("copy", "Скопировано A"));
        CHECK(store.addLog("copy", "Ошибка копирования: БД недоступна", true));
        CHECK(store.countLogs(false) == 3);
        CHECK(store.countLogs(true) == 1);

        const std::vector<LogEntry> all_logs = store.getLogs(0, 10, false);
        CHECK(all_logs.size() == 3);
        if (all_logs.size() == 3) {
            CHECK(all_logs[0].message == "Ошибка копирования: БД недоступна");
            CHECK(all_logs[0].is_error);
            CHECK(all_logs[0].level == "ERROR");
            CHECK(all_logs[0].action == "copy");
            CHECK(all_logs[0].created_at > 0);
            CHECK(!all_logs[1].is_error && all_logs[1].level == "INFO");
            CHECK(all_logs[2].message == "Добавлен сниппет A");
            CHECK(all_logs[0].id > all_logs[1].id && all_logs[1].id > all_logs[2].id);
        }

        // Фильтр «только ошибки».
        const std::vector<LogEntry> errors = store.getLogs(0, 10, true);
        CHECK(errors.size() == 1 && errors[0].is_error);

        // Пагинация: новые сверху, offset/limit.
        const std::vector<LogEntry> page1 = store.getLogs(0, 2, false);
        const std::vector<LogEntry> page2 = store.getLogs(2, 2, false);
        CHECK(page1.size() == 2 && page2.size() == 1);
        if (page1.size() == 2 && page2.size() == 1) {
            CHECK(page1[0].message == "Ошибка копирования: БД недоступна");
            CHECK(page2[0].message == "Добавлен сниппет A");
        }
        CHECK(store.getLogs(10, 10, false).empty());
        CHECK(store.getLogs(-1, 10, false).empty());
        CHECK(store.getLogs(0, 0, false).empty());
    }

    // --- Экспорт/импорт JSON ---
    {
        const fs::path export_path = fs::temp_directory_path() / "snip_transfer_test.json";
        const fs::path import_db = fs::temp_directory_path() / "snip_store_import_test.db";
        std::error_code ec;
        fs::remove(export_path, ec);
        removeDbFiles(import_db);

        // Экспорт всех сниппетов.
        const transfer::ExportResult exported = transfer::exportJson(store, export_path.string());
        CHECK(exported.ok);
        CHECK(exported.count == 4); // id1, id2, sid, sid2
        CHECK(exported.error.empty());
        CHECK(fs::exists(export_path));

        // Повторный импорт в ту же БД: дубликаты (title+body) пропускаются.
        const transfer::ImportResult duplicate = transfer::importJson(store, export_path.string());
        CHECK(duplicate.ok);
        CHECK(duplicate.added == 0);
        CHECK(duplicate.skipped == 4);
        CHECK(store.getAll().size() == 4);

        // Импорт в новую БД: сниппеты, теги, закладки и статистика восстанавливаются.
        {
            SnippetStore target;
            CHECK(target.init(import_db.string()));
            const transfer::ImportResult imported = transfer::importJson(target, export_path.string());
            CHECK(imported.ok);
            CHECK(imported.added == 4);
            CHECK(imported.skipped == 0);
            CHECK(imported.bookmarks_created == 0); // «Общие» уже создана при init
            CHECK(target.getAll().size() == 4);
            CHECK(target.getBookmarks().size() == 1);
            CHECK(target.getBookmarkSnippets(target.getBookmarks()[0].id, "").size() == 4);

            const std::vector<Snippet> git = target.search("git status -sb");
            CHECK(git.size() == 1);
            if (git.size() == 1) {
                CHECK(git[0].use_count == 2);
                CHECK(git[0].last_used > 0);
                CHECK(hasTag(git[0], "git"));
            }
            const std::vector<Snippet> fixme = target.search("FIXME");
            CHECK(fixme.size() == 1);
            if (fixme.size() == 1) {
                CHECK(fixme[0].tags.size() == 2);
                CHECK(hasTag(fixme[0], "grep") && hasTag(fixme[0], "fixme"));
            }
            CHECK(target.search("ls -la").size() == 1);
        }

        // Ошибки: нет файла / некорректный путь экспорта / битый JSON.
        {
            const transfer::ImportResult missing =
                transfer::importJson(store, (fs::temp_directory_path() / "snip_no_such_file.json").string());
            CHECK(!missing.ok);
            CHECK(!missing.error.empty());

            const transfer::ExportResult bad_export =
                transfer::exportJson(store, fs::temp_directory_path().string());
            CHECK(!bad_export.ok);
            CHECK(!bad_export.error.empty());

            const fs::path broken = fs::temp_directory_path() / "snip_broken_test.json";
            {
                std::ofstream f(broken, std::ios::binary | std::ios::trunc);
                f << "{ \"snippets\": [";
            }
            const transfer::ImportResult broken_result = transfer::importJson(store, broken.string());
            CHECK(!broken_result.ok);
            CHECK(!broken_result.error.empty());
            fs::remove(broken, ec);
        }

        fs::remove(export_path, ec);
        removeDbFiles(import_db);
    }

    // --- Закрытое хранилище ---
    store.close();
    CHECK(!store.isOpen());
    CHECK(store.add("Title", "body", {}) == -1);
    CHECK(!store.lastError().empty());

    // --- Некорректный путь: каталог вместо файла БД ---
    {
        SnippetStore bad;
        CHECK(!bad.init(fs::temp_directory_path().string()));
        CHECK(!bad.isOpen());
        CHECK(!bad.lastError().empty());
    }

    // --- Уборка временного файла ---
    removeDbFiles(db_path);

    if (g_failures == 0) {
        std::printf("SnippetStore: OK (%d проверок)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "SnippetStore: FAILED (%d из %d проверок)\n", g_failures, g_checks);
    return 1;
}
