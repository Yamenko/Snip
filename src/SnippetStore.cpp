// snip — SnippetStore: соединение, схема, транзакции и настройки.
// CRUD сниппетов/закладок и операции с кирпичами вынесены в отдельные файлы.

#include "SnippetStore.h"

#include "FileSystem.h"
#include "SnippetStoreInternal.h"

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>

namespace {

const char* const kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS snippets (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL,
    body TEXT NOT NULL,
    created_at INTEGER,
    last_used INTEGER,
    use_count INTEGER DEFAULT 0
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
CREATE UNIQUE INDEX IF NOT EXISTS idx_snippet_tags_pair ON snippet_tags(snippet_id, tag_id);
CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS bookmarks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL,
    position INTEGER NOT NULL DEFAULT 0,
    color INTEGER NOT NULL DEFAULT 0,
    deleted_at INTEGER NOT NULL DEFAULT 0
);
CREATE UNIQUE INDEX IF NOT EXISTS idx_bookmarks_active_name
    ON bookmarks(name) WHERE deleted_at = 0;
CREATE TABLE IF NOT EXISTS bricks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    bookmark_id INTEGER NOT NULL,
    snippet_id INTEGER UNIQUE,
    parent_id INTEGER,
    position INTEGER NOT NULL DEFAULT 0,
    x INTEGER NOT NULL DEFAULT 0,
    y INTEGER NOT NULL DEFAULT 0,
    width INTEGER NOT NULL DEFAULT 8,
    height INTEGER NOT NULL DEFAULT 4,
    color INTEGER NOT NULL DEFAULT 0,
    corner_radius INTEGER NOT NULL DEFAULT 8,
    comment TEXT NOT NULL DEFAULT '',
    deleted_at INTEGER NOT NULL DEFAULT 0,
    command_separator TEXT NOT NULL DEFAULT ' ',
    FOREIGN KEY(bookmark_id) REFERENCES bookmarks(id) ON DELETE CASCADE,
    FOREIGN KEY(snippet_id) REFERENCES snippets(id) ON DELETE CASCADE,
    FOREIGN KEY(parent_id) REFERENCES bricks(id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS idx_bricks_siblings ON bricks(bookmark_id, parent_id, position);
)SQL";

} // namespace

using namespace store_detail;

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
    if (!db_path.empty() && db_path != ":memory:") {
        std::string permission_error;
        if (!file::restrictToOwner(db_path, false, permission_error)) {
            last_error_ = "Не удалось ограничить права на файл БД: " + permission_error;
            close();
            return false;
        }
    }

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

    // Схема создаётся одной транзакцией. Many-to-many схема несовместима с bricks;
    // новые колонки bricks добавляются к существующей базе без потери данных.
    const bool ready = runInTransaction([&]() -> bool {
        bool legacy = false;
        {
            Stmt check(db_, "SELECT 1 FROM sqlite_master "
                            "WHERE type = 'table' AND name = 'bookmark_snippets';");
            if (!check) {
                return sqlError("Не удалось проверить схему БД");
            }
            legacy = check.step() == SQLITE_ROW;
        }
        if (legacy) {
            last_error_ = "БД создана старой версией snip; удалите файл БД и запустите приложение снова";
            return false;
        }
        if (!exec(kSchema)) {
            return false;
        }
        bool has_separator = false;
        {
            Stmt columns(db_, "PRAGMA table_info(bricks);");
            if (!columns || !columns.ok) {
                return sqlError("Не удалось проверить схему кирпичей");
            }
            int column_rc = SQLITE_ROW;
            while ((column_rc = columns.step()) == SQLITE_ROW) {
                if (text(columns.s, 1) == "command_separator") {
                    has_separator = true;
                    break;
                }
            }
            if (!has_separator && column_rc != SQLITE_DONE) {
                return sqlError("Не удалось прочитать схему кирпичей");
            }
        }
        if (!has_separator &&
            !exec("ALTER TABLE bricks ADD COLUMN command_separator TEXT NOT NULL DEFAULT ' ';")) {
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
            !exec("INSERT INTO bookmarks(name, position) VALUES ('General', 0);")) {
            return false;
        }
        return exec("PRAGMA user_version = 3;");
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

bool SnippetStore::ensureOpen() {
    if (db_ != nullptr) {
        return true;
    }
    last_error_ = "Хранилище не инициализировано";
    return false;
}

bool SnippetStore::beginWrite() {
    if (!ensureOpen()) {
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

bool SnippetStore::setSetting(const std::string& key, const std::string& value) {
    last_error_.clear();
    if (!ensureOpen()) {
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
    if (!ensureOpen()) {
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
