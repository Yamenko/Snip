// snip — менеджер сниппетов.
// Реализация SnippetStore: SQLite3, схема, CRUD, теги, поиск.

#include "SnippetStore.h"

#include "FileSystem.h"
#include "Text.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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
    Stmt& bindNull(int i) {
        ok = ok && sqlite3_bind_null(s, i) == SQLITE_OK;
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

// Нормализация тегов: trim, без пустых и дубликатов, порядок сохраняется.
std::vector<std::string> normalizeTags(const std::vector<std::string>& tags) {
    std::vector<std::string> out;
    for (const std::string& raw : tags) {
        std::string tag = strutil::trim(raw);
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

constexpr int kMaxLogEntries = 10000;
constexpr int kLogPruneInterval = 256;

bool validGeometry(const BrickGeometry& g) {
    return g.x >= 0 && g.y >= 0 &&
           g.width >= kBrickMinWidth && g.height >= kBrickMinHeight &&
           g.width <= kBrickMaxSize && g.height <= kBrickMaxSize &&
           g.x <= kBrickMaxCoordinate - g.width &&
           g.y <= kBrickMaxCoordinate - g.height;
}

bool validStyle(const BrickStyle& style) {
    return style.corner_radius >= 0 && style.corner_radius <= kBrickMaxRadius;
}

bool validSnippetText(const std::string& title, const std::string& body) {
    return strutil::utf8Length(title) <= strutil::kMaxSnippetTitleLength &&
           strutil::utf8Length(body) <= strutil::kMaxSnippetBodyLength;
}

bool validBrickComment(const std::string& comment) {
    return strutil::utf8Length(comment) <= strutil::kMaxBrickCommentLength;
}

bool validCommandSeparator(const std::string& separator) {
    if (separator.empty() || separator.size() > 64) {
        return false;
    }
    for (const char c : separator) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte < 0x20u && c != '\t' && c != '\n' && c != '\r') {
            return false;
        }
        if (byte == 0x7Fu) {
            return false;
        }
    }
    return true;
}

bool overlaps(const BrickGeometry& a, const BrickGeometry& b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

Brick readBrick(sqlite3_stmt* row, int offset = 0) {
    Brick brick;
    brick.id = sqlite3_column_int(row, offset);
    brick.bookmark_id = sqlite3_column_int(row, offset + 1);
    brick.snippet_id = sqlite3_column_int(row, offset + 2);
    brick.parent_id = sqlite3_column_int(row, offset + 3);
    brick.position = sqlite3_column_int(row, offset + 4);
    brick.geometry = {sqlite3_column_int(row, offset + 5), sqlite3_column_int(row, offset + 6),
                      sqlite3_column_int(row, offset + 7), sqlite3_column_int(row, offset + 8)};
    brick.style.color = static_cast<std::uint32_t>(sqlite3_column_int64(row, offset + 9));
    brick.style.corner_radius = sqlite3_column_int(row, offset + 10);
    brick.style.comment = text(row, offset + 11);
    brick.deleted_at = sqlite3_column_int64(row, offset + 12);
    brick.command_separator = text(row, offset + 13);
    return brick;
}

Snippet readSnippetRow(sqlite3_stmt* row, int offset = 0) {
    Snippet snippet;
    snippet.id = sqlite3_column_int(row, offset);
    snippet.title = text(row, offset + 1);
    snippet.body = text(row, offset + 2);
    snippet.created_at = sqlite3_column_int64(row, offset + 3);
    snippet.last_used = sqlite3_column_type(row, offset + 4) == SQLITE_NULL
                           ? 0
                           : sqlite3_column_int64(row, offset + 4);
    snippet.use_count = sqlite3_column_int(row, offset + 5);
    return snippet;
}

std::vector<Brick> buildForest(std::vector<Brick> flat, bool orphanAsRoot) {
    std::unordered_set<int> known;
    for (const Brick& brick : flat) {
        known.insert(brick.id);
    }
    std::unordered_map<int, std::vector<Brick>> children;
    std::vector<Brick> roots;
    for (Brick& brick : flat) {
        if (brick.parent_id == 0 || (orphanAsRoot && known.count(brick.parent_id) == 0)) {
            roots.push_back(std::move(brick));
        } else if (known.count(brick.parent_id) != 0) {
            children[brick.parent_id].push_back(std::move(brick));
        }
    }
    auto attach = [&](auto&& self, Brick& brick) -> void {
        auto found = children.find(brick.id);
        if (found == children.end()) {
            return;
        }
        for (Brick& child : found->second) {
            self(self, child);
            brick.children.push_back(std::move(child));
        }
    };
    for (Brick& root : roots) {
        attach(attach, root);
    }
    return roots;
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
        return pruneLogs() && exec("PRAGMA user_version = 2;");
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
    log_writes_since_prune_ = 0;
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

bool SnippetStore::checkBrickPlacement(int bookmark_id, int parent_id, int exclude_id,
                                       const BrickGeometry& geometry,
                                       const std::vector<int>& ignore_ids) {
    if (!validGeometry(geometry)) {
        last_error_ = "Некорректные координаты или размер кирпича";
        return false;
    }
    {
        Stmt bookmark(db_, "SELECT 1 FROM bookmarks WHERE id = ? AND deleted_at = 0;");
        bookmark.bind(1, static_cast<sqlite3_int64>(bookmark_id));
        if (!bookmark || bookmark.step() != SQLITE_ROW) {
            last_error_ = "Закладка не найдена";
            return false;
        }
    }
    if (parent_id > 0) {
        Stmt parent(db_, "SELECT bookmark_id, width, height, deleted_at FROM bricks WHERE id = ?;");
        parent.bind(1, static_cast<sqlite3_int64>(parent_id));
        if (!parent || parent.step() != SQLITE_ROW) {
            last_error_ = "Родительский кирпич не найден";
            return false;
        }
        const int inner_w = sqlite3_column_int(parent.s, 1) - 2 * kBrickPadding;
        const int inner_h = sqlite3_column_int(parent.s, 2) - 2 * kBrickPadding;
        if (sqlite3_column_int(parent.s, 0) != bookmark_id ||
            sqlite3_column_int64(parent.s, 3) != 0) {
            last_error_ = "Родитель должен быть активным кирпичом этой же закладки";
            return false;
        }
        if (geometry.x + geometry.width > inner_w || geometry.y + geometry.height > inner_h) {
            last_error_ = "Дочерний кирпич не помещается внутри родителя";
            return false;
        }
    }

    Stmt siblings(db_, "SELECT id, x, y, width, height FROM bricks "
                       "WHERE bookmark_id = ? AND COALESCE(parent_id, 0) = ? "
                       "AND id <> ? AND deleted_at = 0;");
    siblings.bind(1, static_cast<sqlite3_int64>(bookmark_id))
        .bind(2, static_cast<sqlite3_int64>(parent_id))
        .bind(3, static_cast<sqlite3_int64>(exclude_id));
    if (!siblings || !siblings.ok) {
        return sqlError("Не удалось проверить расположение кирпичей");
    }
    for (;;) {
        const int rc = siblings.step();
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return sqlError("Не удалось проверить расположение кирпичей");
        }
        const int sibling_id = sqlite3_column_int(siblings.s, 0);
        if (std::find(ignore_ids.begin(), ignore_ids.end(), sibling_id) != ignore_ids.end()) {
            continue;
        }
        const BrickGeometry other{sqlite3_column_int(siblings.s, 1),
                                  sqlite3_column_int(siblings.s, 2),
                                  sqlite3_column_int(siblings.s, 3),
                                  sqlite3_column_int(siblings.s, 4)};
        if (overlaps(geometry, other)) {
            last_error_ = "Кирпичи не должны пересекаться";
            return false;
        }
    }
    return true;
}

bool SnippetStore::nextRootGeometry(int bookmark_id, BrickGeometry& geometry) {
    Stmt rows(db_, "SELECT COUNT(*), COALESCE(MAX(y + height), 0) FROM bricks "
                   "WHERE bookmark_id = ? AND parent_id IS NULL AND deleted_at = 0;");
    rows.bind(1, static_cast<sqlite3_int64>(bookmark_id));
    if (!rows || rows.step() != SQLITE_ROW) {
        return sqlError("Не удалось определить позицию нового кирпича");
    }
    const bool has_roots = sqlite3_column_int64(rows.s, 0) > 0;
    const sqlite3_int64 bottom = sqlite3_column_int64(rows.s, 1);
    const sqlite3_int64 y = has_roots ? bottom + kBrickPadding : 0;
    if (y < 0 || y > kBrickMaxCoordinate - kBrickMinHeight) {
        last_error_ = "На холсте закладки закончилось место для нового кирпича";
        return false;
    }
    geometry = {0, static_cast<int>(y), kBrickMinWidth, kBrickMinHeight};
    return true;
}

bool SnippetStore::checkChildrenFit(int brick_id, const BrickGeometry& geometry,
                                    const std::vector<int>& ignore_ids) {
    Stmt children(db_, "SELECT id, x, y, width, height FROM bricks "
                       "WHERE parent_id = ? AND deleted_at = 0;");
    children.bind(1, static_cast<sqlite3_int64>(brick_id));
    if (!children || !children.ok) {
        return sqlError("Не удалось проверить вложенные кирпичи");
    }
    const sqlite3_int64 inner_w = static_cast<sqlite3_int64>(geometry.width) - 2 * kBrickPadding;
    const sqlite3_int64 inner_h = static_cast<sqlite3_int64>(geometry.height) - 2 * kBrickPadding;
    for (;;) {
        const int rc = children.step();
        if (rc == SQLITE_DONE) {
            break;
        }
        if (rc != SQLITE_ROW) {
            return sqlError("Не удалось проверить вложенные кирпичи");
        }
        const int child_id = sqlite3_column_int(children.s, 0);
        if (std::find(ignore_ids.begin(), ignore_ids.end(), child_id) != ignore_ids.end()) {
            continue;
        }
        const sqlite3_int64 x = sqlite3_column_int64(children.s, 1);
        const sqlite3_int64 y = sqlite3_column_int64(children.s, 2);
        const sqlite3_int64 width = sqlite3_column_int64(children.s, 3);
        const sqlite3_int64 height = sqlite3_column_int64(children.s, 4);
        if (x + width > inner_w || y + height > inner_h) {
            last_error_ = "Родитель слишком мал для вложенных кирпичей";
            return false;
        }
    }
    return true;
}

bool SnippetStore::loadTagsForSnippetIds(
    const std::vector<int>& snippet_ids,
    std::unordered_map<int, std::vector<std::string>>& tags) {
    tags.clear();
    if (snippet_ids.empty()) {
        return true;
    }
    std::vector<int> unique = snippet_ids;
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());

    constexpr std::size_t kChunkSize = 500;
    for (std::size_t begin = 0; begin < unique.size(); begin += kChunkSize) {
        const std::size_t count =
            std::min(kChunkSize, unique.size() - begin);
        std::string sql =
            "SELECT st.snippet_id, t.name FROM snippet_tags st "
            "JOIN tags t ON t.id = st.tag_id WHERE st.snippet_id IN (";
        for (std::size_t i = 0; i < count; ++i) {
            sql += i == 0 ? "?" : ",?";
        }
        sql += ") ORDER BY st.snippet_id, t.name;";

        Stmt rows(db_, sql.c_str());
        if (!rows) {
            return sqlError("Не удалось подготовить запрос тегов");
        }
        for (std::size_t i = 0; i < count; ++i) {
            rows.bind(static_cast<int>(i + 1),
                      static_cast<sqlite3_int64>(unique[begin + i]));
        }
        if (!rows.ok) {
            return sqlError("Не удалось привязать id сниппетов");
        }
        for (;;) {
            const int rc = rows.step();
            if (rc == SQLITE_DONE) {
                break;
            }
            if (rc != SQLITE_ROW) {
                return sqlError("Не удалось прочитать теги");
            }
            tags[sqlite3_column_int(rows.s, 0)].push_back(text(rows.s, 1));
        }
    }
    return true;
}

bool SnippetStore::parentIsDescendant(int brick_id, int possible_parent_id) {
    int current = possible_parent_id;
    while (current > 0) {
        if (current == brick_id) {
            return true;
        }
        Stmt parent(db_, "SELECT COALESCE(parent_id, 0) FROM bricks WHERE id = ?;");
        parent.bind(1, static_cast<sqlite3_int64>(current));
        if (!parent || parent.step() != SQLITE_ROW) {
            break;
        }
        current = sqlite3_column_int(parent.s, 0);
    }
    return false;
}

int SnippetStore::insertBrick(int bookmark_id, int snippet_id, int parent_id,
                              BrickGeometry geometry, BrickStyle style,
                              const std::string& command_separator) {
    if (!validStyle(style)) {
        last_error_ = "Некорректное скругление кирпича";
        return -1;
    }
    if (!validBrickComment(style.comment)) {
        last_error_ = "Комментарий кирпича длиннее 1024 символов";
        return -1;
    }
    if (!validCommandSeparator(command_separator)) {
        last_error_ = "Некорректный разделитель команд";
        return -1;
    }
    if (!checkBrickPlacement(bookmark_id, parent_id, 0, geometry)) {
        return -1;
    }
    Stmt next(db_, "SELECT COALESCE(MAX(position) + 1, 0) FROM bricks "
                   "WHERE bookmark_id = ? AND COALESCE(parent_id, 0) = ?;");
    next.bind(1, static_cast<sqlite3_int64>(bookmark_id))
        .bind(2, static_cast<sqlite3_int64>(parent_id));
    if (!next || next.step() != SQLITE_ROW) {
        sqlError("Не удалось определить позицию кирпича");
        return -1;
    }
    const int position = sqlite3_column_int(next.s, 0);

    Stmt ins(db_, "INSERT INTO bricks(bookmark_id, snippet_id, parent_id, position, "
                  "x, y, width, height, color, corner_radius, comment, command_separator) "
                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);");
    ins.bind(1, static_cast<sqlite3_int64>(bookmark_id));
    if (snippet_id > 0) {
        ins.bind(2, static_cast<sqlite3_int64>(snippet_id));
    } else {
        ins.bindNull(2);
    }
    if (parent_id > 0) {
        ins.bind(3, static_cast<sqlite3_int64>(parent_id));
    } else {
        ins.bindNull(3);
    }
    ins.bind(4, static_cast<sqlite3_int64>(position))
        .bind(5, static_cast<sqlite3_int64>(geometry.x))
        .bind(6, static_cast<sqlite3_int64>(geometry.y))
        .bind(7, static_cast<sqlite3_int64>(geometry.width))
        .bind(8, static_cast<sqlite3_int64>(geometry.height))
        .bind(9, static_cast<sqlite3_int64>(style.color))
        .bind(10, static_cast<sqlite3_int64>(style.corner_radius))
        .bind(11, style.comment)
        .bind(12, command_separator);
    if (!ins || !ins.ok || ins.step() != SQLITE_DONE) {
        sqlError("Не удалось создать кирпич");
        return -1;
    }
    const sqlite3_int64 id = sqlite3_last_insert_rowid(db_);
    if (id <= 0 || id > std::numeric_limits<int>::max()) {
        last_error_ = "Некорректный id нового кирпича";
        return -1;
    }
    return static_cast<int>(id);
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
    if (!ensureOpen()) {
        return -1;
    }
    if (strutil::trim(title).empty() || body.empty()) {
        last_error_ = "Название и тело команды не могут быть пустыми";
        return -1;
    }
    if (!validSnippetText(title, body)) {
        last_error_ = "Название длиннее 256 или тело команды длиннее 2048 символов";
        return -1;
    }
    if (!beginWrite()) {
        return -1;
    }

    sqlite3_int64 id = 0;
    {
        Stmt ins(db_, "INSERT INTO snippets(title, body, created_at, last_used, use_count) "
                      "VALUES (?, ?, ?, 0, 0);");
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
        BrickGeometry geometry;
        linked = nextRootGeometry(bookmark_id, geometry) &&
                 insertBrick(bookmark_id, static_cast<int>(id), 0, geometry, {}) > 0;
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
    if (!ensureOpen()) {
        return false;
    }
    if (strutil::trim(title).empty() || body.empty()) {
        last_error_ = "Название и тело команды не могут быть пустыми";
        return false;
    }
    if (!validSnippetText(title, body)) {
        last_error_ = "Название длиннее 256 или тело команды длиннее 2048 символов";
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
    if (!ensureOpen()) {
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = false;
    {
        // Сниппет с кирпичом удаляется мягко: корзина должна уметь его вернуть.
        const std::int64_t stamp = static_cast<std::int64_t>(std::time(nullptr));
        Stmt trash(db_, "UPDATE bricks SET deleted_at = ? WHERE snippet_id = ? AND deleted_at = 0 "
                        "AND bookmark_id IN (SELECT id FROM bookmarks WHERE deleted_at = 0);");
        trash.bind(1, stamp).bind(2, static_cast<sqlite3_int64>(id));
        if (!trash || !trash.ok || trash.step() != SQLITE_DONE) {
            sqlError("Не удалось удалить сниппет");
        } else if (sqlite3_changes(db_) > 0) {
            ok = true;
        } else {
            // Сниппет вне закладки (старый API) удаляем физически.
            Stmt del(db_, "DELETE FROM snippets WHERE id = ? "
                          "AND NOT EXISTS (SELECT 1 FROM bricks WHERE snippet_id = ?);");
            del.bind(1, static_cast<sqlite3_int64>(id)).bind(2, static_cast<sqlite3_int64>(id));
            if (!del || !del.ok || del.step() != SQLITE_DONE) {
                sqlError("Не удалось удалить сниппет");
            } else if (sqlite3_changes(db_) == 0) {
                last_error_ = "Сниппет не найден";
            } else {
                ok = true;
            }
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
    if (!ensureOpen()) {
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

bool SnippetStore::incrementUse(const std::vector<int>& ids) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    std::vector<int> unique = ids;
    std::sort(unique.begin(), unique.end());
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    if (unique.empty()) {
        return true;
    }
    if (!beginWrite()) {
        return false;
    }
    bool ok = true;
    {
        Stmt up(db_, "UPDATE snippets SET use_count = COALESCE(use_count, 0) + 1, last_used = ? "
                     "WHERE id = ?;");
        const std::int64_t stamp = static_cast<std::int64_t>(std::time(nullptr));
        if (!up || !up.ok) {
            ok = sqlError("Не удалось обновить статистику");
        }
        for (const int id : unique) {
            if (!ok) {
                break;
            }
            up.reset().bind(1, stamp).bind(2, static_cast<sqlite3_int64>(id));
            if (!up.ok || up.step() != SQLITE_DONE || sqlite3_changes(db_) == 0) {
                last_error_ = "Сниппет не найден";
                ok = false;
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

bool SnippetStore::pruneLogs() {
    if (!ensureOpen()) {
        return false;
    }
    const std::string sql =
        "DELETE FROM logs WHERE id NOT IN ("
        "SELECT id FROM logs ORDER BY id DESC LIMIT " +
        std::to_string(kMaxLogEntries) + ");";
    return exec(sql.c_str());
}

bool SnippetStore::addLog(const std::string& action, const std::string& message, bool is_error) {
    last_error_.clear();
    if (!ensureOpen()) {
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
    ++log_writes_since_prune_;
    if (log_writes_since_prune_ >= kLogPruneInterval) {
        log_writes_since_prune_ = 0;
        return pruneLogs();
    }
    return true;
}

int SnippetStore::countLogs(bool errors_only) {
    last_error_.clear();
    if (!ensureOpen()) {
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
    if (!ensureOpen()) {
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

bool SnippetStore::reorderBricks(int bookmark_id, int parent_id, const std::vector<int>& brick_ids) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!beginWrite()) {
        return false;
    }

    bool ok = true;
    {
        Stmt exists(db_, "SELECT 1 FROM bookmarks WHERE id = ? AND deleted_at = 0;");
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
            Stmt current(db_, "SELECT id FROM bricks WHERE bookmark_id = ? "
                              "AND COALESCE(parent_id, 0) = ? AND deleted_at = 0 ORDER BY id;");
            current.bind(1, static_cast<sqlite3_int64>(bookmark_id))
                .bind(2, static_cast<sqlite3_int64>(parent_id));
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
            std::vector<int> requested = brick_ids;
            std::sort(requested.begin(), requested.end());
            if (requested != actual) {
                last_error_ = "Порядок должен содержать все соседние кирпичи без повторов";
                ok = false;
            }
        }

        if (ok) {
            Stmt up(db_, "UPDATE bricks SET position = ? WHERE id = ?;");
            if (!up || !up.ok) {
                sqlError("Не удалось подготовить сохранение порядка");
                ok = false;
            }
            for (std::size_t i = 0; ok && i < brick_ids.size(); ++i) {
                up.reset()
                    .bind(1, static_cast<sqlite3_int64>(i))
                    .bind(2, static_cast<sqlite3_int64>(brick_ids[i]));
                if (!up.ok || up.step() != SQLITE_DONE) {
                    sqlError("Не удалось сохранить порядок кирпичей");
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
            last_error_ = "Не удалось сохранить порядок кирпичей";
        }
        rollbackQuietly();
    }
    return ok;
}

bool SnippetStore::reorderBookmark(int bookmark_id, const std::vector<int>& snippet_ids) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    std::vector<int> brick_ids;
    brick_ids.reserve(snippet_ids.size());
    for (const int snippet_id : snippet_ids) {
        Stmt st(db_, "SELECT id FROM bricks WHERE snippet_id = ? AND bookmark_id = ? "
                     "AND deleted_at = 0;");
        st.bind(1, static_cast<sqlite3_int64>(snippet_id))
            .bind(2, static_cast<sqlite3_int64>(bookmark_id));
        if (!st || st.step() != SQLITE_ROW) {
            last_error_ = "Сниппет не находится в активной закладке";
            return false;
        }
        brick_ids.push_back(sqlite3_column_int(st.s, 0));
    }
    return reorderBricks(bookmark_id, 0, brick_ids);
}

bool SnippetStore::linkBookmark(int bookmark_id, int snippet_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (bookmark_id <= 0) {
        last_error_ = "Некорректная закладка";
        return false;
    }
    {
        Stmt bookmark(db_, "SELECT 1 FROM bookmarks WHERE id = ? AND deleted_at = 0;");
        bookmark.bind(1, static_cast<sqlite3_int64>(bookmark_id));
        if (!bookmark || bookmark.step() != SQLITE_ROW) {
            last_error_ = "Закладка не найдена";
            return false;
        }
    }
    {
        Stmt snippet(db_, "SELECT 1 FROM snippets WHERE id = ?;");
        snippet.bind(1, static_cast<sqlite3_int64>(snippet_id));
        if (!snippet || snippet.step() != SQLITE_ROW) {
            last_error_ = "Сниппет не найден";
            return false;
        }
    }

    // snippet_id уникален, поэтому достаточно одной строки независимо от того,
    // активен кирпич или находится в корзине. Раньше trashed-кирпич не находился,
    // и повторный INSERT падал на UNIQUE(bricks.snippet_id).
    int existing_bookmark = 0;
    bool brick_deleted = false;
    bool bookmark_deleted = false;
    {
        Stmt existing(db_, "SELECT b.bookmark_id, b.deleted_at, bm.deleted_at "
                           "FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id "
                           "WHERE b.snippet_id = ?;");
        existing.bind(1, static_cast<sqlite3_int64>(snippet_id));
        if (!existing) {
            return sqlError("Не удалось проверить привязку сниппета");
        }
        const int rc = existing.step();
        if (rc == SQLITE_ROW) {
            existing_bookmark = sqlite3_column_int(existing.s, 0);
            brick_deleted = sqlite3_column_int64(existing.s, 1) != 0;
            bookmark_deleted = sqlite3_column_int64(existing.s, 2) != 0;
        } else if (rc != SQLITE_DONE) {
            return sqlError("Не удалось проверить привязку сниппета");
        }
    }
    if (existing_bookmark != 0) {
        if (brick_deleted || bookmark_deleted) {
            last_error_ = "Сниппет находится в корзине";
            return false;
        }
        if (existing_bookmark == bookmark_id) {
            return true;
        }
        last_error_ = "Сниппет уже привязан к другой закладке";
        return false;
    }

    if (!beginWrite()) {
        return false;
    }
    BrickGeometry geometry;
    bool ok = nextRootGeometry(bookmark_id, geometry) &&
              insertBrick(bookmark_id, snippet_id, 0, geometry, {}) > 0;
    if (ok) {
        ok = commitWrite();
    }
    if (!ok) {
        rollbackQuietly();
    }
    return ok;
}

bool SnippetStore::setSnippetStats(int snippet_id, int use_count, std::int64_t created_at,
                                   std::int64_t last_used) {
    last_error_.clear();
    if (!ensureOpen()) {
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
    if (!ensureOpen()) {
        return out;
    }
    Stmt st(db_, "SELECT id, name, color, deleted_at FROM bookmarks "
                 "WHERE deleted_at = 0 ORDER BY position, id;");
    if (!st) {
        sqlError("Не удалось прочитать закладки");
        return out;
    }
    int rc = SQLITE_ROW;
    while ((rc = st.step()) == SQLITE_ROW) {
        out.push_back(Bookmark{sqlite3_column_int(st.s, 0), text(st.s, 1),
                               static_cast<std::uint32_t>(sqlite3_column_int64(st.s, 2)),
                               sqlite3_column_int64(st.s, 3)});
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать закладки");
        return {};
    }
    return out;
}

int SnippetStore::addBookmark(const std::string& name) {
    last_error_.clear();
    if (!ensureOpen()) {
        return -1;
    }
    const std::string clean = strutil::trim(name);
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
    if (!ensureOpen()) {
        return false;
    }
    const std::string clean = strutil::trim(name);
    if (clean.empty()) {
        last_error_ = "Название закладки не может быть пустым";
        return false;
    }
    Stmt up(db_, "UPDATE bookmarks SET name = ? WHERE id = ? AND deleted_at = 0;");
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

bool SnippetStore::setBookmarkColor(int id, std::uint32_t color) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    Stmt up(db_, "UPDATE bookmarks SET color = ? WHERE id = ? AND deleted_at = 0;");
    up.bind(1, static_cast<sqlite3_int64>(color)).bind(2, static_cast<sqlite3_int64>(id));
    if (!up || !up.ok || up.step() != SQLITE_DONE) {
        return sqlError("Не удалось сохранить цвет закладки");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Закладка не найдена";
        return false;
    }
    return true;
}

bool SnippetStore::removeBookmark(int id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    // Мягкое удаление: кирпичи и дерево остаются на месте и доступны в корзине.
    Stmt st(db_, "UPDATE bookmarks SET deleted_at = ? WHERE id = ? AND deleted_at = 0;");
    st.bind(1, static_cast<std::int64_t>(std::time(nullptr)))
        .bind(2, static_cast<sqlite3_int64>(id));
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось удалить закладку");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Закладка не найдена";
        return false;
    }
    return true;
}

bool SnippetStore::restoreBookmark(int bookmark_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    Stmt st(db_, "UPDATE bookmarks SET deleted_at = 0 WHERE id = ? AND deleted_at <> 0;");
    st.bind(1, static_cast<sqlite3_int64>(bookmark_id));
    const int rc = st && st.ok ? st.step() : SQLITE_ERROR;
    if (rc == SQLITE_CONSTRAINT) {
        last_error_ = "Активная закладка с таким названием уже есть";
        return false;
    }
    if (rc != SQLITE_DONE) {
        return sqlError("Не удалось восстановить закладку");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Удалённая закладка не найдена";
        return false;
    }
    return true;
}

std::vector<Brick> SnippetStore::getBrickTree(int bookmark_id) {
    last_error_.clear();
    std::vector<Brick> out;
    if (!ensureOpen()) {
        return out;
    }
    Stmt rows(db_, "SELECT b.id, b.bookmark_id, COALESCE(b.snippet_id, 0), "
                   "COALESCE(b.parent_id, 0), b.position, b.x, b.y, b.width, b.height, "
                   "b.color, b.corner_radius, b.comment, b.deleted_at, b.command_separator, "
                   "s.id, s.title, s.body, s.created_at, s.last_used, s.use_count "
                   "FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id "
                   "LEFT JOIN snippets s ON s.id = b.snippet_id "
                   "WHERE b.bookmark_id = ? AND b.deleted_at = 0 AND bm.deleted_at = 0 "
                   "ORDER BY b.position, b.id;");
    rows.bind(1, static_cast<sqlite3_int64>(bookmark_id));
    if (!rows || !rows.ok) {
        sqlError("Не удалось прочитать кирпичи");
        return out;
    }
    std::vector<int> snippet_ids;
    int rc = SQLITE_ROW;
    while ((rc = rows.step()) == SQLITE_ROW) {
        Brick brick = readBrick(rows.s);
        if (brick.snippet_id > 0) {
            if (sqlite3_column_type(rows.s, 14) == SQLITE_NULL) {
                last_error_ = "Сниппет кирпича не найден";
                return {};
            }
            brick.snippet = readSnippetRow(rows.s, 14);
            snippet_ids.push_back(brick.snippet_id);
        }
        out.push_back(std::move(brick));
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать кирпичи");
        return {};
    }
    std::unordered_map<int, std::vector<std::string>> tags;
    if (!loadTagsForSnippetIds(snippet_ids, tags)) {
        return {};
    }
    for (Brick& brick : out) {
        if (brick.snippet.has_value()) {
            brick.snippet->tags = std::move(tags[brick.snippet->id]);
        }
    }
    return buildForest(std::move(out), false);
}

std::vector<Brick> SnippetStore::getTrashBricks() {
    last_error_.clear();
    std::vector<Brick> out;
    if (!ensureOpen()) {
        return out;
    }
    Stmt rows(db_, R"SQL(
        WITH RECURSIVE
        roots(id) AS (
            SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
            WHERE bm.deleted_at > 0
            UNION
            SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
            WHERE bm.deleted_at = 0 AND b.deleted_at > 0
        ),
        tree(id) AS (
            SELECT id FROM roots
            UNION
            SELECT b.id FROM bricks b JOIN tree t ON b.parent_id = t.id
        )
        SELECT b.id, b.bookmark_id, COALESCE(b.snippet_id, 0),
               COALESCE(b.parent_id, 0), b.position, b.x, b.y, b.width, b.height,
               b.color, b.corner_radius, b.comment, b.deleted_at, b.command_separator,
               s.id, s.title, s.body, s.created_at, s.last_used, s.use_count
        FROM bricks b JOIN tree t ON t.id = b.id
        LEFT JOIN snippets s ON s.id = b.snippet_id
        ORDER BY b.bookmark_id, b.position, b.id;
    )SQL");
    if (!rows) {
        sqlError("Не удалось прочитать корзину");
        return out;
    }
    std::vector<int> snippet_ids;
    int rc = SQLITE_ROW;
    while ((rc = rows.step()) == SQLITE_ROW) {
        Brick brick = readBrick(rows.s);
        if (brick.snippet_id > 0) {
            if (sqlite3_column_type(rows.s, 14) == SQLITE_NULL) {
                last_error_ = "Сниппет кирпича не найден";
                return {};
            }
            brick.snippet = readSnippetRow(rows.s, 14);
            snippet_ids.push_back(brick.snippet_id);
        }
        out.push_back(std::move(brick));
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать корзину");
        return {};
    }
    std::unordered_map<int, std::vector<std::string>> tags;
    if (!loadTagsForSnippetIds(snippet_ids, tags)) {
        return {};
    }
    for (Brick& brick : out) {
        if (brick.snippet.has_value()) {
            brick.snippet->tags = std::move(tags[brick.snippet->id]);
        }
    }
    return buildForest(std::move(out), true);
}

int SnippetStore::addBrick(const BrickDraft& draft) {
    last_error_.clear();
    if (!ensureOpen()) {
        return -1;
    }
    const bool has_snippet = !draft.title.empty() || !draft.body.empty();
    if (has_snippet && (strutil::trim(draft.title).empty() || draft.body.empty())) {
        last_error_ = "Название и тело команды не могут быть пустыми";
        return -1;
    }
    if (has_snippet && !validSnippetText(draft.title, draft.body)) {
        last_error_ = "Название длиннее 256 или тело команды длиннее 2048 символов";
        return -1;
    }
    if (!beginWrite()) {
        return -1;
    }
    int snippet_id = 0;
    bool ok = true;
    if (has_snippet) {
        Stmt ins(db_, "INSERT INTO snippets(title, body, created_at, last_used, use_count) "
                      "VALUES (?, ?, ?, ?, ?);");
        const std::int64_t created = draft.created_at > 0
                                         ? draft.created_at
                                         : static_cast<std::int64_t>(std::time(nullptr));
        ins.bind(1, draft.title).bind(2, draft.body).bind(3, created)
            .bind(4, std::max<std::int64_t>(0, draft.last_used))
            .bind(5, static_cast<sqlite3_int64>(std::max(0, draft.use_count)));
        if (!ins || !ins.ok || ins.step() != SQLITE_DONE) {
            ok = sqlError("Не удалось добавить сниппет");
        } else {
            const sqlite3_int64 id = sqlite3_last_insert_rowid(db_);
            if (id <= 0 || id > std::numeric_limits<int>::max()) {
                last_error_ = "Некорректный id нового сниппета";
                ok = false;
            } else {
                snippet_id = static_cast<int>(id);
                ok = saveTags(snippet_id, draft.tags);
            }
        }
    }
    const int brick_id = ok ? insertBrick(draft.bookmark_id, snippet_id, draft.parent_id,
                                          draft.geometry, draft.style,
                                          draft.command_separator)
                            : -1;
    if (brick_id <= 0 || !commitWrite()) {
        rollbackQuietly();
        return -1;
    }
    return brick_id;
}

int SnippetStore::addEmptyBrick(int bookmark_id, BrickGeometry geometry, BrickStyle style) {
    last_error_.clear();
    if (!ensureOpen()) {
        return -1;
    }
    BrickDraft draft;
    draft.bookmark_id = bookmark_id;
    draft.geometry = geometry;
    draft.style = std::move(style);
    return addBrick(draft);
}

bool SnippetStore::setBrickGeometry(int brick_id, BrickGeometry geometry) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!beginWrite()) {
        return false;
    }
    bool ok = true;
    {
        Stmt brick(db_, "SELECT bookmark_id, COALESCE(parent_id, 0) FROM bricks "
                        "WHERE id = ? AND deleted_at = 0;");
        brick.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!brick || brick.step() != SQLITE_ROW) {
            last_error_ = "Кирпич не найден";
            ok = false;
        } else {
            const int bookmark_id = sqlite3_column_int(brick.s, 0);
            const int parent_id = sqlite3_column_int(brick.s, 1);
            ok = checkBrickPlacement(bookmark_id, parent_id, brick_id, geometry);
            if (ok) {
                Stmt children(db_, "SELECT x, y, width, height FROM bricks "
                                   "WHERE parent_id = ? AND deleted_at = 0;");
                children.bind(1, static_cast<sqlite3_int64>(brick_id));
                const int inner_w = geometry.width - 2 * kBrickPadding;
                const int inner_h = geometry.height - 2 * kBrickPadding;
                int rc = SQLITE_ROW;
                while (ok && (rc = children.step()) == SQLITE_ROW) {
                    if (sqlite3_column_int(children.s, 0) + sqlite3_column_int(children.s, 2) > inner_w ||
                        sqlite3_column_int(children.s, 1) + sqlite3_column_int(children.s, 3) > inner_h) {
                        last_error_ = "Родитель слишком мал для вложенных кирпичей";
                        ok = false;
                    }
                }
                if (ok && rc != SQLITE_DONE) {
                    ok = sqlError("Не удалось проверить вложенные кирпичи");
                }
            }
            if (ok) {
                Stmt up(db_, "UPDATE bricks SET x = ?, y = ?, width = ?, height = ? WHERE id = ?;");
                up.bind(1, static_cast<sqlite3_int64>(geometry.x))
                    .bind(2, static_cast<sqlite3_int64>(geometry.y))
                    .bind(3, static_cast<sqlite3_int64>(geometry.width))
                    .bind(4, static_cast<sqlite3_int64>(geometry.height))
                    .bind(5, static_cast<sqlite3_int64>(brick_id));
                if (!up || !up.ok || up.step() != SQLITE_DONE) {
                    ok = sqlError("Не удалось сохранить геометрию кирпича");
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

bool SnippetStore::setBrickGeometryBatch(const std::vector<BrickGeometryUpdate>& updates,
                                         const std::vector<int>& ignore_ids) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (updates.empty()) {
        return true;
    }
    std::unordered_set<int> updated_ids;
    for (const BrickGeometryUpdate& update : updates) {
        if (!validGeometry(update.geometry)) {
            last_error_ = "Некорректные координаты или размер кирпича";
            return false;
        }
        if (!updated_ids.insert(update.id).second) {
            last_error_ = "Раскладка содержит повторяющийся кирпич";
            return false;
        }
        if (std::find(ignore_ids.begin(), ignore_ids.end(), update.id) != ignore_ids.end()) {
            last_error_ = "Перемещаемый кирпич не может одновременно обновляться и игнорироваться";
            return false;
        }
    }
    if (!beginWrite()) {
        return false;
    }
    bool ok = true;
    {
        Stmt up(db_, "UPDATE bricks SET x = ?, y = ?, width = ?, height = ? "
                     "WHERE id = ? AND deleted_at = 0;");
        if (!up || !up.ok) {
            ok = sqlError("Не удалось подготовить раскладку кирпичей");
        }
        for (const BrickGeometryUpdate& update : updates) {
            if (!ok) {
                break;
            }
            up.reset().bind(1, static_cast<sqlite3_int64>(update.geometry.x))
                .bind(2, static_cast<sqlite3_int64>(update.geometry.y))
                .bind(3, static_cast<sqlite3_int64>(update.geometry.width))
                .bind(4, static_cast<sqlite3_int64>(update.geometry.height))
                .bind(5, static_cast<sqlite3_int64>(update.id));
            if (!up.ok || up.step() != SQLITE_DONE || sqlite3_changes(db_) == 0) {
                last_error_ = "Кирпич для раскладки не найден";
                ok = false;
            }
        }
    }

    // Проверяем уже применённую итоговую раскладку. Это позволяет атомарно
    // менять местами нескольких соседей, не запрещая временные пересечения.
    for (const BrickGeometryUpdate& update : updates) {
        if (!ok) {
            break;
        }
        Stmt brick(db_, "SELECT bookmark_id, COALESCE(parent_id, 0) FROM bricks "
                        "WHERE id = ? AND deleted_at = 0;");
        brick.bind(1, static_cast<sqlite3_int64>(update.id));
        if (!brick || brick.step() != SQLITE_ROW) {
            last_error_ = "Кирпич для раскладки не найден";
            ok = false;
            break;
        }
        const int bookmark_id = sqlite3_column_int(brick.s, 0);
        const int parent_id = sqlite3_column_int(brick.s, 1);
        if (!checkBrickPlacement(bookmark_id, parent_id, update.id,
                                 update.geometry, ignore_ids) ||
            !checkChildrenFit(update.id, update.geometry, ignore_ids)) {
            ok = false;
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

bool SnippetStore::applyBrickGeometryPlan(const std::vector<BrickGeometryUpdate>& updates) {
    return runInTransaction([&]() -> bool {
        for (const BrickGeometryUpdate& update : updates) {
            if (!setBrickGeometry(update.id, update.geometry)) {
                return false;
            }
        }
        return true;
    });
}

bool SnippetStore::growBrickToFitChildren(int brick_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    BrickGeometry geometry;
    {
        Stmt brick(db_, "SELECT x, y, width, height FROM bricks WHERE id = ? AND deleted_at = 0;");
        brick.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!brick || brick.step() != SQLITE_ROW) {
            last_error_ = "Кирпич не найден";
            return false;
        }
        geometry = {sqlite3_column_int(brick.s, 0), sqlite3_column_int(brick.s, 1),
                    sqlite3_column_int(brick.s, 2), sqlite3_column_int(brick.s, 3)};
    }
    std::vector<BrickGeometry> children;
    {
        Stmt rows(db_, "SELECT x, y, width, height FROM bricks WHERE parent_id = ? AND deleted_at = 0;");
        rows.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!rows || !rows.ok) {
            return sqlError("Не удалось прочитать дочерние кирпичи");
        }
        int rc = SQLITE_ROW;
        while ((rc = rows.step()) == SQLITE_ROW) {
            children.push_back({sqlite3_column_int(rows.s, 0), sqlite3_column_int(rows.s, 1),
                                sqlite3_column_int(rows.s, 2), sqlite3_column_int(rows.s, 3)});
        }
        if (rc != SQLITE_DONE) {
            return sqlError("Не удалось прочитать дочерние кирпичи");
        }
    }
    const BrickGeometry required = requiredParentGeometry(geometry, children);
    if (required.width == geometry.width && required.height == geometry.height) {
        return true;
    }
    return setBrickGeometry(brick_id, required);
}

bool SnippetStore::growBrickForChild(int brick_id, BrickGeometry child_geometry) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!validGeometry(child_geometry)) {
        last_error_ = "Некорректные координаты или размер дочернего кирпича";
        return false;
    }
    BrickGeometry geometry;
    {
        Stmt brick(db_, "SELECT x, y, width, height FROM bricks WHERE id = ? AND deleted_at = 0;");
        brick.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!brick || brick.step() != SQLITE_ROW) {
            last_error_ = "Кирпич не найден";
            return false;
        }
        geometry = {sqlite3_column_int(brick.s, 0), sqlite3_column_int(brick.s, 1),
                    sqlite3_column_int(brick.s, 2), sqlite3_column_int(brick.s, 3)};
    }
    std::vector<BrickGeometry> children{child_geometry};
    {
        Stmt rows(db_, "SELECT x, y, width, height FROM bricks WHERE parent_id = ? AND deleted_at = 0;");
        rows.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!rows || !rows.ok) {
            return sqlError("Не удалось прочитать дочерние кирпичи");
        }
        int rc = SQLITE_ROW;
        while ((rc = rows.step()) == SQLITE_ROW) {
            children.push_back({sqlite3_column_int(rows.s, 0), sqlite3_column_int(rows.s, 1),
                                sqlite3_column_int(rows.s, 2), sqlite3_column_int(rows.s, 3)});
        }
        if (rc != SQLITE_DONE) {
            return sqlError("Не удалось прочитать дочерние кирпичи");
        }
    }
    const BrickGeometry required = requiredParentGeometry(geometry, children);
    if (required.width == geometry.width && required.height == geometry.height) {
        return true;
    }
    return setBrickGeometry(brick_id, required);
}

bool SnippetStore::setBrickStyle(int brick_id, BrickStyle style) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!validStyle(style)) {
        last_error_ = "Некорректное скругление кирпича";
        return false;
    }
    if (!validBrickComment(style.comment)) {
        last_error_ = "Комментарий кирпича длиннее 1024 символов";
        return false;
    }
    Stmt up(db_, "UPDATE bricks SET color = ?, corner_radius = ?, comment = ? "
                 "WHERE id = ? AND deleted_at = 0 AND bookmark_id IN "
                 "(SELECT id FROM bookmarks WHERE deleted_at = 0);");
    up.bind(1, static_cast<sqlite3_int64>(style.color))
        .bind(2, static_cast<sqlite3_int64>(style.corner_radius))
        .bind(3, style.comment)
        .bind(4, static_cast<sqlite3_int64>(brick_id));
    if (!up || !up.ok || up.step() != SQLITE_DONE) {
        return sqlError("Не удалось сохранить свойства кирпича");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Кирпич не найден";
        return false;
    }
    return true;
}

bool SnippetStore::setBrickProperties(int brick_id, BrickStyle style,
                                      const std::string& command_separator) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!validStyle(style)) {
        last_error_ = "Некорректное скругление кирпича";
        return false;
    }
    if (!validBrickComment(style.comment)) {
        last_error_ = "Комментарий кирпича длиннее 1024 символов";
        return false;
    }
    if (!validCommandSeparator(command_separator)) {
        last_error_ = "Некорректный разделитель команд";
        return false;
    }
    Stmt up(db_, "UPDATE bricks SET color = ?, corner_radius = ?, comment = ?, "
                 "command_separator = ? WHERE id = ? AND deleted_at = 0 AND bookmark_id IN "
                 "(SELECT id FROM bookmarks WHERE deleted_at = 0);");
    up.bind(1, static_cast<sqlite3_int64>(style.color))
        .bind(2, static_cast<sqlite3_int64>(style.corner_radius))
        .bind(3, style.comment)
        .bind(4, command_separator)
        .bind(5, static_cast<sqlite3_int64>(brick_id));
    if (!up || !up.ok || up.step() != SQLITE_DONE) {
        return sqlError("Не удалось сохранить свойства кирпича");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Кирпич не найден";
        return false;
    }
    return true;
}

bool SnippetStore::moveBrick(int brick_id, int new_parent_id, BrickGeometry geometry) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (new_parent_id < 0) {
        last_error_ = "Некорректный родительский кирпич";
        return false;
    }
    if (new_parent_id == brick_id || parentIsDescendant(brick_id, new_parent_id)) {
        last_error_ = "Нельзя вложить кирпич в самого себя или своего потомка";
        return false;
    }
    if (!beginWrite()) {
        return false;
    }
    bool ok = true;
    {
        Stmt brick(db_, "SELECT bookmark_id, COALESCE(parent_id, 0), position, deleted_at "
                        "FROM bricks WHERE id = ?;");
        brick.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!brick || brick.step() != SQLITE_ROW || sqlite3_column_int64(brick.s, 3) != 0) {
            last_error_ = "Кирпич не найден";
            ok = false;
        } else {
            const int bookmark_id = sqlite3_column_int(brick.s, 0);
            const int old_parent_id = sqlite3_column_int(brick.s, 1);
            int position = sqlite3_column_int(brick.s, 2);
            ok = checkBrickPlacement(bookmark_id, new_parent_id, brick_id, geometry) &&
                checkChildrenFit(brick_id, geometry);
            if (ok && old_parent_id != new_parent_id) {
                Stmt next(db_, "SELECT COALESCE(MAX(position) + 1, 0) FROM bricks "
                               "WHERE bookmark_id = ? AND COALESCE(parent_id, 0) = ? "
                               "AND deleted_at = 0;");
                next.bind(1, static_cast<sqlite3_int64>(bookmark_id))
                    .bind(2, static_cast<sqlite3_int64>(new_parent_id));
                if (!next || next.step() != SQLITE_ROW) {
                    ok = sqlError("Не удалось определить позицию кирпича");
                } else {
                    position = sqlite3_column_int(next.s, 0);
                }
            }
            if (ok) {
                Stmt up(db_, "UPDATE bricks SET parent_id = ?, position = ?, x = ?, y = ?, "
                             "width = ?, height = ? WHERE id = ?;");
                if (new_parent_id > 0) {
                    up.bind(1, static_cast<sqlite3_int64>(new_parent_id));
                } else {
                    up.bindNull(1);
                }
                up.bind(2, static_cast<sqlite3_int64>(position))
                    .bind(3, static_cast<sqlite3_int64>(geometry.x))
                    .bind(4, static_cast<sqlite3_int64>(geometry.y))
                    .bind(5, static_cast<sqlite3_int64>(geometry.width))
                    .bind(6, static_cast<sqlite3_int64>(geometry.height))
                    .bind(7, static_cast<sqlite3_int64>(brick_id));
                if (!up || !up.ok || up.step() != SQLITE_DONE) {
                    ok = sqlError("Не удалось переместить кирпич");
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

bool SnippetStore::trashBrick(int brick_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    Stmt st(db_, "UPDATE bricks SET deleted_at = ? WHERE id = ? AND deleted_at = 0 "
                 "AND bookmark_id IN (SELECT id FROM bookmarks WHERE deleted_at = 0);");
    st.bind(1, static_cast<std::int64_t>(std::time(nullptr)))
        .bind(2, static_cast<sqlite3_int64>(brick_id));
    if (!st || !st.ok || st.step() != SQLITE_DONE) {
        return sqlError("Не удалось удалить кирпич");
    }
    if (sqlite3_changes(db_) == 0) {
        last_error_ = "Кирпич не найден";
        return false;
    }
    return true;
}

bool SnippetStore::restoreBrick(int brick_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!beginWrite()) {
        return false;
    }
    bool ok = true;
    {
        Stmt brick(db_, "SELECT bookmark_id, COALESCE(parent_id, 0), x, y, width, height, deleted_at "
                        "FROM bricks WHERE id = ?;");
        brick.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!brick || brick.step() != SQLITE_ROW || sqlite3_column_int64(brick.s, 6) == 0) {
            last_error_ = "Кирпич не найден в корзине";
            ok = false;
        } else {
            const int bookmark_id = sqlite3_column_int(brick.s, 0);
            const int parent_id = sqlite3_column_int(brick.s, 1);
            const BrickGeometry geometry{sqlite3_column_int(brick.s, 2), sqlite3_column_int(brick.s, 3),
                                         sqlite3_column_int(brick.s, 4), sqlite3_column_int(brick.s, 5)};
            ok = checkBrickPlacement(bookmark_id, parent_id, brick_id, geometry) &&
                checkChildrenFit(brick_id, geometry);
            if (ok) {
                Stmt up(db_, "UPDATE bricks SET deleted_at = 0 WHERE id = ?;");
                up.bind(1, static_cast<sqlite3_int64>(brick_id));
                if (!up || !up.ok || up.step() != SQLITE_DONE) {
                    ok = sqlError("Не удалось восстановить кирпич");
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

bool SnippetStore::restoreFromTrash(int brick_id) {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    bool bookmark_deleted = false;
    bool brick_deleted = false;
    int bookmark_id = 0;
    {
        Stmt st(db_, "SELECT b.deleted_at, b.bookmark_id, bm.deleted_at "
                     "FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id WHERE b.id = ?;");
        st.bind(1, static_cast<sqlite3_int64>(brick_id));
        if (!st || st.step() != SQLITE_ROW) {
            last_error_ = "Кирпич не найден";
            return false;
        }
        brick_deleted = sqlite3_column_int64(st.s, 0) != 0;
        bookmark_id = sqlite3_column_int(st.s, 1);
        bookmark_deleted = sqlite3_column_int64(st.s, 2) != 0;
    }
    if (!bookmark_deleted && !brick_deleted) {
        last_error_ = "Кирпич не находится в корзине";
        return false;
    }
    return runInTransaction([&]() -> bool {
        if (bookmark_deleted && !restoreBookmark(bookmark_id)) {
            return false;
        }
        if (brick_deleted && !restoreBrick(brick_id)) {
            return false;
        }
        return true;
    });
}

bool SnippetStore::purgeTrash() {
    last_error_.clear();
    if (!ensureOpen()) {
        return false;
    }
    if (!beginWrite()) {
        return false;
    }
    const bool ok = exec(R"SQL(
        DELETE FROM snippets WHERE id IN (
            WITH RECURSIVE
            roots(id) AS (
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE bm.deleted_at > 0
                UNION
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE bm.deleted_at = 0 AND b.deleted_at > 0
            ),
            tree(id) AS (
                SELECT id FROM roots
                UNION
                SELECT b.id FROM bricks b JOIN tree t ON b.parent_id = t.id
            )
            SELECT DISTINCT b.snippet_id FROM bricks b JOIN tree t ON t.id = b.id
            WHERE b.snippet_id IS NOT NULL
        );
        DELETE FROM bricks WHERE bookmark_id IN (SELECT id FROM bookmarks WHERE deleted_at > 0);
        DELETE FROM bricks WHERE deleted_at > 0;
        DELETE FROM bookmarks WHERE deleted_at > 0;
        DELETE FROM tags WHERE id NOT IN (SELECT tag_id FROM snippet_tags);
    )SQL") && commitWrite();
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

std::vector<Snippet> SnippetStore::searchTrash(const std::string& query_text) {
    return query(query_text, 0, true);
}

std::vector<Snippet> SnippetStore::query(const std::string& filter, int bookmark_id, bool trashed) {
    last_error_.clear();
    std::vector<Snippet> out;
    if (!ensureOpen()) {
        return out;
    }

    const char* sql = nullptr;
    bool bind_bookmark = false;
    if (trashed) {
        sql = R"SQL(
            WITH RECURSIVE
            roots(id) AS (
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE bm.deleted_at > 0
                UNION
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE bm.deleted_at = 0 AND b.deleted_at > 0
            ),
            tree(id) AS (
                SELECT id FROM roots
                UNION
                SELECT b.id FROM bricks b JOIN tree t ON b.parent_id = t.id
            )
            SELECT s.id, s.title, s.body, s.created_at, s.last_used, s.use_count
            FROM bricks b JOIN tree t ON t.id = b.id JOIN snippets s ON s.id = b.snippet_id
            WHERE (?1 = '' OR snip_contains(s.title, ?1) OR snip_contains(s.body, ?1))
            ORDER BY b.bookmark_id, b.position, b.id;
        )SQL";
    } else if (bookmark_id > 0) {
        sql = R"SQL(
            WITH RECURSIVE
            hidden(id) AS (
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE b.deleted_at > 0 OR bm.deleted_at > 0
                UNION
                SELECT b.id FROM bricks b JOIN hidden h ON b.parent_id = h.id
            )
            SELECT s.id, s.title, s.body, s.created_at, s.last_used, s.use_count
            FROM snippets s JOIN bricks b ON b.snippet_id = s.id
            WHERE b.bookmark_id = ?2 AND b.deleted_at = 0
              AND b.id NOT IN (SELECT id FROM hidden)
              AND EXISTS (SELECT 1 FROM bookmarks bm WHERE bm.id = b.bookmark_id AND bm.deleted_at = 0)
              AND (?1 = '' OR snip_contains(s.title, ?1) OR snip_contains(s.body, ?1))
            ORDER BY b.position, b.id;
        )SQL";
        bind_bookmark = true;
    } else {
        sql = R"SQL(
            WITH RECURSIVE
            hidden(id) AS (
                SELECT b.id FROM bricks b JOIN bookmarks bm ON bm.id = b.bookmark_id
                WHERE b.deleted_at > 0 OR bm.deleted_at > 0
                UNION
                SELECT b.id FROM bricks b JOIN hidden h ON b.parent_id = h.id
            )
            SELECT s.id, s.title, s.body, s.created_at, s.last_used, s.use_count FROM snippets s
            WHERE (?1 = '' OR snip_contains(s.title, ?1) OR snip_contains(s.body, ?1))
              AND NOT EXISTS (
                  SELECT 1 FROM bricks b JOIN hidden h ON h.id = b.id
                  WHERE b.snippet_id = s.id
              )
            ORDER BY s.id;
        )SQL";
    }
    Stmt rows(db_, sql);
    if (!rows) {
        sqlError("Не удалось подготовить запрос");
        return out;
    }
    rows.bind(1, filter);
    if (bind_bookmark) {
        rows.bind(2, static_cast<sqlite3_int64>(bookmark_id));
    }
    if (!rows.ok) {
        sqlError("Не удалось привязать фильтр");
        return out;
    }

    std::vector<int> snippet_ids;
    int rc = SQLITE_ROW;
    while ((rc = rows.step()) == SQLITE_ROW) {
        Snippet snippet = readSnippetRow(rows.s);
        snippet_ids.push_back(snippet.id);
        out.push_back(std::move(snippet));
    }
    if (rc != SQLITE_DONE) {
        sqlError("Не удалось прочитать сниппеты");
        return {};
    }
    std::unordered_map<int, std::vector<std::string>> tags;
    if (!loadTagsForSnippetIds(snippet_ids, tags)) {
        return {};
    }
    for (Snippet& snippet : out) {
        snippet.tags = std::move(tags[snippet.id]);
    }
    return out;
}
