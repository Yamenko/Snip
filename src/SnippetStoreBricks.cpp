// snip — SnippetStore: дерево кирпичей, геометрия, перемещение и корзина.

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
#include <unordered_set>
#include <utility>
#include <vector>

using namespace store_detail;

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

