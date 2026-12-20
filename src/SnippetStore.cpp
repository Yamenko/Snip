// snip — менеджер сниппетов.
// Реализация SnippetStore: SQLite3, схема, CRUD, теги, поиск.

#include "SnippetStore.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <limits>
#include <string_view>
#include <utility>

namespace {

// RAII-обёртка над sqlite3_stmt: сама проверяет привязку параметров и финализируется.
struct Stmt {
    sqlite3_stmt* s = nullptr;
    bool ok = true;

    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) {
            s = nullptr;
        }
        ok = s != nullptr;
    }
    ~Stmt() { sqlite3_finalize(s); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    Stmt& bind(int i, const std::string& v) {
        ok = ok && sqlite3_bind_text(s, i, v.c_str(), static_cast<int>(v.size()),
                                     SQLITE_TRANSIENT) == SQLITE_OK;
        return *this;
    }
    Stmt& bind(int i, sqlite3_int64 v) {
        ok = ok && sqlite3_bind_int64(s, i, v) == SQLITE_OK;
        return *this;
    }
    Stmt& reset() {
        sqlite3_reset(s);
        sqlite3_clear_bindings(s);
        ok = true;
        return *this;
    }
    int step() { return sqlite3_step(s); }
    explicit operator bool() const { return s != nullptr; }
};

// Чтение TEXT-колонки в std::string.
std::string text(sqlite3_stmt* stmt, int column) {
    const auto* ptr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, column));
    const int bytes = sqlite3_column_bytes(stmt, column);
    return ptr != nullptr && bytes > 0
               ? std::string(ptr, static_cast<std::size_t>(bytes))
               : std::string();
}

std::string trim(const std::string& s) {
    const auto begin = s.find_first_not_of(" \t\n\r\f\v");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = s.find_last_not_of(" \t\n\r\f\v");
    return s.substr(begin, end - begin + 1);
}

// Нормализация тегов: trim, без пустых и дубликатов, порядок сохраняется.
std::vector<std::string> normalizeTags(const std::vector<std::string>& tags) {
    std::vector<std::string> out;
    for (const std::string& raw : tags) {
        std::string tag = trim(raw);
        if (!tag.empty() && std::find(out.begin(), out.end(), tag) == out.end()) {
            out.push_back(std::move(tag));
        }
    }
    return out;
}

// Нижний регистр для ASCII и кириллицы (UTF-8); остальные символы не меняются.
std::string utf8Lower(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const auto c = static_cast<unsigned char>(in[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
            ++i;
        } else if (c == 0xD0 && i + 1 < in.size() &&
                   ((static_cast<unsigned char>(in[i + 1]) >= 0x90 &&
                     static_cast<unsigned char>(in[i + 1]) <= 0x9F) ||
                    (static_cast<unsigned char>(in[i + 1]) >= 0xA0 &&
                     static_cast<unsigned char>(in[i + 1]) <= 0xAF))) {
            const auto next = static_cast<unsigned char>(in[i + 1]);
            // А-П: 0xD0 0x90..0x9F -> 0xD0 0xB0..0xBF; Р-Я: 0xD0 0xA0..0xAF -> 0xD1 0x80..0x8F.
            out.push_back(static_cast<char>(next <= 0x9F ? 0xD0 : 0xD1));
            out.push_back(static_cast<char>(next <= 0x9F ? next + 0x20 : next - 0x20));
            i += 2;
        } else if (c == 0xD0 && i + 1 < in.size() &&
                   static_cast<unsigned char>(in[i + 1]) == 0x81) {
            out += "\xD1\x91"; // Ё -> ё
            i += 2;
        } else {
            out.push_back(static_cast<char>(c));
            ++i;
        }
    }
    return out;
}

// SQL-функция snip_contains(haystack, needle): регистронезависимый поиск подстроки.
void sqlContains(sqlite3_context* ctx, int argc, sqlite3_value** argv) {
    if (argc != 2 || sqlite3_value_type(argv[0]) == SQLITE_NULL ||
        sqlite3_value_type(argv[1]) == SQLITE_NULL) {
        sqlite3_result_int(ctx, 0);
        return;
    }
    const auto* h = sqlite3_value_text(argv[0]);
    const int hb = sqlite3_value_bytes(argv[0]);
    const auto* n = sqlite3_value_text(argv[1]);
    const int nb = sqlite3_value_bytes(argv[1]);
    if (h == nullptr || n == nullptr) {
        sqlite3_result_int(ctx, 0);
        return;
    }
    const std::string hay = utf8Lower(std::string_view(reinterpret_cast<const char*>(h), static_cast<std::size_t>(hb)));
    const std::string needle = utf8Lower(std::string_view(reinterpret_cast<const char*>(n), static_cast<std::size_t>(nb)));
    sqlite3_result_int(ctx, hay.find(needle) != std::string::npos ? 1 : 0);
}

const char* const kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS snippets (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL,
    body TEXT NOT NULL,
    created_at INTEGER,
    last_used INTEGER,
    use_count INTEGER DEFAULT 0,
    position INTEGER DEFAULT 0
);
CREATE TABLE IF NOT EXISTS tags (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT UNIQUE
);
CREATE TABLE IF NOT EXISTS snippet_tags (
    snippet_id INTEGER,
    tag_id INTEGER,
    FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE,
    FOREIGN KEY(tag_id) REFERENCES tags(id) ON DELETE CASCADE
);
CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS bookmarks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL UNIQUE,
    position INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS bookmark_snippets (
    bookmark_id INTEGER NOT NULL,
    snippet_id INTEGER NOT NULL,
    position INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(bookmark_id, snippet_id),
    FOREIGN KEY(bookmark_id) REFERENCES bookmarks(id) ON DELETE CASCADE,
    FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE
);
CREATE TABLE IF NOT EXISTS logs (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    created_at INTEGER NOT NULL,
    level TEXT NOT NULL,
    action TEXT NOT NULL,
    message TEXT NOT NULL,
    is_error INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS idx_logs_created ON logs(created_at DESC, id DESC);
)SQL";

std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace

SnippetStore::~SnippetStore() {
    close();
}

bool SnippetStore::init(const std::string& db_path) {
    close();
    last_error_.clear();

    // На Windows db_path приходит в UTF-8 (так его ожидает SQLite), а
    // std::filesystem::path из обычной строки трактовал бы байты как ANSI.
    const std::filesystem::path path = std::filesystem::u8path(db_path);
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            last_error_ = "Не удалось создать каталог БД: " + ec.message();
            return false;
        }
    }

    sqlite3* db = nullptr;
    const int rc = sqlite3_open_v2(
        db_path.c_str(), &db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        last_error_ = std::string("Не удалось открыть БД: ") +
                      (db != nullptr ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
        sqlite3_close(db);
        return false;
    }
    db_ = db;
    sqlite3_busy_timeout(db_, 5000);

    if (!exec("PRAGMA foreign_keys = ON;")) {
        close();
        return false;
    }
    if (sqlite3_create_function_v2(db_, "snip_contains", 2,
                                   SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr,
                                   &sqlContains, nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlError("Не удалось зарегистрировать функцию поиска");
        close();
        return false;
    }

    // Схема и миграции выполняются одной транзакцией: при ошибке БД остаётся
    // в исходном состоянии, а не с половиной новых таблиц или колонок.
    const bool ready = runInTransaction([&]() -> bool {
        if (!exec(kSchema)) {
            return false;
        }

        // Старые БД хранили position только у сниппета. Переносим порядок
        // в связи закладка–сниппет, чтобы он был независимым в каждой закладке.
        bool has_bookmark_position = false;
        {
            Stmt info(db_, "PRAGMA table_info(bookmark_snippets);");
            if (!info) {
                return sqlError("Не удалось прочитать схему закладок");
            }
            int rc = SQLITE_ROW;
            while ((rc = info.step()) == SQLITE_ROW) {
                if (text(info.s, 1) == "position") {
                    has_bookmark_position = true;
                }
            }
            if (rc != SQLITE_DONE) {
                return sqlError("Не удалось прочитать схему закладок");
            }
        }
        if (!has_bookmark_position) {
            if (!exec("ALTER TABLE bookmark_snippets "
                      "ADD COLUMN position INTEGER NOT NULL DEFAULT 0;")) {
                return false;
            }
            if (!exec(R"SQL(
                WITH ordered AS (
                    SELECT bs.bookmark_id, bs.snippet_id,
                           ROW_NUMBER() OVER (
                               PARTITION BY bs.bookmark_id
                               ORDER BY s.position ASC, s.use_count DESC,
                                        s.last_used DESC, s.id DESC
                           ) - 1 AS new_position
                    FROM bookmark_snippets AS bs
                    JOIN snippets AS s ON s.id = bs.snippet_id
                )
                UPDATE bookmark_snippets
                SET position = (
                    SELECT o.new_position FROM ordered AS o
                    WHERE o.bookmark_id = bookmark_snippets.bookmark_id
                      AND o.snippet_id = bookmark_snippets.snippet_id
                );
            )SQL")) {
                return false;
            }
        }

        // Старая общая колонка остаётся для порядка getAll/экспорта. Новые
        // установки получают её сразу из kSchema.
        bool has_snippet_position = false;
        {
            Stmt info(db_, "PRAGMA table_info(snippets);");
            if (!info) {
                return sqlError("Не удалось прочитать схему сниппетов");
            }
            int rc = SQLITE_ROW;
            while ((rc = info.step()) == SQLITE_ROW) {
                if (text(info.s, 1) == "position") {
                    has_snippet_position = true;
                }
            }
            if (rc != SQLITE_DONE) {
                return sqlError("Не удалось прочитать схему сниппетов");
            }
        }
        if (!has_snippet_position &&
            !exec("ALTER TABLE snippets ADD COLUMN position INTEGER DEFAULT 0;")) {
            return false;
        }

        // В старых БД уникального индекса не было: сначала убираем дубликаты
        // связей, иначе CREATE UNIQUE INDEX не даст открыть такую БД.
        if (!exec("DELETE FROM snippet_tags WHERE rowid NOT IN "
                  "(SELECT MIN(rowid) FROM snippet_tags GROUP BY snippet_id, tag_id);") ||
            !exec("CREATE UNIQUE INDEX IF NOT EXISTS idx_snippet_tags_pair "
                  "ON snippet_tags(snippet_id, tag_id);")) {
            return false;
        }

        // Если закладок ещё нет (новая БД) — создаём закладку по умолчанию.
        int bookmark_count = 0;
        {
            Stmt count(db_, "SELECT COUNT(*) FROM bookmarks;");
            if (!count || count.step() != SQLITE_ROW) {
                return sqlError("Не удалось прочитать закладки");
            }
            bookmark_count = sqlite3_column_int(count.s, 0);
        }
        if (bookmark_count == 0 &&
            !exec("INSERT INTO bookmarks(name, position) VALUES ('Общие', 0);")) {
            return false;
        }
        return true;
    });
    if (!ready) {
        close();
        return false;
    }
    return true;
}

void SnippetStore::close() {
    if (db_ != nullptr) {
        // close_v2 откладывает освобождение соединения до финализации
        // statement'ов, поэтому не теряет соединение при SQLITE_BUSY.
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    transaction_depth_ = 0;
    transaction_aborted_ = false;
}

bool SnippetStore::exec(const char* sql) {
    char* msg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &msg) != SQLITE_OK) {
        last_error_ = std::string("Ошибка SQLite: ") + (msg != nullptr ? msg : sqlite3_errmsg(db_));
        sqlite3_free(msg);
        return false;
    }
    sqlite3_free(msg);
    return true;
}

bool SnippetStore::sqlError(const char* what) {
    last_error_ = std::string(what) + ": " + (db_ != nullptr ? sqlite3_errmsg(db_) : "нет соединения");
    return false;
}

void SnippetStore::rollbackQuietly() {
    if (db_ == nullptr) {
        transaction_depth_ = 0;
        transaction_aborted_ = false;
        return;
    }
    if (transaction_depth_ > 1) {
        // Вложенная операция не вправе откатывать всю внешнюю транзакцию.
        // Помечаем её прерванной: внешний вызов сам выполнит ROLLBACK.
        --transaction_depth_;
        transaction_aborted_ = true;
        return;
    }
    sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    transaction_depth_ = 0;
    transaction_aborted_ = false;
}

bool SnippetStore::beginWrite() {
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    if (transaction_depth_ > 0 && transaction_aborted_) {
        last_error_ = "Транзакция уже отменена из-за предыдущей ошибки";
        return false;
    }
    if (transaction_depth_ == 0 && !exec("BEGIN IMMEDIATE;")) {
        return false;
    }
    ++transaction_depth_;
    return true;
}

bool SnippetStore::commitWrite() {
    if (db_ == nullptr || transaction_depth_ <= 0) {
        last_error_ = "Нет активной транзакции";
        return false;
    }
    if (transaction_aborted_) {
        last_error_ = "Транзакция отменена из-за предыдущей ошибки";
        if (transaction_depth_ > 1) {
            --transaction_depth_;
        } else {
            rollbackQuietly();
        }
        return false;
    }
    --transaction_depth_;
    if (transaction_depth_ > 0) {
        return true;
    }
    if (!exec("COMMIT;")) {
        rollbackQuietly();
        return false;
    }
    return true;
}

bool SnippetStore::runInTransaction(const std::function<bool()>& work) {
    last_error_.clear();
    if (!beginWrite()) {
        return false;
    }
    bool ok = false;
    try {
        ok = work();
    } catch (...) {
        rollbackQuietly();
        throw;
    }
    if (!ok) {
        rollbackQuietly();
        return false;
    }
    return commitWrite();
}

bool SnippetStore::saveTags(int snippet_id, const std::vector<std::string>& tags) {
    Stmt ins(db_, "INSERT OR IGNORE INTO tags(name) VALUES (?);");
    Stmt sel(db_, "SELECT id FROM tags WHERE name = ?;");
    Stmt link(db_, "INSERT OR IGNORE INTO snippet_tags(snippet_id, tag_id) VALUES (?, ?);");
    if (!ins || !sel || !link) {
        return sqlError("Не удалось подготовить запрос тегов");
    }

    for (const std::string& tag : normalizeTags(tags)) {
        ins.reset().bind(1, tag);
        sel.reset().bind(1, tag);
        if (!ins.ok || !sel.ok || ins.step() != SQLITE_DONE || sel.step() != SQLITE_ROW) {
            return sqlError("Не удалось сохранить тег");
        }
        link.reset().bind(1, static_cast<sqlite3_int64>(snippet_id))
            .bind(2, static_cast<sqlite3_int64>(sqlite3_column_int(sel.s, 0)));
        if (!link.ok || link.step() != SQLITE_DONE) {
            return sqlError("Не удалось привязать тег");
        }
    }
    return true;
}

int SnippetStore::add(const std::string& title, const std::string& body,
                      const std::vector<std::string>& tags, int bookmark_id) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return -1;
    }
    if (trim(title).empty() || body.empty()) {
        last_error_ = "Название и тело команды не могут быть пустыми";
        return -1;
    }
    if (!beginWrite()) {
        return -1;
    }

    sqlite3_int64 id = 0;
    {
        Stmt ins(db_, "INSERT INTO snippets(title, body, created_at, last_used, use_count, position) "
                      "VALUES (?, ?, ?, 0, 0, COALESCE((SELECT MAX(position) + 1 FROM snippets), 0));");
        ins.bind(1, title).bind(2, body)
            .bind(3, static_cast<sqlite3_int64>(std::time(nullptr)));
        if (!ins || !ins.ok || ins.step() != SQLITE_DONE) {
            sqlError("Не удалось добавить сниппет");
            rollbackQuietly();
            return -1;
        }
        id = sqlite3_last_insert_rowid(db_);
    }

    if (id <= 0 || id > std::numeric_limits<int>::max()) {
        last_error_ = "Некорректный id нового сниппета";
        rollbackQuietly();
        return -1;
    }
    if (!saveTags(static_cast<int>(id), tags)) {
        rollbackQuietly();
        return -1;
    }

    // Привязка к закладке (если задана) — в той же транзакции.
    bool linked = true;
    if (bookmark_id > 0) {
        Stmt link(db_, "INSERT INTO bookmark_snippets(bookmark_id, snippet_id, position) "
                       "VALUES (?, ?, COALESCE((SELECT MAX(position) + 1 FROM bookmark_snippets "
                       "WHERE bookmark_id = ?), 0));");
        link.bind(1, static_cast<sqlite3_int64>(bookmark_id)).bind(2, id)
            .bind(3, static_cast<sqlite3_int64>(bookmark_id));
        if (!link || !link.ok || link.step() != SQLITE_DONE) {
            sqlError("Не удалось привязать сниппет к закладке");
            linked = false;
        }
    }
    if (!linked || !commitWrite()) {
        rollbackQuietly();
        return -1;
    }
    return static_cast<int>(id);
}

bool SnippetStore::update(int id, const std::string& title, const std::string& body,
                          const std::vector<std::string>& tags) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    if (trim(title).empty() || body.empty()) {
        last_error_ = "Название и тело команды не могут быть пустыми";
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = false;
    {
        Stmt up(db_, "UPDATE snippets SET title = ?, body = ? WHERE id = ?;");
        Stmt del(db_, "DELETE FROM snippet_tags WHERE snippet_id = ?;");
        up.bind(1, title).bind(2, body).bind(3, static_cast<sqlite3_int64>(id));
        del.bind(1, static_cast<sqlite3_int64>(id));
        if (!up || !del || !up.ok || !del.ok || up.step() != SQLITE_DONE) {
            sqlError("Не удалось обновить сниппет");
        } else if (sqlite3_changes(db_) == 0) {
            last_error_ = "Сниппет не найден";
        } else if (del.step() != SQLITE_DONE) {
            sqlError("Не удалось очистить теги");
        } else {
            ok = saveTags(id, tags);
        }
    }

    if (ok) {
        // Удаляем теги-сироты и фиксируем транзакцию.
        ok = exec("DELETE FROM tags WHERE id NOT IN (SELECT tag_id FROM snippet_tags);") &&
             commitWrite();
    }
    if (!ok) {
        rollbackQuietly();
    }
    return ok;
}

bool SnippetStore::remove(int id) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = false;
    {
        // ON DELETE CASCADE удаляет связи из snippet_tags.
        Stmt del(db_, "DELETE FROM snippets WHERE id = ?;");
        del.bind(1, static_cast<sqlite3_int64>(id));
        if (!del || !del.ok || del.step() != SQLITE_DONE) {
            sqlError("Не удалось удалить сниппет");
        } else if (sqlite3_changes(db_) == 0) {
            last_error_ = "Сниппет не найден";
        } else {
            ok = true;
        }
    }

    if (ok) {
        ok = exec("DELETE FROM tags WHERE id NOT IN (SELECT tag_id FROM snippet_tags);") &&
             commitWrite();
    }
    if (!ok) {
        rollbackQuietly();
    }
    return ok;
}

bool SnippetStore::incrementUse(int id) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    Stmt up(db_, "UPDATE snippets SET use_count = COALESCE(use_count, 0) + 1, last_used = ? "
                 "WHERE id = ?;");
    up.bind(1, static_cast<sqlite3_int64>(std::time(nullptr)))
        .bind(2, static_cast<sqlite3_int64>(id));
    if (!up || !up.ok || up.step() != SQLITE_DONE) {
        return sqlError("Не удалось обновить статистику");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Сниппет не найден";
        return false;
    }
    return true;
}

bool SnippetStore::addLog(const std::string& action, const std::string& message, bool is_error) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    Stmt st(db_, "INSERT INTO logs(created_at, level, action, message, is_error) "
                 "VALUES (?, ?, ?, ?, ?);");
    st.bind(1, static_cast<sqlite3_int64>(nowMs()))
        .bind(2, std::string(is_error ? "ERROR" : "INFO"))
        .bind(3, action)
        .bind(4, message)
        .bind(5, static_cast<sqlite3_int64>(is_error ? 1 : 0));
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось записать лог");
    }
    return true;
}

int SnippetStore::countLogs(bool errors_only) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return 0;
    }
    Stmt st(db_, errors_only ? "SELECT COUNT(*) FROM logs WHERE is_error = 1;"
                             : "SELECT COUNT(*) FROM logs;");
    if (!st || st.step() != SQLITE_ROW) {
        sqlError("Не удалось посчитать логи");
        return 0;
    }
    return sqlite3_column_int(st.s, 0);
}

std::vector<LogEntry> SnippetStore::getLogs(int offset, int limit, bool errors_only) {
    last_error_.clear();
    std::vector<LogEntry> out;
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return out;
    }
    if (offset < 0 || limit <= 0) {
        return out;
    }
    Stmt st(db_, errors_only
                    ? "SELECT id, created_at, level, action, message, is_error FROM logs "
                      "WHERE is_error = 1 ORDER BY id DESC LIMIT ? OFFSET ?;"
                    : "SELECT id, created_at, level, action, message, is_error FROM logs "
                      "ORDER BY id DESC LIMIT ? OFFSET ?;");
    st.bind(1, static_cast<sqlite3_int64>(limit)).bind(2, static_cast<sqlite3_int64>(offset));
    if (!st || !st.ok) {
        sqlError("Не удалось прочитать логи");
        return out;
    }
    int rc = SQLITE_ROW;
    while ((rc = st.step()) == SQLITE_ROW) {
        LogEntry entry;
        entry.id = sqlite3_column_int(st.s, 0);
        entry.created_at = sqlite3_column_int64(st.s, 1);
        entry.level = text(st.s, 2);
        entry.action = text(st.s, 3);
        entry.message = text(st.s, 4);
        entry.is_error = sqlite3_column_int(st.s, 5) != 0;
        out.push_back(std::move(entry));
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать логи");
        return {};
    }
    return out;
}

bool SnippetStore::setSetting(const std::string& key, const std::string& value) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    Stmt st(db_, "INSERT OR REPLACE INTO settings(key, value) VALUES (?, ?);");
    st.bind(1, key).bind(2, value);
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось сохранить настройку");
    }
    return true;
}

std::string SnippetStore::getSetting(const std::string& key, const std::string& fallback) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return fallback;
    }
    Stmt st(db_, "SELECT value FROM settings WHERE key = ?;");
    st.bind(1, key);
    if (!st || !st.ok) {
        sqlError("Не удалось прочитать настройку");
        return fallback;
    }
    const int rc = st.step();
    if (rc == SQLITE_ROW) {
        return text(st.s, 0);
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать настройку");
        return fallback;
    }
    return fallback;
}

bool SnippetStore::reorderBookmark(int bookmark_id, const std::vector<int>& snippet_ids) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = true;
    {
        Stmt exists(db_, "SELECT 1 FROM bookmarks WHERE id = ?;");
        exists.bind(1, static_cast<sqlite3_int64>(bookmark_id));
        if (!exists || !exists.ok) {
            sqlError("Не удалось проверить закладку");
            ok = false;
        } else {
            const int rc = exists.step();
            if (rc == SQLITE_DONE) {
                last_error_ = "Закладка не найдена";
                ok = false;
            } else if (rc != SQLITE_ROW) {
                sqlError("Не удалось проверить закладку");
                ok = false;
            }
        }

        std::vector<int> actual;
        if (ok) {
            Stmt current(db_, "SELECT snippet_id FROM bookmark_snippets "
                              "WHERE bookmark_id = ? ORDER BY snippet_id;");
            current.bind(1, static_cast<sqlite3_int64>(bookmark_id));
            int rc = SQLITE_ROW;
            if (!current || !current.ok) {
                sqlError("Не удалось прочитать состав закладки");
                ok = false;
            } else {
                while ((rc = current.step()) == SQLITE_ROW) {
                    actual.push_back(sqlite3_column_int(current.s, 0));
                }
                if (rc != SQLITE_DONE) {
                    sqlError("Не удалось прочитать состав закладки");
                    ok = false;
                }
            }
        }
        if (ok) {
            // Полный список без пропусков и повторов — иначе часть сниппетов
            // получила бы одинаковые позиции и порядок стал бы неоднозначным.
            std::vector<int> requested = snippet_ids;
            std::sort(requested.begin(), requested.end());
            if (requested != actual) {
                last_error_ = "Порядок должен содержать все сниппеты закладки без повторов";
                ok = false;
            }
        }

        if (ok) {
            Stmt up(db_, "UPDATE bookmark_snippets SET position = ? "
                         "WHERE bookmark_id = ? AND snippet_id = ?;");
            if (!up || !up.ok) {
                sqlError("Не удалось подготовить сохранение порядка");
                ok = false;
            }
            for (std::size_t i = 0; ok && i < snippet_ids.size(); ++i) {
                up.reset()
                    .bind(1, static_cast<sqlite3_int64>(i))
                    .bind(2, static_cast<sqlite3_int64>(bookmark_id))
                    .bind(3, static_cast<sqlite3_int64>(snippet_ids[i]));
                if (!up.ok || up.step() != SQLITE_DONE) {
                    sqlError("Не удалось сохранить порядок сниппетов");
                    ok = false;
                }
            }
        }
    }
    if (ok) {
        ok = commitWrite();
    }
    if (!ok) {
        if (last_error_.empty()) {
            last_error_ = "Не удалось сохранить порядок сниппетов";
        }
        rollbackQuietly();
    }
    return ok;
}

bool SnippetStore::linkBookmark(int bookmark_id, int snippet_id) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    Stmt st(db_, "INSERT OR IGNORE INTO bookmark_snippets(bookmark_id, snippet_id, position) "
                 "VALUES (?1, ?2, COALESCE((SELECT MAX(position) + 1 FROM bookmark_snippets "
                 "WHERE bookmark_id = ?1), 0));");
    st.bind(1, static_cast<sqlite3_int64>(bookmark_id))
        .bind(2, static_cast<sqlite3_int64>(snippet_id));
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось привязать сниппет к закладке");
    }
    return true;
}

bool SnippetStore::setSnippetStats(int snippet_id, int use_count, std::int64_t created_at,
                                   std::int64_t last_used) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    Stmt st(db_, "UPDATE snippets SET use_count = ?, created_at = ?, last_used = ? WHERE id = ?;");
    st.bind(1, static_cast<sqlite3_int64>(std::max(0, use_count)))
        .bind(2, static_cast<sqlite3_int64>(created_at))
        .bind(3, static_cast<sqlite3_int64>(last_used))
        .bind(4, static_cast<sqlite3_int64>(snippet_id));
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось обновить статистику сниппета");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Сниппет не найден";
        return false;
    }
    return true;
}

std::vector<Bookmark> SnippetStore::getBookmarks() {
    last_error_.clear();
    std::vector<Bookmark> out;
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return out;
    }
    Stmt st(db_, "SELECT id, name FROM bookmarks ORDER BY position, id;");
    if (!st) {
        sqlError("Не удалось прочитать закладки");
        return out;
    }
    int rc = SQLITE_ROW;
    while ((rc = st.step()) == SQLITE_ROW) {
        out.push_back(Bookmark{sqlite3_column_int(st.s, 0), text(st.s, 1)});
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать закладки");
        return {};
    }
    return out;
}

int SnippetStore::addBookmark(const std::string& name) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return -1;
    }
    const std::string clean = trim(name);
    if (clean.empty()) {
        last_error_ = "Название закладки не может быть пустым";
        return -1;
    }
    if (!beginWrite()) {
        return -1;
    }

    sqlite3_int64 id = 0;
    {
        Stmt ins(db_, "INSERT INTO bookmarks(name, position) "
                      "VALUES (?, COALESCE((SELECT MAX(position) + 1 FROM bookmarks), 0));");
        ins.bind(1, clean);
        if (!ins || !ins.ok) {
            sqlError("Не удалось добавить закладку");
        } else {
            const int rc = ins.step();
            if (rc == SQLITE_CONSTRAINT) {
                last_error_ = "Закладка с таким названием уже есть";
            } else if (rc != SQLITE_DONE) {
                sqlError("Не удалось добавить закладку");
            } else {
                id = sqlite3_last_insert_rowid(db_);
            }
        }
    }
    if (id <= 0 || id > std::numeric_limits<int>::max() || !commitWrite()) {
        if (last_error_.empty()) {
            last_error_ = "Не удалось добавить закладку";
        }
        rollbackQuietly();
        return -1;
    }
    return static_cast<int>(id);
}

bool SnippetStore::renameBookmark(int id, const std::string& name) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    const std::string clean = trim(name);
    if (clean.empty()) {
        last_error_ = "Название закладки не может быть пустым";
        return false;
    }
    Stmt up(db_, "UPDATE bookmarks SET name = ? WHERE id = ?;");
    up.bind(1, clean).bind(2, static_cast<sqlite3_int64>(id));
    if (!up || !up.ok) {
        return sqlError("Не удалось переименовать закладку");
    }
    const int rc = up.step();
    if (rc == SQLITE_CONSTRAINT) {
        last_error_ = "Закладка с таким названием уже есть";
        return false;
    }
    if (rc != SQLITE_DONE) {
        return sqlError("Не удалось переименовать закладку");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Закладка не найдена";
        return false;
    }
    return true;
}

bool SnippetStore::removeBookmark(int id) {
    last_error_.clear();
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = false;
    {
        Stmt exists(db_, "SELECT 1 FROM bookmarks WHERE id = ?;");
        Stmt count(db_, "SELECT COUNT(*) FROM bookmarks;");
        Stmt fallback(db_, "SELECT id FROM bookmarks WHERE id <> ? ORDER BY position, id LIMIT 1;");
        exists.bind(1, static_cast<sqlite3_int64>(id));
        if (!exists || !count || !fallback || !exists.ok) {
            sqlError("Не удалось удалить закладку");
        } else if (exists.step() != SQLITE_ROW) {
            last_error_ = "Закладка не найдена";
        } else if (count.step() != SQLITE_ROW) {
            sqlError("Не удалось удалить закладку");
        } else if (sqlite3_column_int(count.s, 0) <= 1) {
            last_error_ = "Нельзя удалить единственную закладку";
        } else {
            fallback.bind(1, static_cast<sqlite3_int64>(id));
            if (!fallback.ok || fallback.step() != SQLITE_ROW) {
                sqlError("Не удалось выбрать закладку для переноса");
            } else {
                // Сначала переносим сниппеты в другую закладку, затем удаляем эту
                // (каскад удалит её старые связи).
                // Переносим в конец целевой закладки, сохраняя порядок исходной.
                Stmt move(db_, "INSERT OR IGNORE INTO bookmark_snippets(bookmark_id, snippet_id, position) "
                               "SELECT ?1, snippet_id, "
                               "COALESCE((SELECT MAX(position) + 1 FROM bookmark_snippets "
                               "WHERE bookmark_id = ?1), 0) + ROW_NUMBER() OVER "
                               "(ORDER BY position, snippet_id) - 1 "
                               "FROM bookmark_snippets WHERE bookmark_id = ?2;");
                Stmt del(db_, "DELETE FROM bookmarks WHERE id = ?;");
                move.bind(1, sqlite3_column_int64(fallback.s, 0))
                    .bind(2, static_cast<sqlite3_int64>(id));
                del.bind(1, static_cast<sqlite3_int64>(id));
                if (!move || !del || !move.ok || !del.ok ||
                    move.step() != SQLITE_DONE || del.step() != SQLITE_DONE) {
                    sqlError("Не удалось удалить закладку");
                } else {
                    ok = true;
                }
            }
        }
    }
    if (ok) {
        ok = commitWrite();
    }
    if (!ok) {
        rollbackQuietly();
    }
    return ok;
}

std::vector<Snippet> SnippetStore::getBookmarkSnippets(int bookmark_id, const std::string& filter) {
    return query(filter, bookmark_id);
}

std::vector<Snippet> SnippetStore::getAll() {
    return query(std::string());
}

std::vector<Snippet> SnippetStore::search(const std::string& query_text) {
    return query(query_text);
}

std::vector<Snippet> SnippetStore::query(const std::string& filter, int bookmark_id) {
    last_error_.clear();
    std::vector<Snippet> out;
    if (db_ == nullptr) {
        last_error_ = "Хранилище не инициализировано";
        return out;
    }

    Stmt rows(db_, "SELECT s.id, s.title, s.body, s.created_at, s.last_used, s.use_count FROM snippets s "
                   "WHERE (?1 = '' OR snip_contains(s.title, ?1) OR snip_contains(s.body, ?1)) "
                   "AND (?2 = 0 OR EXISTS (SELECT 1 FROM bookmark_snippets bs "
                   "WHERE bs.snippet_id = s.id AND bs.bookmark_id = ?2)) "
                   "ORDER BY CASE WHEN ?2 = 0 THEN s.position ELSE "
                   "(SELECT bs.position FROM bookmark_snippets bs "
                   "WHERE bs.bookmark_id = ?2 AND bs.snippet_id = s.id) END ASC, "
                   "s.use_count DESC, s.last_used DESC, s.id DESC;");
    Stmt tags(db_, "SELECT t.name FROM tags t JOIN snippet_tags st ON st.tag_id = t.id "
                   "WHERE st.snippet_id = ? ORDER BY t.name;");
    if (!rows || !tags) {
        sqlError("Не удалось подготовить запрос");
        return out;
    }
    rows.bind(1, filter).bind(2, static_cast<sqlite3_int64>(bookmark_id));
    if (!rows.ok) {
        sqlError("Не удалось привязать фильтр");
        return out;
    }

    int rc = SQLITE_ROW;
    while ((rc = rows.step()) == SQLITE_ROW) {
        Snippet sn;
        sn.id = sqlite3_column_int(rows.s, 0);
        sn.title = text(rows.s, 1);
        sn.body = text(rows.s, 2);
        sn.created_at = sqlite3_column_int64(rows.s, 3);
        sn.last_used = sqlite3_column_type(rows.s, 4) == SQLITE_NULL
                           ? 0
                           : sqlite3_column_int64(rows.s, 4);
        sn.use_count = sqlite3_column_int(rows.s, 5);

        tags.reset().bind(1, static_cast<sqlite3_int64>(sn.id));
        if (!tags.ok) {
            sqlError("Не удалось привязать id сниппета");
            return {};
        }
        int tag_rc = SQLITE_ROW;
        while ((tag_rc = tags.step()) == SQLITE_ROW) {
            sn.tags.push_back(text(tags.s, 0));
        }
        if (tag_rc != SQLITE_DONE) {
            sqlError("Не удалось прочитать теги");
            return {};
        }
        out.push_back(std::move(sn));
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать сниппеты");
        return {};
    }
    return out;
}
