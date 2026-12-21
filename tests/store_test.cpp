// snip — тесты хранилища и модели кирпичей (без UI).

#include "Json.h"
#include "SnippetStore.h"
#include "Text.h"
#include "Transfer.h"

#include <sqlite3.h>

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <algorithm>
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

#define CHECK(condition)                                                           \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(condition)) {                                                        \
            ++g_failures;                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                          \
    } while (false)

void removeDbFiles(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
    for (const char* suffix : {"-journal", "-wal", "-shm"}) {
        std::filesystem::path sidecar = path;
        sidecar += suffix;
        std::filesystem::remove(sidecar, ec);
    }
}

bool execSql(const std::filesystem::path& path, const char* sql) {
    sqlite3* db = nullptr;
    const std::string name = path.u8string();
    if (sqlite3_open(name.c_str(), &db) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    const bool ok = sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return ok;
}

const Brick* findRoot(const std::vector<Brick>& roots, int id) {
    for (const Brick& brick : roots) {
        if (brick.id == id) {
            return &brick;
        }
    }
    return nullptr;
}

bool hasTag(const Snippet& snippet, const std::string& tag) {
    for (const std::string& current : snippet.tags) {
        if (current == tag) {
            return true;
        }
    }
    return false;
}

} // namespace

int main() {
    namespace fs = std::filesystem;
    const fs::path db_path = fs::temp_directory_path() / "snip_bricks_test.db";
    removeDbFiles(db_path);

    {
        SnippetStore closed;
        CHECK(!closed.isOpen());
        CHECK(closed.getBrickTree(1).empty());
        CHECK(closed.addEmptyBrick(1, {}) == -1);
        CHECK(closed.getBookmarks().empty());
        CHECK(!closed.lastError().empty());
    }

    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));
        CHECK(store.isOpen());
        std::vector<Bookmark> bookmarks = store.getBookmarks();
        CHECK(bookmarks.size() == 1);
        CHECK(!bookmarks.empty() && bookmarks[0].name == "General");
        CHECK(!bookmarks.empty() && bookmarks[0].color == 0 && bookmarks[0].deleted_at == 0);
        const int general = bookmarks.empty() ? 0 : bookmarks[0].id;

        // --- Сниппеты и автоматически созданные кирпичи ----------------------
        const int s1 = store.add("One", "echo one", {"test", " tag ", "test"}, general);
        const int s2 = store.add("Two", "echo two", {}, general);
        CHECK(s1 > 0 && s2 > 0 && s1 != s2);
        CHECK(store.add("", "bad", {}, general) == -1);
        CHECK(store.add("Bad bookmark", "bad", {}, 999999) == -1);
        CHECK(store.getAll().size() == 2);
        std::vector<Brick> tree = store.getBrickTree(general);
        CHECK(tree.size() == 2);
        if (tree.size() == 2) {
            CHECK(tree[0].snippet_id == s1 && tree[1].snippet_id == s2);
            CHECK(tree[0].parent_id == 0 && tree[1].parent_id == 0);
            CHECK(tree[0].position < tree[1].position);
            CHECK(tree[0].geometry.width == kBrickMinWidth);
            CHECK(tree[0].geometry.height == kBrickMinHeight);
            CHECK(!tree[0].snippet.has_value() || hasTag(*tree[0].snippet, "test"));
            CHECK(tree[0].snippet.has_value() && tree[0].snippet->tags.size() == 2);
            CHECK(tree[0].geometry.y + tree[0].geometry.height <= tree[1].geometry.y);
        }
        const int brick1 = tree.empty() ? 0 : tree[0].id;
        const int brick2 = tree.size() < 2 ? 0 : tree[1].id;
        CHECK(brick1 > 0 && brick2 > 0);
        CHECK(store.getBookmarkSnippets(general).size() == 2);
        CHECK(store.search("two").size() == 1);
        CHECK(store.search("НЕТ-ТАКОГО").empty());

        CHECK(store.update(s1, "One fixed", "echo fixed", {"a"}));
        CHECK(store.search("fixed").size() == 1);
        CHECK(!store.update(999999, "x", "y", {}));

        // --- Статистика -------------------------------------------------------
        CHECK(store.incrementUse({s1, s2, s1}));
        const std::vector<Snippet> used = store.search("echo");
        CHECK(used.size() == 2);
        for (const Snippet& snippet : used) {
            CHECK(snippet.use_count == 1 && snippet.last_used > 0);
        }
        CHECK(!store.incrementUse({s1, 999999}));
        for (const Snippet& snippet : store.search("echo")) {
            CHECK(snippet.use_count == 1);
        }

        // --- Свойства кирпича и закладки -------------------------------------
        CHECK(store.setBrickStyle(brick1, {0x112233u, 12, "Описание группы"}));
        CHECK(!store.setBrickStyle(brick1, {0, -1, ""}));
        CHECK(!store.setBrickStyle(brick1, {0, kBrickMaxRadius + 1, ""}));
        tree = store.getBrickTree(general);
        CHECK(tree.size() == 2);
        if (!tree.empty()) {
            CHECK(tree[0].style.color == 0x112233u);
            CHECK(tree[0].style.corner_radius == 12);
            CHECK(tree[0].style.comment == "Описание группы");
            CHECK(tree[0].command_separator == " ");
        }
        CHECK(!store.setBrickProperties(brick1, {0x112233u, 12, "Описание группы"}, ""));
        CHECK(!store.setBrickProperties(
            brick1, {0x112233u, 12, "Описание группы"}, std::string(65, '&')));
        CHECK(store.setBrickProperties(brick1, {0x112233u, 12, "Описание группы"}, "&&"));
        tree = store.getBrickTree(general);
        CHECK(!tree.empty() && tree[0].command_separator == "&&");
        // Старый вызов изменения стиля не должен сбрасывать разделитель команд.
        CHECK(store.setBrickStyle(brick1, {0x112233u, 12, "Описание группы"}));
        tree = store.getBrickTree(general);
        CHECK(!tree.empty() && tree[0].command_separator == "&&");
        CHECK(store.setBookmarkColor(general, 0xAABBCCu));
        CHECK(store.renameBookmark(general, "Главная"));
        bookmarks = store.getBookmarks();
        CHECK(bookmarks.size() == 1 && bookmarks[0].name == "Главная");
        CHECK(bookmarks.size() == 1 && bookmarks[0].color == 0xAABBCCu);

        // --- Мягкое удаление и восстановление сниппета -----------------------
        CHECK(store.remove(s2));
        CHECK(store.getAll().size() == 1);
        CHECK(store.getBookmarkSnippets(general).size() == 1);
        CHECK(!store.remove(s2));
        std::vector<Brick> trash = store.getTrashBricks();
        CHECK(trash.size() == 1 && trash[0].id == brick2);
        CHECK(trash.size() == 1 && trash[0].snippet.has_value() && trash[0].snippet->id == s2);
        CHECK(store.restoreBrick(brick2));
        CHECK(store.getAll().size() == 2);
        CHECK(store.getTrashBricks().empty());
        CHECK(!store.restoreBrick(brick2));
        CHECK(store.trashBrick(brick2)); // останется в корзине до очистки

        // --- Свободная геометрия и вложенность -------------------------------
        const int nested = store.addBookmark("Вложенные");
        CHECK(nested > 0);
        CHECK(store.setBookmarkColor(nested, 0x334455u));
        const int parent = store.addEmptyBrick(nested, {30, 0, 20, 12}, {0, 6, "Родитель"});
        const int child1 = store.addEmptyBrick(nested, {0, 0, 8, 4});
        const int child2 = store.addEmptyBrick(nested, {0, 10, 8, 4});
        CHECK(parent > 0 && child1 > 0 && child2 > 0);
        CHECK(store.addEmptyBrick(nested, {30, 0, 8, 4}) == -1); // пересечение
        CHECK(store.addEmptyBrick(nested, {0, 0, 7, 4}) == -1);  // меньше минимума
        CHECK(store.moveBrick(child1, parent, {1, 1, 8, 4}));
        CHECK(store.moveBrick(child2, parent, {1, 5, 8, 4}));
        std::vector<Brick> forest = store.getBrickTree(nested);
        const Brick* parent_brick = findRoot(forest, parent);
        CHECK(parent_brick != nullptr && parent_brick->children.size() == 2);
        CHECK(parent_brick != nullptr && parent_brick->children.size() == 2 &&
              parent_brick->children[0].id == child1 && parent_brick->children[1].id == child2);

        CHECK(!store.moveBrick(parent, child1, {1, 1, 8, 4})); // цикл
        CHECK(!store.moveBrick(child1, parent, {11, 1, 8, 4})); // вне родителя
        CHECK(!store.moveBrick(child1, parent, {1, 5, 8, 4}));  // занято соседом
        const int third = store.addEmptyBrick(nested, {0, 20, 8, 4});
        CHECK(third > 0);
        CHECK(!store.moveBrick(third, parent, {1, 1, 8, 4})); // пересечение с child1
        CHECK(store.moveBrick(third, 0, {0, 20, 8, 4}));
        CHECK(!store.setBrickGeometry(parent, {30, 0, 10, 7})); // дети не помещаются
        CHECK(store.setBrickGeometry(parent, {30, 4, 12, 12}));
        CHECK(store.setBrickGeometry(parent, {30, 0, 20, 12}));

        // --- Порядок соседей --------------------------------------------------
        CHECK(!store.reorderBricks(nested, parent, {child1}));
        CHECK(!store.reorderBricks(nested, parent, {child1, child1}));
        CHECK(store.reorderBricks(nested, parent, {child2, child1}));
        forest = store.getBrickTree(nested);
        parent_brick = findRoot(forest, parent);
        CHECK(parent_brick != nullptr && parent_brick->children.size() == 2 &&
              parent_brick->children[0].id == child2 && parent_brick->children[1].id == child1);
        CHECK(!store.reorderBookmark(nested, {}));
        CHECK(store.setBrickGeometryBatch({{child2, {2, 5, 8, 4}}, {child1, {2, 1, 8, 4}}}));
        forest = store.getBrickTree(nested);
        const Brick* moved_parent = findRoot(forest, parent);
        CHECK(moved_parent != nullptr && moved_parent->children.size() == 2 &&
              moved_parent->children[0].geometry.y == 5 && moved_parent->children[1].geometry.y == 1);
        CHECK(!store.setBrickGeometryBatch({{child1, {0, 0, 1, 1}}}));
        CHECK(store.growBrickToFitChildren(parent)); // размер уже достаточен
        CHECK(!store.growBrickToFitChildren(999999));
        CHECK(!store.growBrickForChild(999999, {0, 0, 8, 4}));
        CHECK(store.growBrickForChild(parent, {0, 0, 20, 10}));
        forest = store.getBrickTree(nested);
        moved_parent = findRoot(forest, parent);
        CHECK(moved_parent != nullptr && moved_parent->geometry.width == 22 &&
              moved_parent->geometry.height == 12);
        // План роста применяется по порядку и откатывается целиком, если
        // расширенный родитель всё равно не вмещает дочерний кирпич.
        CHECK(!store.applyBrickGeometryPlan({{parent, {30, 0, 30, 12}},
                                             {child1, {21, 1, 8, 4}}}));
        forest = store.getBrickTree(nested);
        moved_parent = findRoot(forest, parent);
        CHECK(moved_parent != nullptr && moved_parent->geometry.width == 22 &&
              moved_parent->geometry.height == 12);
        CHECK(store.applyBrickGeometryPlan({{parent, {30, 0, 26, 14}}}));
        forest = store.getBrickTree(nested);
        moved_parent = findRoot(forest, parent);
        CHECK(moved_parent != nullptr && moved_parent->geometry.width == 26 &&
              moved_parent->geometry.height == 14);

        // --- Корзина книги и восстановление ----------------------------------
        CHECK(store.trashBrick(parent));
        forest = store.getBrickTree(nested);
        CHECK(forest.size() == 1 && forest[0].id == third); // потомки скрыты вместе с родителем
        trash = store.getTrashBricks();
        const Brick* trash_parent = findRoot(trash, parent);
        CHECK(trash_parent != nullptr && trash_parent->children.size() == 2);
        CHECK(store.restoreBrick(child1) == false); // родитель ещё в корзине
        CHECK(store.restoreBrick(parent));
        forest = store.getBrickTree(nested);
        parent_brick = findRoot(forest, parent);
        CHECK(parent_brick != nullptr && parent_brick->children.size() == 2);

        // Удаление закладки не разрушает дерево; её можно вернуть до очистки.
        const int temp = store.addBookmark("Временная");
        CHECK(temp > 0 && store.add("Temp", "echo temp", {}, temp) > 0);
        CHECK(store.addEmptyBrick(temp, {0, 10, 8, 4}) > 0);
        CHECK(store.removeBookmark(temp));
        int temp_brick_id = 0;
        for (const Brick& root : store.getTrashBricks()) {
            if (root.bookmark_id == temp && root.snippet.has_value() &&
                root.snippet->title == "Temp") {
                temp_brick_id = root.id;
            }
        }
        CHECK(temp_brick_id > 0);
        CHECK(store.restoreFromTrash(temp_brick_id));
        std::vector<Bookmark> restored = store.getBookmarks();
        CHECK(std::any_of(restored.begin(), restored.end(),
                          [&](const Bookmark& b) { return b.id == temp && b.deleted_at == 0; }));
        CHECK(store.removeBookmark(temp));
        const int new_temp = store.addBookmark("Временная"); // имя свободно у активной
        CHECK(new_temp > 0);
        CHECK(store.add("Temp new", "echo temp new", {}, new_temp) > 0);
        CHECK(!store.restoreBookmark(temp));        // имя уже занято
        std::vector<Bookmark> active = store.getBookmarks();
        CHECK(active.size() == 3);
        CHECK(!store.getTrashBricks().empty());

        // Очистка удаляет и кирпичи, и связанные сниппеты, но не активные данные.
        CHECK(store.purgeTrash());
        CHECK(store.getTrashBricks().empty());
        CHECK(store.getAll().size() == 2); // s1 + Temp из новой одноимённой закладки
        CHECK(store.search("temp").size() == 1);
        CHECK(!store.restoreBookmark(temp));

        // --- Настройки --------------------------------------------------------
        CHECK(store.setSetting("view_mode", "free"));
        CHECK(store.getSetting("view_mode", "vertical") == "free");
    }

    // Повторное открытие сохраняет кирпичи и свойства закладок.
    {
        SnippetStore store;
        CHECK(store.init(db_path.u8string()));
        std::vector<Bookmark> bookmarks = store.getBookmarks();
        CHECK(bookmarks.size() == 3 && bookmarks[0].name == "Главная");
        CHECK(bookmarks.size() == 3 && bookmarks[0].color == 0xAABBCCu);
        const std::vector<Brick> tree = store.getBrickTree(bookmarks.empty() ? 0 : bookmarks[0].id);
        CHECK(tree.size() == 1);
        if (!tree.empty()) {
            CHECK(tree[0].style.color == 0x112233u);
            CHECK(tree[0].style.comment == "Описание группы");
            CHECK(tree[0].command_separator == "&&");
        }
        CHECK(store.getSetting("view_mode", "vertical") == "free");
    }
    removeDbFiles(db_path);

    // --- Экспорт/импорт дерева кирпичей --------------------------------------
    {
        const fs::path source_db = fs::temp_directory_path() / "snip_transfer_source_test.db";
        const fs::path target_db = fs::temp_directory_path() / "snip_transfer_target_test.db";
        const fs::path json_path = fs::temp_directory_path() / "snip_transfer_test.json";
        removeDbFiles(source_db);
        removeDbFiles(target_db);
        fs::remove(json_path);
        {
            SnippetStore source;
            CHECK(source.init(source_db.u8string()));
            const int blocks = source.addBookmark("Блоки");
            CHECK(blocks > 0 && source.setBookmarkColor(blocks, 0x123456u));
            BrickDraft root;
            root.bookmark_id = blocks;
            root.geometry = {2, 3, 16, 12};
            root.style = {0x112233u, 14, "Корневая группа"};
            root.command_separator = "&&";
            root.title = "Root";
            root.body = "echo root";
            root.tags = {"tree"};
            root.use_count = 2;
            root.created_at = 111;
            root.last_used = 222;
            const int root_id = source.addBrick(root);
            CHECK(root_id > 0);
            BrickDraft child = root;
            child.parent_id = root_id;
            child.geometry = {1, 1, 8, 4};
            child.style = {0x445566u, 6, "Дочерний"};
            child.command_separator = "|";
            child.title = "Child";
            child.body = "echo child";
            child.tags.clear();
            const int child_id = source.addBrick(child);
            CHECK(child_id > 0);
            CHECK(source.addEmptyBrick(blocks, {25, 3, 8, 4}, {0, 4, "Пустой"}) > 0);

            const transfer::ExportResult exported =
                transfer::exportJson(source, json_path.u8string());
            CHECK(exported.ok && exported.count == 2);
            {
                std::ifstream file(json_path, std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(file)),
                                       std::istreambuf_iterator<char>());
                json::Json document;
                std::string parse_error;
                CHECK(json::parse(text, document, parse_error));
                CHECK(document.value("version", 0) == 2);
                const json::Json* archive = nullptr;
                for (const auto& item : document["bookmarks"]) {
                    if (item.value("name", std::string()) == "Блоки") {
                        archive = &item;
                        break;
                    }
                }
                CHECK(archive != nullptr);
                if (archive != nullptr) {
                    const auto& bricks = (*archive)["bricks"];
                    CHECK(bricks[0]["children"].is_array());
                    CHECK(!bricks[0]["children"].empty());
                    CHECK(bricks[0]["command_separator"] == "&&");
                    CHECK(bricks[0]["children"][0]["command_separator"] == "|");
                }
                CHECK(text.find("Корневая группа") != std::string::npos);
            }

            SnippetStore target;
            CHECK(target.init(target_db.u8string()));
            const transfer::ImportResult imported =
                transfer::importJson(target, json_path.u8string());
            CHECK(imported.ok && imported.added == 2 && imported.skipped == 0);
            CHECK(imported.bookmarks_created == 1);
            const std::vector<Bookmark> bookmarks = target.getBookmarks();
            const auto found = std::find_if(bookmarks.begin(), bookmarks.end(),
                                             [](const Bookmark& b) { return b.name == "Блоки"; });
            CHECK(found != bookmarks.end() && found->color == 0x123456u);
            if (found != bookmarks.end()) {
                const std::vector<Brick> tree = target.getBrickTree(found->id);
                CHECK(tree.size() == 2);
                const Brick* root_brick = findRoot(tree, tree.empty() ? 0 : tree[0].id);
                if (!tree.empty() && tree[0].snippet.has_value() && tree[0].snippet->title == "Root") {
                    CHECK(tree[0].geometry.x == 2 && tree[0].geometry.width == 16);
                    CHECK(tree[0].style.color == 0x112233u);
                    CHECK(tree[0].style.corner_radius == 14);
                    CHECK(tree[0].style.comment == "Корневая группа");
                    CHECK(tree[0].command_separator == "&&");
                    CHECK(tree[0].children.size() == 1);
                    if (tree[0].children.size() == 1) {
                        const Brick& nested = tree[0].children[0];
                        CHECK(nested.snippet.has_value() && nested.snippet->body == "echo child");
                        CHECK(nested.parent_id == tree[0].id);
                        CHECK(nested.geometry.x == 1 && nested.geometry.y == 1);
                        CHECK(nested.style.comment == "Дочерний");
                        CHECK(nested.command_separator == "|");
                    }
                    CHECK(root_brick != nullptr);
                }
                CHECK(tree.size() == 2 && tree[1].snippet_id == 0 &&
                      tree[1].style.comment == "Пустой" && tree[1].command_separator == " ");
            }
            const int snippet_count_before = static_cast<int>(target.getAll().size());
            const transfer::ImportResult duplicate =
                transfer::importJson(target, json_path.u8string());
            CHECK(duplicate.ok && duplicate.added == 0 && duplicate.skipped == 2);
            CHECK(static_cast<int>(target.getAll().size()) == snippet_count_before);
            if (found != bookmarks.end()) {
                CHECK(target.getBrickTree(found->id).size() == 2); // пустой не задублирован
            }

            // Дубликат родителя не должен скрывать новых потомков.
            BrickDraft extra;
            extra.bookmark_id = blocks;
            extra.parent_id = root_id;
            extra.geometry = {1, 5, 8, 4};
            extra.title = "Extra";
            extra.body = "echo extra";
            CHECK(source.addBrick(extra) > 0);
            CHECK(transfer::exportJson(source, json_path.u8string()).ok);
            const transfer::ImportResult merged =
                transfer::importJson(target, json_path.u8string());
            CHECK(merged.ok && merged.added == 1 && merged.skipped == 2);
            if (found != bookmarks.end()) {
                const std::vector<Brick> merged_tree = target.getBrickTree(found->id);
                const Brick* merged_root = nullptr;
                for (const Brick& root : merged_tree) {
                    if (root.snippet.has_value() && root.snippet->title == "Root") {
                        merged_root = &root;
                    }
                }
                CHECK(merged_root != nullptr && merged_root->children.size() == 2);
                if (merged_root != nullptr) {
                    CHECK(std::any_of(merged_root->children.begin(), merged_root->children.end(),
                                      [](const Brick& child) {
                                          return child.snippet.has_value() &&
                                                 child.snippet->body == "echo extra";
                                      }));
                }
            }

            const fs::path broken_version = fs::temp_directory_path() / "snip_bad_version_test.json";
            std::ofstream(broken_version, std::ios::binary | std::ios::trunc)
                << R"({"format":"snip-snippets","version":1,"bookmarks":[]})";
            CHECK(!transfer::importJson(target, broken_version.u8string()).ok);
            fs::remove(broken_version);

            const fs::path atomic_json = fs::temp_directory_path() / "snip_atomic_import_test.json";
            std::ofstream(atomic_json, std::ios::binary | std::ios::trunc)
                << R"({"format":"snip-snippets","version":2,"bookmarks":[{"name":"Atomic","color":0,"bricks":[{"x":0,"y":0,"width":8,"height":4,"color":0,"corner_radius":8,"comment":"","snippet":{"title":"Valid","body":"echo valid"},"children":[{"x":0,"y":0,"width":1,"height":1,"color":0,"corner_radius":8,"comment":""}]}]}]})";
            const std::size_t before = target.getAll().size();
            const transfer::ImportResult failed =
                transfer::importJson(target, atomic_json.u8string());
            CHECK(!failed.ok && !failed.error.empty());
            CHECK(target.getAll().size() == before);
            const std::vector<Bookmark> after_failed = target.getBookmarks();
            CHECK(std::none_of(after_failed.begin(), after_failed.end(),
                               [](const Bookmark& b) { return b.name == "Atomic"; }));
            fs::remove(atomic_json);
            fs::remove(json_path);
        }
        removeDbFiles(source_db);
        removeDbFiles(target_db);
    }

    // База без command_separator обновляется без потери кирпичей.
    {
        const fs::path old_bricks = fs::temp_directory_path() / "snip_separator_migration_test.db";
        removeDbFiles(old_bricks);
        CHECK(execSql(old_bricks,
                      "CREATE TABLE bookmarks (id INTEGER PRIMARY KEY AUTOINCREMENT, "
                      "name TEXT NOT NULL, position INTEGER NOT NULL DEFAULT 0, "
                      "color INTEGER NOT NULL DEFAULT 0, deleted_at INTEGER NOT NULL DEFAULT 0);"
                      "CREATE TABLE bricks (id INTEGER PRIMARY KEY AUTOINCREMENT, "
                      "bookmark_id INTEGER NOT NULL, snippet_id INTEGER UNIQUE, parent_id INTEGER, "
                      "position INTEGER NOT NULL DEFAULT 0, x INTEGER NOT NULL DEFAULT 0, "
                      "y INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 8, "
                      "height INTEGER NOT NULL DEFAULT 4, color INTEGER NOT NULL DEFAULT 0, "
                      "corner_radius INTEGER NOT NULL DEFAULT 8, comment TEXT NOT NULL DEFAULT '', "
                      "deleted_at INTEGER NOT NULL DEFAULT 0);"
                      "INSERT INTO bookmarks(id, name, position) VALUES(1, 'Old', 0);"
                      "INSERT INTO bricks(bookmark_id, position, x, y, width, height) "
                      "VALUES(1, 0, 0, 3, 20, 12);"));
        SnippetStore store;
        CHECK(store.init(old_bricks.u8string()));
        std::vector<Brick> migrated = store.getBrickTree(1);
        CHECK(migrated.size() == 1 && migrated[0].command_separator == " ");
        if (!migrated.empty()) {
            CHECK(store.setBrickProperties(migrated[0].id, migrated[0].style, "||"));
        }
        store.close();
        CHECK(store.init(old_bricks.u8string())); // повторный init не ломает миграцию
        migrated = store.getBrickTree(1);
        CHECK(migrated.size() == 1 && migrated[0].command_separator == "||");
        removeDbFiles(old_bricks);
    }

    // Старая many-to-many схема не мигрируется.
    {
        const fs::path legacy = fs::temp_directory_path() / "snip_legacy_rejected_test.db";
        removeDbFiles(legacy);
        CHECK(execSql(legacy, "CREATE TABLE bookmark_snippets(bookmark_id INTEGER, snippet_id INTEGER);"));
        SnippetStore store;
        CHECK(!store.init(legacy.u8string()));
        CHECK(!store.isOpen());
        CHECK(store.lastError().find("старой версией") != std::string::npos);
        removeDbFiles(legacy);
    }

    // --- Регрессии: авторазмещение, batch-валидация и корзина -----------------
    {
        const fs::path db = fs::temp_directory_path() / "snip_autoplace_regression_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const std::vector<Bookmark> bookmarks = store.getBookmarks();
        const int bookmark = bookmarks.empty() ? 0 : bookmarks[0].id;
        const int first = store.add("First", "echo first", {}, bookmark);
        std::vector<Brick> tree = store.getBrickTree(bookmark);
        const int first_brick = tree.empty() ? 0 : tree[0].id;
        CHECK(first > 0 && first_brick > 0);
        CHECK(store.setBrickGeometry(first_brick, {0, 5, 8, 4}));
        const int second = store.add("Second", "echo second", {}, bookmark);
        CHECK(second > 0);
        tree = store.getBrickTree(bookmark);
        const Brick* second_brick = nullptr;
        for (const Brick& root : tree) {
            if (root.snippet_id == second) {
                second_brick = &root;
            }
        }
        CHECK(second_brick != nullptr);
        if (second_brick != nullptr) {
            CHECK(second_brick->geometry.y == 10);
            CHECK(second_brick->geometry.y >= 5 + 4 + kBrickPadding);
        }
        removeDbFiles(db);
    }
    {
        const fs::path db = fs::temp_directory_path() / "snip_batch_validation_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const int bookmark = store.addBookmark("Batch");
        const int first = store.addEmptyBrick(bookmark, {0, 0, 8, 4});
        const int second = store.addEmptyBrick(bookmark, {10, 0, 8, 4});
        CHECK(first > 0 && second > 0);
        CHECK(!store.setBrickGeometryBatch(
            {{first, {0, 0, 8, 4}}, {second, {0, 0, 8, 4}}}));
        std::vector<Brick> tree = store.getBrickTree(bookmark);
        const Brick* second_brick = findRoot(tree, second);
        CHECK(second_brick != nullptr && second_brick->geometry.x == 10);

        const int parent = store.addEmptyBrick(bookmark, {20, 0, 12, 12});
        const int child = store.addEmptyBrick(bookmark, {40, 0, 8, 4});
        CHECK(parent > 0 && child > 0);
        CHECK(store.moveBrick(child, parent, {1, 1, 8, 4}));
        CHECK(!store.setBrickGeometryBatch({{child, {5, 5, 8, 4}}}));
        tree = store.getBrickTree(bookmark);
        const Brick* parent_brick = findRoot(tree, parent);
        CHECK(parent_brick != nullptr && parent_brick->children.size() == 1);
        if (parent_brick != nullptr && !parent_brick->children.empty()) {
            CHECK(parent_brick->children[0].geometry.x == 1);
            CHECK(parent_brick->children[0].geometry.y == 1);
        }
        removeDbFiles(db);
    }
    {
        const fs::path db = fs::temp_directory_path() / "snip_last_bookmark_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const std::vector<Bookmark> bookmarks = store.getBookmarks();
        CHECK(bookmarks.size() == 1);
        if (!bookmarks.empty()) {
            CHECK(store.removeBookmark(bookmarks[0].id));
        }
        CHECK(store.getBookmarks().empty());
        CHECK(store.addBookmark("Fresh") > 0);
        CHECK(store.getBookmarks().size() == 1);
        removeDbFiles(db);
    }
    {
        const fs::path db = fs::temp_directory_path() / "snip_restore_rollback_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const int bookmark = store.addBookmark("Rollback");
        const int first = store.add("One", "echo one", {}, bookmark);
        std::vector<Brick> tree = store.getBrickTree(bookmark);
        const int first_brick = tree.empty() ? 0 : tree[0].id;
        CHECK(first > 0 && first_brick > 0);
        CHECK(store.trashBrick(first_brick));
        const int second = store.add("Two", "echo two", {}, bookmark);
        CHECK(second > 0);
        tree = store.getBrickTree(bookmark);
        const Brick* second_brick = nullptr;
        for (const Brick& root : tree) {
            if (root.snippet_id == second) {
                second_brick = &root;
            }
        }
        CHECK(second_brick != nullptr && second_brick->geometry.x == 0 &&
              second_brick->geometry.y == 0);
        CHECK(store.removeBookmark(bookmark));
        CHECK(!store.restoreFromTrash(first_brick));
        const std::vector<Bookmark> active = store.getBookmarks();
        CHECK(std::none_of(active.begin(), active.end(),
                           [&](const Bookmark& item) { return item.id == bookmark; }));
        const std::vector<Brick> trash = store.getTrashBricks();
        CHECK(std::any_of(trash.begin(), trash.end(),
                          [&](const Brick& item) { return item.id == first_brick; }));
        removeDbFiles(db);
    }
    {
        const fs::path source_db = fs::temp_directory_path() / "snip_import_geometry_source_test.db";
        const fs::path target_db = fs::temp_directory_path() / "snip_import_geometry_target_test.db";
        const fs::path json = fs::temp_directory_path() / "snip_import_geometry_test.json";
        removeDbFiles(source_db);
        removeDbFiles(target_db);
        std::error_code ec;
        fs::remove(json, ec);
        {
            SnippetStore source;
            CHECK(source.init(source_db.u8string()));
            const int bookmark = source.addBookmark("B");
            BrickDraft root;
            root.bookmark_id = bookmark;
            root.geometry = {0, 0, 16, 12};
            root.title = "Root";
            root.body = "echo root";
            const int root_id = source.addBrick(root);
            BrickDraft child;
            child.bookmark_id = bookmark;
            child.parent_id = root_id;
            child.geometry = {1, 1, 8, 4};
            child.title = "Child";
            child.body = "echo child";
            CHECK(root_id > 0 && source.addBrick(child) > 0);
            CHECK(transfer::exportJson(source, json.u8string()).ok);
        }
        {
            SnippetStore target;
            CHECK(target.init(target_db.u8string()));
            const int bookmark = target.addBookmark("B");
            CHECK(target.add("Root", "echo root", {}, bookmark) > 0);
            const transfer::ImportResult imported =
                transfer::importJson(target, json.u8string());
            CHECK(imported.ok && imported.added == 1 && imported.skipped == 1);
            const std::vector<Brick> tree = target.getBrickTree(bookmark);
            const Brick* root = nullptr;
            for (const Brick& item : tree) {
                if (item.snippet.has_value() && item.snippet->title == "Root") {
                    root = &item;
                }
            }
            CHECK(root != nullptr && root->children.size() == 1);
            if (root != nullptr && !root->children.empty()) {
                CHECK(root->children[0].snippet.has_value());
                CHECK(root->children[0].snippet->body == "echo child");
            }
        }
        removeDbFiles(source_db);
        removeDbFiles(target_db);
        fs::remove(json, ec);
    }

    // --- Регрессии: инвариант родителя, корзина поддерева, linkBookmark --------
    {
        const fs::path db = fs::temp_directory_path() / "snip_tree_invariants_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const int bookmark = store.addBookmark("Tree");
        BrickDraft root;
        root.bookmark_id = bookmark;
        root.geometry = {0, 0, 20, 12};
        root.title = "Root";
        root.body = "echo root";
        const int root_id = store.addBrick(root);
        BrickDraft child = root;
        child.parent_id = root_id;
        child.geometry = {10, 5, 8, 4};
        child.title = "Child";
        child.body = "echo child";
        const int child_id = store.addBrick(child);
        CHECK(root_id > 0 && child_id > 0);

        // Уменьшение родителя не должно оставлять ребёнка за его границей.
        CHECK(!store.moveBrick(root_id, 0, {0, 0, 8, 4}));
        std::vector<Brick> tree = store.getBrickTree(bookmark);
        const Brick* stored_root = findRoot(tree, root_id);
        CHECK(stored_root != nullptr && stored_root->geometry.width == 20 &&
              stored_root->geometry.height == 12);
        CHECK(stored_root != nullptr && stored_root->children.size() == 1);
        CHECK(store.moveBrick(root_id, 0, {0, 0, 20, 12}));

        // Потомки trashed-родителя скрыты из всех active-запросов, но видны
        // в поиске по корзине и возвращаются после восстановления родителя.
        CHECK(store.trashBrick(root_id));
        CHECK(store.getAll().empty());
        CHECK(store.search("child").empty());
        CHECK(store.getBookmarkSnippets(bookmark).empty());
        const std::vector<Snippet> trash_found = store.searchTrash("child");
        CHECK(trash_found.size() == 1 && trash_found[0].title == "Child");
        const std::vector<Brick> trash_tree = store.getTrashBricks();
        const Brick* trash_root = findRoot(trash_tree, root_id);
        CHECK(trash_root != nullptr && trash_root->children.size() == 1);
        CHECK(execSql(db, ("UPDATE bricks SET width = 8, height = 4 WHERE id = " +
                           std::to_string(root_id) + ";").c_str()));
        CHECK(!store.restoreBrick(root_id));
        CHECK(execSql(db, ("UPDATE bricks SET width = 20, height = 12 WHERE id = " +
                           std::to_string(root_id) + ";").c_str()));
        CHECK(store.restoreBrick(root_id));
        CHECK(store.getAll().size() == 2);
        CHECK(store.search("child").size() == 1);

        // linkBookmark не должен пытаться вставить второй brick с тем же
        // snippet_id, если первый находится в корзине.
        const int linked = store.add("Linked", "echo linked", {}, bookmark);
        tree = store.getBrickTree(bookmark);
        int linked_brick = 0;
        for (const Brick& item : tree) {
            if (item.snippet_id == linked) {
                linked_brick = item.id;
            }
        }
        CHECK(linked > 0 && linked_brick > 0);
        CHECK(store.trashBrick(linked_brick));
        CHECK(!store.linkBookmark(bookmark, linked));
        CHECK(store.lastError().find("корзине") != std::string::npos);
        CHECK(store.restoreBrick(linked_brick));
        CHECK(store.linkBookmark(bookmark, linked));
        const int other = store.addBookmark("Other");
        CHECK(!store.linkBookmark(other, linked));
        CHECK(store.lastError().find("другой") != std::string::npos);
        removeDbFiles(db);
    }

    // --- Лимиты длины и откат вложенных транзакций --------------------------
    {
        const fs::path db = fs::temp_directory_path() / "snip_text_limits_test.db";
        removeDbFiles(db);
        SnippetStore store;
        CHECK(store.init(db.u8string()));
        const int bookmark = store.addBookmark("Limits");
        const std::string title(strutil::kMaxSnippetTitleLength, 't');
        const std::string body(strutil::kMaxSnippetBodyLength, 'b');
        const int valid = store.add(title, body, {}, bookmark);
        CHECK(valid > 0);
        CHECK(store.add(std::string(strutil::kMaxSnippetTitleLength + 1, 't'),
                        "body", {}, bookmark) == -1);
        CHECK(store.add("title", std::string(strutil::kMaxSnippetBodyLength + 1, 'b'),
                        {}, bookmark) == -1);
        CHECK(!store.update(valid, std::string(strutil::kMaxSnippetTitleLength + 1, 'x'),
                            "body", {}));
        const std::vector<Snippet> all = store.getAll();
        CHECK(all.size() == 1 && all[0].title == title && all[0].body == body);

        BrickDraft empty;
        empty.bookmark_id = bookmark;
        empty.geometry = {0, 20, 8, 4};
        empty.style.comment = std::string(strutil::kMaxBrickCommentLength + 1, 'c');
        CHECK(store.addBrick(empty) == -1);
        empty.style.comment = std::string(strutil::kMaxBrickCommentLength, 'c');
        CHECK(store.addBrick(empty) > 0);

        CHECK(strutil::utf8Prefix("abcdef", 3) == "abc");
        CHECK(strutil::format("%s #%d", "Brick", 7) == "Brick #7");
        CHECK(strutil::format("%d + %d = %d", 2, 3, 5) == "2 + 3 = 5");
        const std::string utf8 = "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
        CHECK(strutil::utf8Length(utf8) == 6);
        CHECK(strutil::utf8Prefix(utf8, 2) == "\xD0\xBF\xD1\x80");

        const int tx = store.addBookmark("Tx");
        const bool committed = store.runInTransaction([&]() -> bool {
            return store.renameBookmark(tx, "Tx2") &&
                   store.setBookmarkColor(tx, 0x123456u) && false;
        });
        CHECK(!committed);
        const std::vector<Bookmark> bookmarks = store.getBookmarks();
        const auto found = std::find_if(bookmarks.begin(), bookmarks.end(),
                                        [&](const Bookmark& item) { return item.id == tx; });
        CHECK(found != bookmarks.end() && found->name == "Tx" && found->color == 0);
        removeDbFiles(db);
    }

    // --- Импорт: индекс вместо перечитывания дерева, отрицательные координаты
    {
        const fs::path db = fs::temp_directory_path() / "snip_import_index_test.db";
        const fs::path json = fs::temp_directory_path() / "snip_import_index_test.json";
        removeDbFiles(db);
        std::error_code ec;
        fs::remove(json, ec);
        {
            std::ofstream out(json, std::ios::binary | std::ios::trunc);
            out << "{\"format\":\"snip-snippets\",\"version\":2,\"bookmarks\":"
                   "[{\"name\":\"Many\",\"color\":0,\"bricks\":[";
            constexpr int kCount = 1000;
            for (int i = 0; i < kCount; ++i) {
                if (i > 0) {
                    out << ',';
                }
                const int x = (i % 100) * 8;
                const int y = (i / 100) * 4;
                out << "{\"x\":" << x << ",\"y\":" << y
                    << ",\"width\":8,\"height\":4,\"color\":0,\"corner_radius\":8,"
                       "\"comment\":\"\",\"command_separator\":\" \","
                       "\"snippet\":{\"title\":\"T" << i << "\",\"body\":\"echo " << i
                    << "\"},\"children\":[]}";
            }
            out << "]}]}";
        }
        {
            SnippetStore store;
            CHECK(store.init(db.u8string()));
            const transfer::ImportResult imported =
                transfer::importJson(store, json.u8string());
            CHECK(imported.ok);
            CHECK(imported.added == 1000);
            CHECK(imported.skipped == 0);
            CHECK(imported.bookmarks_created == 1);
            CHECK(store.getAll().size() == 1000);
            const std::vector<Bookmark> bookmarks = store.getBookmarks();
            const auto found = std::find_if(
                bookmarks.begin(), bookmarks.end(),
                [](const Bookmark& item) { return item.name == "Many"; });
            CHECK(found != bookmarks.end());
            if (found != bookmarks.end()) {
                CHECK(store.getBrickTree(found->id).size() == 1000);
            }
        }
        fs::remove(json, ec);
        removeDbFiles(db);
    }
    {
        const fs::path db = fs::temp_directory_path() / "snip_import_negative_test.db";
        const fs::path json = fs::temp_directory_path() / "snip_import_negative_test.json";
        removeDbFiles(db);
        std::error_code ec;
        fs::remove(json, ec);
        std::ofstream(json, std::ios::binary | std::ios::trunc)
            << R"({"format":"snip-snippets","version":2,"bookmarks":[{"name":"Neg","color":0,"bricks":[{"x":-1000000,"y":-1000000,"width":8,"height":4,"color":0,"corner_radius":8,"comment":"","snippet":{"title":"Neg","body":"echo neg"},"children":[]}]}]})"
            << "\n";
        {
            SnippetStore store;
            CHECK(store.init(db.u8string()));
            const transfer::ImportResult imported =
                transfer::importJson(store, json.u8string());
            CHECK(imported.ok && imported.added == 1);
            const std::vector<Bookmark> bookmarks = store.getBookmarks();
            const auto found = std::find_if(
                bookmarks.begin(), bookmarks.end(),
                [](const Bookmark& item) { return item.name == "Neg"; });
            CHECK(found != bookmarks.end());
            if (found != bookmarks.end()) {
                const std::vector<Brick> tree = store.getBrickTree(found->id);
                CHECK(tree.size() == 1 && tree[0].geometry.x == 0 && tree[0].geometry.y == 0);
            }
        }
        fs::remove(json, ec);
        removeDbFiles(db);
    }

    // --- Импорт: плотные коллизии не должны давать пересечений ------------------
    {
        const fs::path db = fs::temp_directory_path() / "snip_import_crowd_test.db";
        const fs::path json = fs::temp_directory_path() / "snip_import_crowd_test.json";
        removeDbFiles(db);
        std::error_code ec;
        fs::remove(json, ec);
        {
            std::ofstream out(json, std::ios::binary | std::ios::trunc);
            out << "{\"format\":\"snip-snippets\",\"version\":2,\"bookmarks\":"
                   "[{\"name\":\"Crowd\",\"color\":0,\"bricks\":[";
            for (int i = 0; i < 50; ++i) {
                if (i > 0) {
                    out << ',';
                }
                out << "{\"x\":0,\"y\":0,\"width\":8,\"height\":4,\"color\":0,"
                       "\"corner_radius\":8,\"comment\":\"\","
                       "\"snippet\":{\"title\":\"Crowd " << i
                    << "\",\"body\":\"echo " << i << "\"},\"children\":[]}";
            }
            out << "]}]}";
        }
        {
            SnippetStore store;
            CHECK(store.init(db.u8string()));
            const transfer::ImportResult imported =
                transfer::importJson(store, json.u8string());
            CHECK(imported.ok && imported.added == 50);
            const std::vector<Bookmark> bookmarks = store.getBookmarks();
            const auto found = std::find_if(
                bookmarks.begin(), bookmarks.end(),
                [](const Bookmark& item) { return item.name == "Crowd"; });
            CHECK(found != bookmarks.end());
            if (found != bookmarks.end()) {
                const std::vector<Brick> tree = store.getBrickTree(found->id);
                CHECK(tree.size() == 50);
                auto overlaps = [](const BrickGeometry& a, const BrickGeometry& b) {
                    return a.x < b.x + b.width && b.x < a.x + a.width &&
                           a.y < b.y + b.height && b.y < a.y + a.height;
                };
                bool clean = true;
                for (std::size_t i = 0; i < tree.size(); ++i) {
                    for (std::size_t j = i + 1; j < tree.size(); ++j) {
                        if (overlaps(tree[i].geometry, tree[j].geometry)) {
                            clean = false;
                        }
                    }
                }
                CHECK(clean);
            }
        }
        fs::remove(json, ec);
        removeDbFiles(db);
    }

    #ifndef _WIN32
    // --- Права на файл БД: только владелец ----------------------------------
    {
        const fs::path db = fs::temp_directory_path() / "snip_permissions_test.db";
        removeDbFiles(db);
        {
            SnippetStore store;
            CHECK(store.init(db.u8string()));
        }
        struct stat info {};
        CHECK(stat(db.c_str(), &info) == 0);
        CHECK((info.st_mode & 0777) == 0600);
        removeDbFiles(db);
    }
#endif

    if (g_failures == 0) {
        std::printf("SnippetStore: OK (%d проверок)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "SnippetStore: FAILED (%d из %d проверок)\n", g_failures, g_checks);
    return 1;
}
