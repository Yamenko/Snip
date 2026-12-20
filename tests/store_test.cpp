// snip — менеджер сниппетов.
// Автономный тест хранилища SnippetStore (без UI): запускается через ctest
// или напрямую. Использует временный файл БД и удаляет его после проверок.

#include "SnippetStore.h"
#include "Transfer.h"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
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
    std::filesystem::remove(db_path, ec);
    for (const char* suffix : {"-journal", "-wal", "-shm"}) {
        std::filesystem::path sidecar = db_path;
        sidecar += suffix;
        std::filesystem::remove(sidecar, ec);
    }
}

bool execSql(const std::filesystem::path& db_path, const std::string& sql) {
    sqlite3* db = nullptr;
    const std::string utf8_path = db_path.u8string();
    if (sqlite3_open(utf8_path.c_str(), &db) != SQLITE_OK) {
        std::fprintf(stderr, "SQL open failed: %s (%s)\n",
                     db != nullptr ? sqlite3_errmsg(db) : "no handle", utf8_path.c_str());
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return false;
    }
    char* message = nullptr;
    const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &message);
    if (rc != SQLITE_OK) {
        std::fprintf(stderr, "SQL setup failed: %s\n", message != nullptr ? message : sqlite3_errmsg(db));
    }
    sqlite3_free(message);
    return sqlite3_close(db) == SQLITE_OK && rc == SQLITE_OK;
}

bool writeFile(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    return static_cast<bool>(file);
}

int bookmarkId(SnippetStore& store, const std::string& name) {
    for (const Bookmark& bookmark : store.getBookmarks()) {
        if (bookmark.name == name) {
            return bookmark.id;
        }
    }
    return 0;
}

transfer::ImportResult importText(SnippetStore& store, const std::filesystem::path& path,
                                  const std::string& text) {
    if (!writeFile(path, text)) {
        transfer::ImportResult result;
        result.error = "Не удалось записать тестовый JSON";
        return result;
    }
    return transfer::importJson(store, path.u8string());
}

// Создаёт БД старого формата (без колонки position) для проверки миграции.
bool createLegacyDb(const std::filesystem::path& db_path) {
    return execSql(db_path,
        "CREATE TABLE snippets (id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, "
        "body TEXT NOT NULL, created_at INTEGER, last_used INTEGER, use_count INTEGER DEFAULT 0);"
        "CREATE TABLE tags (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT UNIQUE);"
        "CREATE TABLE snippet_tags (snippet_id INTEGER, tag_id INTEGER, "
        "FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE, "
        "FOREIGN KEY(tag_id) REFERENCES tags(id) ON DELETE CASCADE);"
        "INSERT INTO snippets(title, body, created_at, last_used, use_count) "
        "VALUES ('Legacy', 'echo legacy', 1, 0, 0);"
        "INSERT INTO tags(name) VALUES ('dup');"
        "INSERT INTO snippet_tags(snippet_id, tag_id) VALUES (1, 1), (1, 1);");
}

void testLegacyBookmarkMigration() {
    namespace fs = std::filesystem;
    const fs::path db_path = fs::temp_directory_path() / "snip_legacy_bookmarks_test.db";
    removeDbFiles(db_path);
    CHECK(execSql(db_path,
        "CREATE TABLE snippets (id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, "
        "body TEXT NOT NULL, created_at INTEGER, last_used INTEGER, use_count INTEGER DEFAULT 0, "
        "position INTEGER DEFAULT 0);"
        "CREATE TABLE bookmarks (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL UNIQUE, "
        "position INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE bookmark_snippets (bookmark_id INTEGER NOT NULL, snippet_id INTEGER NOT NULL, "
        "PRIMARY KEY(bookmark_id, snippet_id), "
        "FOREIGN KEY(bookmark_id) REFERENCES bookmarks(id) ON DELETE CASCADE, "
        "FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE);"
        "INSERT INTO snippets(id, title, body, created_at, last_used, use_count, position) VALUES "
        "(1, 'one', 'cmd1', 10, 0, 0, 0), (2, 'two', 'cmd2', 20, 0, 0, 1);"
        "INSERT INTO bookmarks(id, name, position) VALUES (1, 'A', 0), (2, 'B', 1);"
        "INSERT INTO bookmark_snippets(bookmark_id, snippet_id) VALUES (1, 2), (1, 1), (2, 1), (2, 2);"));
    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));
        CHECK(store.isOpen());
        const std::vector<Snippet> a = store.getBookmarkSnippets(1, "");
        const std::vector<Snippet> b = store.getBookmarkSnippets(2, "");
        CHECK(a.size() == 2 && b.size() == 2);
        if (a.size() == 2 && b.size() == 2) {
            CHECK(a[0].id == 1 && a[1].id == 2);
            CHECK(b[0].id == 1 && b[1].id == 2);
        }
        CHECK(store.reorderBookmark(1, {2, 1}));
        const std::vector<Snippet> a_after = store.getBookmarkSnippets(1, "");
        const std::vector<Snippet> b_after = store.getBookmarkSnippets(2, "");
        CHECK(a_after.size() == 2 && b_after.size() == 2);
        if (a_after.size() == 2 && b_after.size() == 2) {
            CHECK(a_after[0].id == 2 && a_after[1].id == 1);
            CHECK(b_after[0].id == 1 && b_after[1].id == 2);
        }
    }
    removeDbFiles(db_path);
}

void testImportAtomicityAndValidation() {
    namespace fs = std::filesystem;
    const fs::path db_path = fs::temp_directory_path() / "snip_import_validation_test.db";
    const fs::path json_path = fs::temp_directory_path() / "snip_import_validation_test.json";
    removeDbFiles(db_path);
    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));

        // Конверт должен явно определять поддерживаемый формат и версию.
        transfer::ImportResult result = importText(store, json_path,
            R"({"format":"other","version":1,"snippets":[]})");
        CHECK(!result.ok);
        CHECK(store.getAll().empty());
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":2,"snippets":[]})");
        CHECK(!result.ok);
        result = importText(store, json_path, R"({"snippets":[]})");
        CHECK(!result.ok);

        // BOM, экранирование, суррогатная пара emoji и нулевая статистика.
        const std::string utf8_bom = "\xEF\xBB\xBF";
        result = importText(store, json_path, utf8_bom +
            R"({"format":"snip-snippets","version":1,"bookmarks":["Новая"],"snippets":[{"title":"T \"кот\" \uD83D\uDE00","body":"line1\nline2\t\\","tags":["тег"],"bookmarks":["Новая"],"use_count":0,"created_at":0,"last_used":0}]})");
        CHECK(result.ok);
        CHECK(result.added == 1);
        CHECK(result.skipped == 0);
        CHECK(result.bookmarks_created == 1);
        const std::vector<Snippet> imported = store.getAll();
        CHECK(imported.size() == 1);
        if (imported.size() == 1) {
            CHECK(imported[0].title == "T \"кот\" \xF0\x9F\x98\x80");
            CHECK(imported[0].body == "line1\nline2\t\\");
            CHECK(imported[0].use_count == 0);
            CHECK(imported[0].created_at == 0);
            CHECK(imported[0].last_used == 0);
            CHECK(hasTag(imported[0], "тег"));
        }
        CHECK(store.getBookmarkSnippets(bookmarkId(store, "Новая"), "").size() == 1);

        // Одиночный суррогат заменяется на U+FFFD; следующий корректный escape
        // не должен теряться вместе с ним.
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":"\uDE00","body":"x"}]})");
        CHECK(result.ok && result.added == 1);
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":"\uD83D\u0041","body":"y"}]})");
        CHECK(result.ok && result.added == 1);
        const std::string replacement = "\xEF\xBF\xBD";
        CHECK(store.search("x").size() == 1);
        if (store.search("x").size() == 1) {
            CHECK(store.search("x")[0].title == replacement);
        }
        CHECK(store.search("y").size() == 1);
        if (store.search("y").size() == 1) {
            CHECK(store.search("y")[0].title == replacement + "A");
        }

        // Некорректный JSON: сырой UTF-8, ведущий ноль, дублирующийся ключ.
        std::string invalid_utf8 =
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":")";
        invalid_utf8.push_back(static_cast<char>(0xC3));
        invalid_utf8 += R"(","body":"x"}]})";
        const std::size_t count_before = store.getAll().size();
        result = importText(store, json_path, invalid_utf8);
        CHECK(!result.ok);
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":"z","body":"z","use_count":01}]})");
        CHECK(!result.ok);
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[],"snippets":[]})");
        CHECK(!result.ok);
        CHECK(store.getAll().size() == count_before);

        // Некорректные элементы пропускаются, а не обрывают весь импорт.
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[5,{"title":"   ","body":"bad"},{"title":"ok","body":"ok-body","bookmarks":[]}]})");
        CHECK(result.ok);
        CHECK(result.added == 1);
        CHECK(result.skipped == 2);
        CHECK(store.search("ok-body").size() == 1);

        // NUL внутри строк не делает разные заголовки/тела одним дубликатом.
        result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":"a\u0000b","body":"c"},{"title":"a","body":"b\u0000c"}]})");
        CHECK(result.ok);
        CHECK(result.added == 2);
        CHECK(result.skipped == 0);

        // Количество узлов ограничено: даже корректный по размеру JSON не
        // должен позволять исчерпать память миллионами пустых значений.
        std::string too_many_nodes =
            R"({"format":"snip-snippets","version":1,"snippets":[],"padding":[)";
        too_many_nodes.reserve(2 * 1024 * 1024 + 128);
        for (int i = 0; i < 1000000; ++i) {
            too_many_nodes += "0,";
        }
        too_many_nodes += "0]}";
        result = importText(store, json_path, too_many_nodes);
        CHECK(!result.ok);
        CHECK(result.error.find("Слишком много элементов JSON") != std::string::npos);

        // Файл больше допустимого не читается целиком.
        const fs::path huge_path = fs::temp_directory_path() / "snip_import_too_large_test.json";
        {
            std::ofstream huge(huge_path, std::ios::binary | std::ios::trunc);
            huge.seekp(64 * 1024 * 1024);
            huge.put('\0');
        }
        result = transfer::importJson(store, huge_path.u8string());
        CHECK(!result.ok);
        CHECK(result.error.find("слишком большой") != std::string::npos);
        fs::remove(huge_path);
    }
    removeDbFiles(db_path);

    // Сбой в середине импорта откатывает и закладки, и уже добавленные сниппеты.
    const fs::path rollback_db = fs::temp_directory_path() / "snip_import_rollback_test.db";
    removeDbFiles(rollback_db);
    {
        SnippetStore store;
        CHECK(store.init(rollback_db.u8string()));
        CHECK(execSql(rollback_db,
            "CREATE TRIGGER fail_import BEFORE INSERT ON snippets "
            "WHEN NEW.title = 'FAIL' BEGIN SELECT RAISE(ABORT, 'forced'); END;"));
        const transfer::ImportResult failed = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"bookmarks":["Лишняя"],"snippets":[{"title":"OK","body":"one","bookmarks":["Лишняя"],"tags":["tag"],"use_count":7,"created_at":5,"last_used":6},{"title":"FAIL","body":"two","bookmarks":["Лишняя"]},{"title":"Never","body":"three"}]})");
        CHECK(!failed.ok);
        CHECK(!failed.error.empty());
        CHECK(failed.added == 0);
        CHECK(failed.skipped == 0);
        CHECK(failed.bookmarks_created == 0);
        CHECK(store.getAll().empty());
        CHECK(store.getBookmarks().size() == 1);
        CHECK(bookmarkId(store, "Лишняя") == 0);

        // После отката БД пригодна для следующей операции.
        const transfer::ImportResult retried = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"snippets":[{"title":"Good","body":"after rollback"}]})");
        CHECK(retried.ok && retried.added == 1);
    }
    removeDbFiles(rollback_db);
    fs::remove(json_path);
}

void testDuplicateMembershipAndStats() {
    namespace fs = std::filesystem;
    const fs::path db_path = fs::temp_directory_path() / "snip_import_duplicate_membership_test.db";
    const fs::path json_path = fs::temp_directory_path() / "snip_import_duplicate_membership_test.json";
    removeDbFiles(db_path);
    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));
        const int general = bookmarkId(store, "Общие");
        const int existing_id = store.add("Title", "command", {"old-tag"}, general);
        CHECK(existing_id > 0);
        const transfer::ImportResult result = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"bookmarks":["Общие","Новая"],"snippets":[{"title":"Title","body":"command","tags":["new-tag"],"bookmarks":["Новая"],"use_count":99,"created_at":123,"last_used":456}]})");
        CHECK(result.ok);
        CHECK(result.added == 0);
        CHECK(result.skipped == 1);
        CHECK(result.bookmarks_created == 1);
        const int fresh = bookmarkId(store, "Новая");
        CHECK(fresh > 0);
        CHECK(store.getBookmarkSnippets(general, "").size() == 1);
        const std::vector<Snippet> added_to_fresh = store.getBookmarkSnippets(fresh, "");
        CHECK(added_to_fresh.size() == 1);
        if (added_to_fresh.size() == 1) {
            CHECK(added_to_fresh[0].id == existing_id);
            // Дубликат не перезаписывает содержимое и статистику оригинала.
            CHECK(added_to_fresh[0].use_count == 0);
            CHECK(added_to_fresh[0].created_at > 0);
            CHECK(hasTag(added_to_fresh[0], "old-tag"));
            CHECK(!hasTag(added_to_fresh[0], "new-tag"));
        }

        // Пустой bookmarks[] у дубликата не должен принудительно добавлять его
        // в закладку по умолчанию: иначе повторный импорт меняет членство.
        const int unassigned_id = store.add("Unassigned", "no bookmark", {});
        CHECK(unassigned_id > 0);
        const std::size_t bookmarks_before = store.getBookmarks().size();
        const transfer::ImportResult empty_membership = importText(store, json_path,
            R"({"format":"snip-snippets","version":1,"bookmarks":[],"snippets":[{"title":"Unassigned","body":"no bookmark","bookmarks":[]}]})");
        CHECK(empty_membership.ok);
        CHECK(empty_membership.added == 0);
        CHECK(empty_membership.skipped == 1);
        CHECK(empty_membership.bookmarks_created == 0);
        CHECK(store.getBookmarks().size() == bookmarks_before);
        CHECK(store.getBookmarkSnippets(general, "").size() == 1);
        CHECK(store.getBookmarkSnippets(fresh, "").size() == 1);
    }
    removeDbFiles(db_path);
    fs::remove(json_path);
}

void testNestedTransactions() {
    namespace fs = std::filesystem;
    const fs::path db_path = fs::temp_directory_path() / "snip_nested_transaction_test.db";
    removeDbFiles(db_path);
    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));
        const int bookmark = bookmarkId(store, "Общие");
        const bool outer = store.runInTransaction([&]() -> bool {
            CHECK(store.add("A", "a", {}, bookmark) > 0);
            const bool inner = store.runInTransaction([]() -> bool { return false; });
            CHECK(!inner);
            // После отмены вложенной операции внешняя транзакция rollback-only:
            // новая запись не должна открыть и закоммитить свою транзакцию.
            CHECK(store.add("C", "c", {}, bookmark) == -1);
            CHECK(!store.lastError().empty());
            return true;
        });
        CHECK(!outer);
        CHECK(store.getAll().empty());
        CHECK(store.getBookmarkSnippets(bookmark, "").empty());

        // После отката хранилище снова принимает обычные и вложенные операции.
        const bool committed = store.runInTransaction([&]() -> bool {
            if (store.add("D", "d", {}, bookmark) <= 0) {
                return false;
            }
            return store.runInTransaction([&]() -> bool {
                return store.add("E", "e", {}, bookmark) > 0;
            });
        });
        CHECK(committed);
        CHECK(store.search("d").size() == 1);
        CHECK(store.search("e").size() == 1);
        CHECK(store.getBookmarkSnippets(bookmark, "").size() == 2);
    }
    removeDbFiles(db_path);
}

void testUtf8PathsAndAtomicExport() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / fs::u8path("snip_тест_导出");
    fs::remove_all(base, ec);
    CHECK(fs::create_directories(base, ec));
    const fs::path export_path = base / fs::u8path("экспорт сниппетов.json");
    {
        SnippetStore source;
        CHECK(source.init((base / fs::u8path("вложенная") / "база.db").u8string()));
        CHECK(source.isOpen());
        CHECK(source.add("Заголовок", "эхо привет", {"тег"}, bookmarkId(source, "Общие")) > 0);

        CHECK(writeFile(export_path, "старое содержимое"));
        const transfer::ExportResult exported = transfer::exportJson(source, export_path.u8string());
        CHECK(exported.ok);
        CHECK(exported.count == 1);
        {
            std::ifstream file(export_path, std::ios::binary);
            const std::string content((std::istreambuf_iterator<char>(file)),
                                      std::istreambuf_iterator<char>());
            CHECK(content.find("\"format\": \"snip-snippets\"") != std::string::npos);
            CHECK(content.find("эхо привет") != std::string::npos);
        }
        fs::path temporary = export_path;
        temporary += ".tmp";
        CHECK(!fs::exists(temporary));

        // Если временный файл открыть нельзя, старый экспорт остаётся целым.
        CHECK(writeFile(export_path, "старое содержимое"));
        CHECK(fs::create_directory(temporary, ec));
        const transfer::ExportResult failed = transfer::exportJson(source, export_path.u8string());
        CHECK(!failed.ok);
        CHECK(!failed.error.empty());
        {
            std::ifstream old_file(export_path, std::ios::binary);
            const std::string old_content((std::istreambuf_iterator<char>(old_file)),
                                          std::istreambuf_iterator<char>());
            CHECK(old_content == "старое содержимое");
        }
        CHECK(fs::remove(temporary, ec));
        // После устранения причины сбоя экспорт снова заменяет старый файл.
        CHECK(transfer::exportJson(source, export_path.u8string()).ok);

        SnippetStore target;
        CHECK(target.init((base / fs::u8path("приём") / "база2.db").u8string()));
        CHECK(target.isOpen());
        const transfer::ImportResult imported = transfer::importJson(target, export_path.u8string());
        CHECK(imported.ok);
        CHECK(imported.added == 1);
        CHECK(target.search("привет").size() == 1);
    }
    fs::remove_all(base, ec);
}

} // namespace

int main() {
    namespace fs = std::filesystem;

    const fs::path db_path = fs::temp_directory_path() / "snip_store_regression.db";
    removeDbFiles(db_path);
    CHECK(createLegacyDb(db_path));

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
            // Дубликат старой связи не должен ломать создание уникального индекса.
            CHECK(legacy[0].tags.size() == 1);
            CHECK(hasTag(legacy[0], "dup"));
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
        CHECK(store.linkBookmark(b_git, sid));
        CHECK(store.linkBookmark(b_git, sid)); // повторная привязка идемпотентна
        CHECK(!store.linkBookmark(999999, sid));
        CHECK(!store.linkBookmark(b_git, 999999));

        // Второй сниппет и ручной порядок (как после перетаскивания).
        const int sid2 = store.add("pwd", "pwd", {}, b_linux);
        CHECK(sid2 > 0);
        CHECK(store.linkBookmark(b_git, sid2));
        {
            const std::vector<Snippet> two = store.getBookmarkSnippets(b_linux, "");
            CHECK(two.size() == 2);
            if (two.size() == 2) {
                CHECK(two[0].id == sid);
                CHECK(two[1].id == sid2);
            }
        }
        {
            // Вторая закладка имеет собственный порядок: привязка добавляет в конец.
            const std::vector<Snippet> git = store.getBookmarkSnippets(b_git, "");
            CHECK(git.size() == 2);
            if (git.size() == 2) {
                CHECK(git[0].id == sid);
                CHECK(git[1].id == sid2);
            }
        }
        // Неполный список, дубликаты и пустой список для чужой/несуществующей
        // закладки отклоняются, ничего не меняя.
        CHECK(!store.reorderBookmark(b_linux, {sid}));
        CHECK(!store.reorderBookmark(b_linux, {sid, sid}));
        CHECK(!store.reorderBookmark(999999, {}));
        CHECK(!store.reorderBookmark(b_git, {sid}));
        CHECK(store.reorderBookmark(b_linux, {sid2, sid}));
        {
            const std::vector<Snippet> reordered = store.getBookmarkSnippets(b_linux, "");
            CHECK(reordered.size() == 2);
            if (reordered.size() == 2) {
                CHECK(reordered[0].id == sid2);
                CHECK(reordered[1].id == sid);
            }
        }
        {
            // Перестановка в Linux не затронула порядок тех же сниппетов в Git.
            const std::vector<Snippet> git = store.getBookmarkSnippets(b_git, "");
            CHECK(git.size() == 2);
            if (git.size() == 2) {
                CHECK(git[0].id == sid);
                CHECK(git[1].id == sid2);
            }
        }
        CHECK(store.getAll().size() == 4); // sid2 + sid + id2 + id1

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

    // --- Регрессии: независимый порядок закладок, миграция, атомарный импорт,
    // UTF-8 пути и атомарная замена файла экспорта ---
    testLegacyBookmarkMigration();
    testImportAtomicityAndValidation();
    testDuplicateMembershipAndStats();
    testNestedTransactions();
    testUtf8PathsAndAtomicExport();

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
