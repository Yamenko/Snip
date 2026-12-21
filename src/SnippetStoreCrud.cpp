// snip — SnippetStore: CRUD сниппетов, теги, закладки, поиск и статистика.

#include "SnippetStore.h"

#include "SnippetStoreInternal.h"
#include "Text.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace store_detail;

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
