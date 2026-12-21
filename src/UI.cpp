// snip — главный UI: меню, вкладки-закладки, поиск, блоки сниппетов (drag-and-drop),
// inline-добавление, окна редактирования/удаления/закладок/настроек.
// Окна — обычные перемещаемые окна ImGui (с multi-viewport их можно выносить
// за пределы главного окна); закрываются крестиком, кнопкой или Esc.

#include "UI.h"

#include "Appearance.h"
#include "BrickCommand.h"
#include "Gesture.h"
#include "Localization.h"
#include "LogsWindow.h"
#include "Text.h"
#include "Transfer.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ui_detail {
struct BrickRow {
    const Brick* brick = nullptr;
    const Brick* root = nullptr;
    int depth = 0;
};

struct State {
    std::string search;
    bool search_open = false;
    bool focus_search = false;
    bool dirty = true;                 // нужно перечитать список сниппетов
    std::vector<Brick> tree;           // владелец узлов, на которые ссылается list
    std::vector<BrickRow> list;
    std::unordered_set<int> visible_ids; // при активном поиске: совпадения и их предки

    std::vector<Bookmark> bookmarks;
    bool bookmarks_dirty = true;
    int active_bookmark = 0;
    bool trash_selected = false;
    int trash_count = 0;
    bool purge_confirm_open = false;
    std::string general_error;
    std::string status_error;
    PressGesture press;
    DragGesture select_drag;
    int drag_brick_id = 0;
    ImVec2 drag_offset{};
    BrickDropPlan drag_plan;
    bool free_brick_hovered = false;
    int canvas_menu_cell_x = 0;
    int canvas_menu_cell_y = 0;
    bool resizing_brick = false;
    int resize_brick_id = 0;
    BrickGeometry resize_start;
    ImVec2 resize_start_mouse{};
    std::unordered_set<int> selected_bricks;

    std::string new_text;              // inline-строка нового сниппета
    bool focus_new = false;
    std::string add_error;

    bool edit_open = false;            // окно редактирования сниппета
    int edit_id = 0;
    std::string title;
    std::string body;
    std::string tags;
    std::string form_error;

    bool delete_open = false;          // подтверждение удаления сниппета
    int delete_id = 0;
    std::string delete_title;
    std::string delete_error;

    bool bookmark_form_open = false;   // добавление/переименование закладки
    int bookmark_mode = 1;             // 1 — добавить, 2 — переименовать
    int bookmark_edit_id = 0;
    std::string bookmark_name;
    std::array<float, 3> bookmark_color{};
    std::string bookmark_error;

    bool delete_bookmark_open = false;
    int delete_bookmark_id = 0;
    std::string delete_bookmark_name;
    std::string delete_bookmark_error;

    bool brick_props_open = false;
    int brick_props_id = 0;
    std::array<float, 3> brick_color{};
    int brick_radius = 8;
    std::string brick_comment;
    std::string brick_command_separator = " ";
    std::string brick_error;
    int hovered_brick_id = 0;
    float hover_started = 0.0f;

    bool appearance_loaded = false;
    bool appearance_dirty = false;
    bool settings_open = false;
    bool view_loaded = false;
    std::string view_mode = "vertical";
    bool interaction_loaded = false;
    std::string interaction_mode = "copy_on_click";
    bool move_delay_loaded = false;
    int move_delay_ms = 250;
    localization::Catalog language;
    bool language_loaded = false;
    std::string language_error;
    appearance::Settings look;

    bool logs_open = false;
    LogsWindow logs;

    // Окно экспорта/импорта JSON.
    bool transfer_open = false;
    int transfer_mode = 1;           // 1 — экспорт, 2 — импорт
    std::string transfer_path;
    std::string transfer_result;
    bool transfer_error = false;
};
} // namespace ui_detail

namespace {

using ui_detail::State;

// Закрытие окна по Esc: срабатывает только для окна, находящегося в фокусе.
bool escapePressed() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           ImGui::IsKeyPressed(ImGuiKey_Escape);
}

void openEditForm(State& s, const Snippet& snippet) {
    s.edit_id = snippet.id;
    s.form_error.clear();
    s.title = snippet.title;
    s.body = snippet.body;

    std::string joined;
    for (std::size_t i = 0; i < snippet.tags.size(); ++i) {
        if (i > 0) {
            joined += ", ";
        }
        joined += snippet.tags[i];
    }
    s.tags = std::move(joined);
    s.edit_open = true;
}

std::array<float, 3> colorToRgb(std::uint32_t color) {
    return {static_cast<float>((color >> 16) & 0xFFu) / 255.0f,
            static_cast<float>((color >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(color & 0xFFu) / 255.0f};
}

std::uint32_t rgbToColor(const std::array<float, 3>& rgb) {
    const auto byte = [](float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return (byte(rgb[0]) << 16) | (byte(rgb[1]) << 8) | byte(rgb[2]);
}

ImVec4 contrastText(std::uint32_t color) {
    const std::array<float, 3> rgb = colorToRgb(color);
    const float luminance = rgb[0] * 0.299f + rgb[1] * 0.587f + rgb[2] * 0.114f;
    return luminance > 0.58f ? ImVec4(0.08f, 0.08f, 0.10f, 1.0f)
                             : ImVec4(0.95f, 0.95f, 0.95f, 1.0f);
}

void openBookmarkForm(State& s, int mode, int id, const std::string& name, std::uint32_t color = 0) {
    s.bookmark_mode = mode;
    s.bookmark_edit_id = id;
    s.bookmark_name = name;
    s.bookmark_color = colorToRgb(color);
    s.bookmark_error.clear();
    s.bookmark_form_open = true;
}

void openBrickProps(State& s, const Brick& brick) {
    s.brick_props_id = brick.id;
    s.brick_color = colorToRgb(brick.style.color);
    s.brick_radius = brick.style.corner_radius;
    s.brick_comment = brick.style.comment;
    s.brick_command_separator = brick.command_separator;
    s.brick_error.clear();
    s.brick_props_open = true;
}

// Открывает окно экспорта (mode=1) или импорта (mode=2) JSON. По умолчанию путь —
// snip-snippets.json в текущем каталоге (его можно изменить в поле).
void openTransferForm(State& s, int mode) {
    s.transfer_mode = mode;
    s.transfer_result.clear();
    s.transfer_error = false;
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    const std::filesystem::path file("snip-snippets.json");
    s.transfer_path = ec ? file.u8string() : (cwd / file).u8string();
    s.transfer_open = true;
}

// Разбор строки тегов через запятую; trim и дедупликацию делает SnippetStore.
std::vector<std::string> parseTags(const char* text) {
    std::vector<std::string> tags;
    std::string current;
    for (const char* p = text;; ++p) {
        if (*p == ',' || *p == '\0') {
            if (!current.empty()) {
                tags.push_back(current);
            }
            current.clear();
            if (*p == '\0') {
                break;
            }
        } else {
            current.push_back(*p);
        }
    }
    return tags;
}

const char* activeBookmarkName(const State& s) {
    for (const Bookmark& b : s.bookmarks) {
        if (b.id == s.active_bookmark) {
            return b.name.c_str();
        }
    }
    return "";
}

bool saveSetting(State& s, SnippetStore& store, const std::string& key,
                 const std::string& value, const std::string& success_log) {
    if (store.setSetting(key, value)) {
        if (!success_log.empty()) {
            store.addLog("settings", success_log);
        }
        return true;
    }
    s.status_error = store.lastError();
    store.addLog("settings", "Не удалось сохранить настройку " + key + ": " +
                                 s.status_error, true);
    return false;
}

bool saveAppearance(State& s, SnippetStore& store) {
    if (appearance::save(store, s.look)) {
        s.appearance_dirty = false;
        return true;
    }
    s.status_error = store.lastError();
    store.addLog("settings", "Не удалось сохранить внешний вид: " + s.status_error, true);
    s.appearance_dirty = false; // не повторяем запись каждый кадр при постоянной ошибке
    return false;
}

// Правая мета-строка блока: [теги] и счётчик использований.
std::string snippetMeta(const Snippet& sn) {
    std::string meta;
    if (!sn.tags.empty()) {
        meta += "[";
        for (std::size_t i = 0; i < sn.tags.size(); ++i) {
            if (i > 0) {
                meta += ", ";
            }
            meta += sn.tags[i];
        }
        meta += "]";
    }
    if (sn.use_count > 0) {
        if (!meta.empty()) {
            meta += "  ";
        }
        meta += "×" + std::to_string(sn.use_count);
    }
    return meta;
}

struct VerticalRowSlot {
    int brick_id = 0;
    float top = 0.0f;
    float bottom = 0.0f;
    float left = 0.0f;
    float right = 0.0f;
};

int verticalSourceIndex(const std::vector<VerticalRowSlot>& slots, int brick_id) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].brick_id == brick_id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int verticalInsertionBefore(const std::vector<VerticalRowSlot>& slots, float mouse_y) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (mouse_y < (slots[i].top + slots[i].bottom) * 0.5f) {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(slots.size());
}

int dropCell(float screen_x, float canvas_origin, float grab_offset, float cell) {
    return static_cast<int>(std::floor((screen_x - grab_offset - canvas_origin) / cell));
}

// Выращивает родителя и его предков под новые дочерние геометрии. После
// успешного изменения roots перечитываются из хранилища.
bool growParentForIncoming(State& s, SnippetStore& store, std::vector<Brick>& roots,
                           int parent_id, const std::vector<int>& replaced,
                           const std::vector<BrickGeometry>& incoming) {
    const auto updates = planParentGrowth(roots, parent_id, replaced, incoming);
    if (!updates.has_value()) {
        s.status_error = "Не удалось вырастить родителя: кирпич не найден";
        store.addLog("reorder", s.status_error, true);
        return false;
    }
    if (updates->empty()) {
        return true;
    }
    if (!store.applyBrickGeometryPlan(*updates)) {
        s.status_error = store.lastError();
        store.addLog("reorder", "Не удалось вырастить родителя: " + s.status_error, true);
        return false;
    }
    roots = store.getBrickTree(s.active_bookmark);
    if (roots.empty() && !store.lastError().empty()) {
        s.status_error = store.lastError();
        store.addLog("reorder", "Не удалось перечитать дерево: " + s.status_error, true);
        return false;
    }
    return true;
}

bool commitSingleDrop(State& s, SnippetStore& store, std::vector<Brick> roots, int brick_id,
                      int cell_x, int cell_y) {
    std::string failure;
    const bool moved = store.runInTransaction([&]() -> bool {
        BrickDropPlan plan = planBrickDrop(roots, brick_id, cell_x, cell_y);
        if (!plan.valid) {
            if (plan.parent_id <= 0) {
                failure = "Не удалось определить место для кирпича";
                return false;
            }
            if (!growParentForIncoming(s, store, roots, plan.parent_id, {}, {plan.geometry})) {
                failure = s.status_error;
                return false;
            }
            plan = planBrickDrop(roots, brick_id, cell_x, cell_y);
        }
        if (!plan.valid) {
            failure = "Не удалось определить место для кирпича";
            return false;
        }
        if (const auto layout = planDropWithPush(roots, brick_id, plan); layout.has_value()) {
            if (!layout->sibling_updates.empty() &&
                !store.setBrickGeometryBatch(layout->sibling_updates, {brick_id})) {
                failure = store.lastError();
                return false;
            }
            if (!store.moveBrick(brick_id, layout->parent_id, layout->moving)) {
                failure = store.lastError();
                return false;
            }
            return true;
        }
        const auto fitted = fitDropGeometry(roots, brick_id, plan);
        if (!fitted.has_value()) {
            failure = "Не удалось переместить кирпич: нет свободного места";
            return false;
        }
        if (!store.moveBrick(brick_id, plan.parent_id, *fitted)) {
            failure = store.lastError();
            return false;
        }
        return true;
    });
    if (moved) {
        s.status_error.clear();
        store.addLog("reorder", "Кирпич #" + std::to_string(brick_id) + " перемещён");
    } else {
        const std::string error = !failure.empty() ? failure : store.lastError();
        s.status_error = error.empty() ? "Не удалось переместить кирпич: нет свободного места"
                                       : error;
        store.addLog("reorder", "Не удалось переместить кирпич: " +
                                    (error.empty() ? "нет свободного места" : error), true);
    }
    s.dirty = true;
    return moved;
}

std::vector<int> selectedBrickIds(const State& s) {
    std::vector<int> ids;
    ids.reserve(s.selected_bricks.size());
    for (const ui_detail::BrickRow& row : s.list) {
        if (row.brick != nullptr && s.selected_bricks.count(row.brick->id) != 0) {
            ids.push_back(row.brick->id);
        }
    }
    return ids;
}

bool groupDragActive(const State& s) {
    return s.drag_brick_id > 0 && s.selected_bricks.size() >= 2 &&
           s.selected_bricks.count(s.drag_brick_id) != 0;
}

bool commitGroupDrop(State& s, SnippetStore& store, std::vector<Brick> roots,
                     const std::vector<int>& selected, int lead_id,
                     int cell_x, int cell_y) {
    BrickGroupDropPlan plan = planBrickGroupDrop(roots, selected, lead_id, cell_x, cell_y);
    if (!plan.valid) {
        s.status_error =
            "Группу можно перемещать только внутри общего родителя соседних кирпичей";
        store.addLog("reorder", s.status_error, true);
        return false;
    }
    std::string failure;
    std::size_t moved_count = 0;
    const bool moved = store.runInTransaction([&]() -> bool {
        if (plan.parent_id > 0) {
            std::vector<BrickGeometry> incoming;
            incoming.reserve(plan.moving.size());
            for (const BrickGeometryUpdate& update : plan.moving) {
                incoming.push_back(update.geometry);
            }
            if (!growParentForIncoming(s, store, roots, plan.parent_id, selected, incoming)) {
                failure = s.status_error;
                return false;
            }
            plan = planBrickGroupDrop(roots, selected, lead_id, cell_x, cell_y);
            if (!plan.valid) {
                failure = "Не удалось определить место для группы кирпичей";
                return false;
            }
        }
        const auto layout = planGroupDropWithPush(roots, plan);
        if (!layout.has_value()) {
            failure = "Не удалось переместить группу: нет свободного места";
            return false;
        }
        std::vector<BrickGeometryUpdate> updates = layout->sibling_updates;
        updates.insert(updates.end(), layout->moving.begin(), layout->moving.end());
        if (!store.setBrickGeometryBatch(updates)) {
            failure = store.lastError();
            return false;
        }
        moved_count = layout->moving.size();
        return true;
    });
    if (!moved) {
        s.status_error = !failure.empty() ? failure : store.lastError();
        if (s.status_error.empty()) {
            s.status_error = "Не удалось переместить группу: нет свободного места";
        }
        store.addLog("reorder", "Не удалось переместить группу: " + s.status_error, true);
        s.dirty = true;
        return false;
    }
    s.status_error.clear();
    store.addLog("reorder", "Перемещена группа из " +
                                std::to_string(moved_count) + " кирпичей");
    s.dirty = true;
    return true;
}

void commitDropForLead(State& s, SnippetStore& store, std::vector<Brick> roots, int lead_id,
                       int cell_x, int cell_y) {
    if (groupDragActive(s)) {
        commitGroupDrop(s, store, std::move(roots), selectedBrickIds(s), lead_id, cell_x, cell_y);
    } else {
        commitSingleDrop(s, store, std::move(roots), lead_id, cell_x, cell_y);
    }
}

void updateDropPreview(State& s, const std::vector<Brick>& roots, const ImVec2& mouse,
                       const ImVec2& origin, float cell) {
    const int cell_x = dropCell(mouse.x, origin.x, s.drag_offset.x, cell);
    const int cell_y = dropCell(mouse.y, origin.y, s.drag_offset.y, cell);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (groupDragActive(s)) {
        s.drag_plan = {};
        const BrickGroupDropPlan plan =
            planBrickGroupDrop(roots, selectedBrickIds(s), s.drag_brick_id, cell_x, cell_y);
        if (!plan.valid) {
            return;
        }
        int inner_x = 0;
        int inner_y = 0;
        if (plan.parent_id > 0 &&
            !brickInnerOrigin(roots, plan.parent_id, inner_x, inner_y)) {
            return;
        }
        for (const BrickGeometryUpdate& update : plan.moving) {
            const ImVec2 at(origin.x + (inner_x + update.geometry.x) * cell,
                            origin.y + (inner_y + update.geometry.y) * cell);
            const ImVec2 end(at.x + update.geometry.width * cell,
                             at.y + update.geometry.height * cell);
            draw->AddRectFilled(at, end, IM_COL32(90, 170, 255, 70), 8.0f);
            draw->AddRect(at, end, IM_COL32(180, 220, 255, 220), 8.0f);
        }
        return;
    }
    s.drag_plan = planBrickDrop(roots, s.drag_brick_id, cell_x, cell_y);
    for (const ui_detail::BrickRow& row : s.list) {
        if (row.brick == nullptr || row.brick->id != s.drag_brick_id) {
            continue;
        }
        const ImVec2 ghost(mouse.x - s.drag_offset.x, mouse.y - s.drag_offset.y);
        const ImVec2 ghost_end(ghost.x + row.brick->geometry.width * cell,
                               ghost.y + row.brick->geometry.height * cell);
        draw->AddRectFilled(ghost, ghost_end,
                            s.drag_plan.valid ? IM_COL32(90, 170, 255, 90)
                                              : IM_COL32(255, 80, 80, 90),
                            8.0f);
        draw->AddRect(ghost, ghost_end, IM_COL32(180, 220, 255, 220), 8.0f);
        break;
    }
}

// Короткий клик всегда копирует корневой кирпич и всё его поддерево.
void copyBrickToClipboard(SnippetStore& store, const Brick& root) {
    std::vector<int> ids;
    const std::string command = composeBrickCommand(root, ids);
    if (command.empty() || ids.empty()) {
        return;
    }
    ImGui::SetClipboardText(command.c_str());
    if (store.incrementUse(ids)) {
        store.addLog("copy", "Скопировано кирпичей/сниппетов: " + std::to_string(ids.size()));
    } else {
        const std::string error = store.lastError();
        store.addLog("copy", "Команда скопирована, но не удалось обновить статистику: " + error, true);
    }
}

void drawBrickContextMenu(SnippetStore& store, State& s, const Brick& brick, const Snippet* snippet,
                          bool item_hovered, bool trashed = false) {
    // InvisibleButton в текущем ImGui реагирует только на ЛКМ, поэтому
    // контекстное меню открываем сами по отпусканию ПКМ над этим элементом.
    if (item_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        ImGui::OpenPopup("##context");
    }
    if (!ImGui::BeginPopup("##context")) {
        return;
    }
    if (trashed) {
        if (ImGui::MenuItem(s.language.text("Restore"))) {
            if (store.restoreFromTrash(brick.id)) {
                s.status_error.clear();
                store.addLog("trash", "Восстановлен кирпич #" + std::to_string(brick.id));
            } else {
                s.status_error = store.lastError();
                store.addLog("trash", "Не удалось восстановить кирпич: " + s.status_error, true);
            }
            s.bookmarks_dirty = true;
            s.dirty = true;
        }
        ImGui::EndPopup();
        return;
    }
    if (ImGui::MenuItem(s.language.text("Properties…"))) {
        openBrickProps(s, brick);
    }
    if (snippet != nullptr) {
        if (ImGui::MenuItem(s.language.text("Edit"))) {
            openEditForm(s, *snippet);
        }
        if (ImGui::MenuItem(s.language.text("Delete"))) {
            s.delete_id = snippet->id;
            s.delete_title = snippet->title;
            s.delete_error.clear();
            s.delete_open = true;
        }
    } else if (ImGui::MenuItem(s.language.text("Delete brick"))) {
        if (store.trashBrick(brick.id)) {
            s.status_error.clear();
            store.addLog("delete", "Кирпич #" + std::to_string(brick.id) + " перемещён в корзину");
        } else {
            s.status_error = store.lastError();
            store.addLog("delete", "Не удалось удалить кирпич: " + s.status_error, true);
        }
        s.dirty = true;
        s.bookmarks_dirty = true;
    }
    ImGui::EndPopup();
}

void drawCanvasContextMenu(SnippetStore& store, State& s) {
    if (!ImGui::BeginPopup("##canvas_context")) {
        return;
    }
    if (s.active_bookmark <= 0) {
        ImGui::TextDisabled("%s", s.language.text("New bookmark"));
        ImGui::EndPopup();
        return;
    }
    if (ImGui::MenuItem(s.language.text("Create empty brick"))) {
        const int created = store.addEmptyBrick(
            s.active_bookmark,
            {s.canvas_menu_cell_x, s.canvas_menu_cell_y, kBrickMinWidth, kBrickMinHeight});
        if (created > 0) {
            s.status_error.clear();
            store.addLog("add", "Создан пустой кирпич #" + std::to_string(created));
            s.selected_bricks.clear();
            s.selected_bricks.insert(created);
            s.dirty = true;
        } else {
            s.status_error = store.lastError();
            store.addLog("add", "Не удалось создать пустой кирпич: " + s.status_error, true);
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(s.language.text("Properties…"))) {
        for (const Bookmark& bookmark : s.bookmarks) {
            if (bookmark.id == s.active_bookmark) {
                openBookmarkForm(s, 2, bookmark.id, bookmark.name, bookmark.color);
                break;
            }
        }
    }
    ImGui::EndPopup();
}

bool showBrickTooltip(State& s, const Brick& brick, const Snippet* snippet) {
    if (brick.style.comment.empty()) {
        s.hovered_brick_id = 0;
        if (snippet != nullptr) {
            ImGui::SetTooltip("%s", snippet->body.c_str());
        }
        return false;
    }
    if (s.hovered_brick_id != brick.id) {
        s.hovered_brick_id = brick.id;
        s.hover_started = static_cast<float>(ImGui::GetTime());
    } else if (static_cast<float>(ImGui::GetTime()) - s.hover_started >= 0.5f) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextUnformatted(brick.style.comment.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    return true;
}

bool pointerOverChildBrick(const State& s, const Brick& brick, const ImVec2& pos, float cell) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    for (const Brick& child : brick.children) {
        if (!s.search.empty() && s.visible_ids.count(child.id) == 0) {
            continue; // скрытый поиском ребёнок не должен перехватывать мышь
        }
        const ImVec2 child_pos(pos.x + (kBrickPadding + child.geometry.x) * cell,
                               pos.y + (kBrickPadding + child.geometry.y) * cell);
        const ImVec2 child_size(child.geometry.width * cell, child.geometry.height * cell);
        if (mouse.x >= child_pos.x && mouse.x < child_pos.x + child_size.x &&
            mouse.y >= child_pos.y && mouse.y < child_pos.y + child_size.y) {
            return true;
        }
    }
    return false;
}

void drawFreeBrick(State& s, SnippetStore& store, const Brick& brick, const Brick& root,
                   ImVec2 origin, float cell, int bounds_width, int bounds_height) {
    const Snippet* snippet = brick.snippet.has_value() ? &*brick.snippet : nullptr;
    const ImVec2 pos(origin.x + brick.geometry.x * cell, origin.y + brick.geometry.y * cell);
    const ImVec2 size(brick.geometry.width * cell, brick.geometry.height * cell);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::PushID(brick.id);
    // Родитель не должен перехватывать мышь над дочерним кирпичом: иначе его
    // невидимая кнопка становится HoveredId раньше вложенных элементов.
    const bool over_child = pointerOverChildBrick(s, brick, pos, cell);
    bool hovered = false;
    if (!over_child) {
        ImGui::SetCursorScreenPos(pos);
        ImGui::InvisibleButton("##brick", size);
        hovered = ImGui::IsItemHovered();
    }
    if (hovered) {
        s.free_brick_hovered = true;
    }
    const float handle = std::max(12.0f, cell);
    const ImVec2 handle_min(pos.x + size.x - handle, pos.y + size.y - handle);
    const bool resize_hovered =
        s.search.empty() && hovered &&
        ImGui::IsMouseHoveringRect(handle_min, ImVec2(pos.x + size.x, pos.y + size.y));
    if (hovered && s.search.empty() && !s.resizing_brick && ImGui::IsMouseClicked(0)) {
        if (resize_hovered) {
            s.press.cancel();
            s.select_drag.cancel();
            s.drag_brick_id = 0;
            s.drag_plan = {};
            s.resizing_brick = true;
            s.resize_brick_id = brick.id;
            s.resize_start = brick.geometry;
            s.resize_start_mouse = ImGui::GetIO().MousePos;
        } else if (ImGui::GetIO().KeyCtrl) {
            if (s.selected_bricks.count(brick.id) != 0) {
                s.selected_bricks.erase(brick.id);
            } else {
                s.selected_bricks.insert(brick.id);
            }
        } else if (s.interaction_mode == "select_first") {
            if (ImGui::IsMouseDoubleClicked(0)) {
                s.select_drag.cancel();
                s.press.cancel();
                copyBrickToClipboard(store, root);
                s.dirty = true;
            } else {
                if (s.selected_bricks.count(brick.id) == 0) {
                    s.selected_bricks.clear();
                }
                s.resizing_brick = false;
                s.resize_brick_id = 0;
                s.selected_bricks.insert(brick.id);
                s.select_drag.press(brick.id, ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
                s.press.cancel();
                s.drag_brick_id = 0;
                s.drag_offset = ImVec2(ImGui::GetIO().MousePos.x - pos.x,
                                       ImGui::GetIO().MousePos.y - pos.y);
                s.drag_plan = {};
            }
        } else {
            if (s.selected_bricks.count(brick.id) == 0) {
                s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
            }
            s.press.press(brick.id, ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y,
                          ImGui::GetTime());
            s.drag_brick_id = 0;
            s.drag_offset = ImVec2(ImGui::GetIO().MousePos.x - pos.x,
                                   ImGui::GetIO().MousePos.y - pos.y);
            s.drag_plan = {};
        }
    }
    drawBrickContextMenu(store, s, brick, snippet, hovered);

    const bool colored = brick.style.color != 0;
    const std::array<float, 3> rgb = colorToRgb(brick.style.color);
    const ImVec4 custom_bg(rgb[0], rgb[1], rgb[2], 1.0f);
    const ImVec4 text_color = colored ? contrastText(brick.style.color)
                                      : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const float rounding = static_cast<float>(brick.style.corner_radius);
    const ImU32 fill = colored
                           ? ImGui::GetColorU32(appearance::mix(custom_bg, text_color, hovered ? 0.08f : 0.0f))
                           : ImGui::GetColorU32(appearance::mix(
                                 ImGui::GetStyleColorVec4(ImGuiCol_WindowBg), text_color, hovered ? 0.16f : 0.07f));
    const bool selected = s.selected_bricks.count(brick.id) != 0;
    const ImU32 border = selected ? IM_COL32(90, 190, 255, 255)
                                  : ImGui::GetColorU32(appearance::mix(custom_bg, text_color,
                                                                       hovered ? 0.55f : 0.30f));
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), fill, rounding);
    draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), border, rounding);
    if (s.search.empty()) {
        draw->AddTriangleFilled(
            handle_min, ImVec2(pos.x + size.x, pos.y + size.y),
            ImVec2(handle_min.x, pos.y + size.y),
            resize_hovered ? IM_COL32(240, 248, 255, 255) : IM_COL32(210, 220, 240, 170));
    }

    const float pad = 6.0f * cell / kBrickCell;
    draw->PushClipRect(ImVec2(pos.x + pad, pos.y + pad),
                       ImVec2(pos.x + size.x - pad, pos.y + size.y - pad), true);
    if (snippet != nullptr) {
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                      ImVec2(pos.x + pad, pos.y + pad), ImGui::GetColorU32(text_color),
                      snippet->title.c_str(), nullptr, std::max(1.0f, size.x - 2 * pad));
        if (snippet->title != snippet->body) {
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                          ImVec2(pos.x + pad, pos.y + pad + ImGui::GetTextLineHeight()),
                          ImGui::GetColorU32(appearance::mix(text_color, custom_bg, 0.25f)),
                          snippet->body.c_str(), nullptr, std::max(1.0f, size.x - 2 * pad));
        }
    }
    draw->PopClipRect();
    const bool resizing_this = s.resizing_brick && s.resize_brick_id == brick.id;
    if (resize_hovered || resizing_this) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
    } else if (hovered && !s.resizing_brick) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        showBrickTooltip(s, brick, snippet);
    }
    if (resizing_this) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const BrickGeometry target = resizeBottomRight(
            s.resize_start, mouse.x - s.resize_start_mouse.x, mouse.y - s.resize_start_mouse.y,
            cell, bounds_width, bounds_height);
        if (!ImGui::GetIO().MouseDown[0]) {
            s.resizing_brick = false;
            s.resize_brick_id = 0;
            if (store.setBrickGeometry(brick.id, target)) {
                store.addLog("update", "Изменён размер кирпича #" + std::to_string(brick.id));
            } else {
                store.addLog("update", "Не удалось изменить размер кирпича: " + store.lastError(), true);
            }
            s.dirty = true;
        } else {
            const ImVec2 preview_end(pos.x + target.width * cell, pos.y + target.height * cell);
            draw->AddRectFilled(pos, preview_end, IM_COL32(90, 170, 255, 60), rounding);
            draw->AddRect(pos, preview_end, IM_COL32(180, 220, 255, 220), rounding);
        }
    }

    if (!brick.children.empty()) {
        const ImVec2 inner(pos.x + kBrickPadding * cell, pos.y + kBrickPadding * cell);
        const ImVec2 inner_end(pos.x + (brick.geometry.width - kBrickPadding) * cell,
                               pos.y + (brick.geometry.height - kBrickPadding) * cell);
        draw->PushClipRect(inner, inner_end, true);
        for (const Brick& child : brick.children) {
            if (!s.search.empty() && s.visible_ids.count(child.id) == 0) {
                continue;
            }
            drawFreeBrick(s, store, child, root, inner, cell,
                          std::max(kBrickMinWidth, brick.geometry.width - 2 * kBrickPadding),
                          std::max(kBrickMinHeight, brick.geometry.height - 2 * kBrickPadding));
        }
        draw->PopClipRect();
    }
    ImGui::PopID();
}

} // namespace

Ui::Ui() : state_(std::make_unique<ui_detail::State>()) {}

Ui::~Ui() = default;

void Ui::draw(SnippetStore& store, bool& quit) {
    State& s = *state_;
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::Begin("snip", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar);

    if (!store.isOpen()) {
        ImGui::TextColored(red, s.language.text("Failed to open the database: %s"),
                           store.lastError().c_str());
        ImGui::End();
        return;
    }

    if (!s.appearance_loaded) {
        s.look = appearance::load(store);
        appearance::apply(s.look);
        s.appearance_loaded = true;
    }
    if (!s.view_loaded) {
        s.view_mode = store.getSetting("view_mode", "vertical");
        if (s.view_mode != "vertical" && s.view_mode != "free") {
            s.view_mode = "vertical";
        }
        s.view_loaded = true;
    }
    if (!s.interaction_loaded) {
        s.interaction_mode = store.getSetting("interaction_mode", "copy_on_click");
        if (s.interaction_mode != "copy_on_click" && s.interaction_mode != "select_first") {
            s.interaction_mode = "copy_on_click";
        }
        s.interaction_loaded = true;
    }
    if (!s.move_delay_loaded) {
        int delay_ms = s.move_delay_ms;
        if (strutil::parseInt(store.getSetting("move_delay_ms", "250"), delay_ms)) {
            s.move_delay_ms = std::clamp(delay_ms, 100, 1000);
        }
        s.press.setLongPressSeconds(static_cast<float>(s.move_delay_ms) / 1000.0f);
        s.move_delay_loaded = true;
    }
    if (!s.language_loaded) {
        s.language.discover(localization::defaultDirectory());
        const std::string saved_language = store.getSetting("ui_language", "en");
        std::string language_error;
        if (!s.language.select(saved_language, language_error)) {
            store.addLog("settings", "Не удалось загрузить язык интерфейса «" + saved_language +
                                         "»: " + language_error, true);
            s.language.select("en", language_error);
        }
        s.language_loaded = true;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 bg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 fg = style.Colors[ImGuiCol_Text];

    // --- Меню приложения; «О программе» всегда последним пунктом бара ---
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu(s.language.text("File"))) {
            if (ImGui::MenuItem(s.language.text("New snippet"))) {
                s.focus_new = true; // фокус на inline-строку добавления
            }
            if (ImGui::MenuItem(s.language.text("New bookmark..."))) {
                openBookmarkForm(s, 1, 0, "");
            }
            ImGui::Separator();
            if (ImGui::MenuItem(s.language.text("Export to JSON..."))) {
                openTransferForm(s, 1);
            }
            if (ImGui::MenuItem(s.language.text("Import from JSON..."))) {
                openTransferForm(s, 2);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(s.language.text("Exit"))) {
                if (!s.appearance_dirty || saveAppearance(s, store)) {
                    quit = true;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(s.language.text("Settings"))) {
            if (ImGui::MenuItem(s.language.text("Appearance..."))) {
                s.settings_open = true;
            }
            ImGui::EndMenu();
        }
        ImGui::SameLine();
        if (s.search_open) {
            ImGui::PushStyleColor(ImGuiCol_Button, appearance::mix(bg, fg, 0.32f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, appearance::mix(bg, fg, 0.38f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, appearance::mix(bg, fg, 0.42f));
        }
        if (ImGui::Button(s.language.text("Search"))) {
            s.search_open = !s.search_open;
            if (s.search_open) {
                s.focus_search = true;
            } else {
                s.search.clear();
                s.dirty = true;
                s.focus_search = false;
            }
        }
        if (s.search_open) {
            ImGui::PopStyleColor(3);
        }
        ImGui::SameLine();
        if (ImGui::BeginMenu(s.language.text("About"))) {
            ImGui::TextDisabled("snip 0.1.0");
            ImGui::Separator();
            if (ImGui::MenuItem(s.language.text("Logs..."))) {
                s.logs_open = true;
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    // --- Закладки: загрузка и выбор активной ---
    if (s.bookmarks_dirty) {
        std::vector<Bookmark> loaded_bookmarks = store.getBookmarks();
        if (!store.lastError().empty()) {
            s.status_error = store.lastError();
            store.addLog("list", "Ошибка чтения закладок: " + s.status_error, true);
        } else {
            s.bookmarks = std::move(loaded_bookmarks);
        }
        auto count_bricks = [](auto&& self, const std::vector<Brick>& bricks) -> int {
            int count = 0;
            for (const Brick& brick : bricks) {
                count += 1 + self(self, brick.children);
            }
            return count;
        };
        const std::vector<Brick> trash = store.getTrashBricks();
        if (!store.lastError().empty()) {
            s.status_error = store.lastError();
            store.addLog("list", "Ошибка чтения корзины: " + s.status_error, true);
        } else {
            s.trash_count = count_bricks(count_bricks, trash);
            if (s.trash_count == 0) {
                s.trash_selected = false;
            }
        }
        s.bookmarks_dirty = false;
        const bool found = std::any_of(s.bookmarks.begin(), s.bookmarks.end(),
                                       [&](const Bookmark& b) { return b.id == s.active_bookmark; });
        if (!found && !s.trash_selected) {
            s.active_bookmark = s.bookmarks.empty() ? 0 : s.bookmarks.front().id;
        }
        s.dirty = true;
    }

    // Вкладки-закладки: как открытые файлы в VS Code, сверху.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##tabs", ImVec2(0.0f, ImGui::GetFrameHeight() + style.ScrollbarSize),
                      false, ImGuiWindowFlags_HorizontalScrollbar);
    for (const Bookmark& b : s.bookmarks) {
        ImGui::PushID(b.id);
        const bool active = b.id == s.active_bookmark;
        ImGui::PushStyleColor(ImGuiCol_Button, appearance::mix(bg, fg, active ? 0.32f : 0.10f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, appearance::mix(bg, fg, active ? 0.38f : 0.20f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, appearance::mix(bg, fg, active ? 0.42f : 0.26f));
        if (ImGui::Button(b.name.c_str()) && !active) {
            s.active_bookmark = b.id;
            s.trash_selected = false;
            s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
            s.dirty = true;
        }
        ImGui::PopStyleColor(3);
        if (ImGui::BeginPopupContextItem("##tabctx")) {
            if (ImGui::MenuItem(s.language.text("Properties…"))) {
                openBookmarkForm(s, 2, b.id, b.name, b.color);
            }
            if (ImGui::MenuItem(s.language.text("Delete"))) {
                s.delete_bookmark_id = b.id;
                s.delete_bookmark_name = b.name;
                s.delete_bookmark_error.clear();
                s.delete_bookmark_open = true;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::PopID();
    }
    if (s.trash_count > 0) {
        const std::string label =
            std::string(s.language.text("Trash")) + " (" + std::to_string(s.trash_count) + ")";
        ImGui::PushStyleColor(ImGuiCol_Button, s.trash_selected ? ImVec4(0.55f, 0.20f, 0.20f, 1.0f)
                                                                : ImVec4(0.28f, 0.14f, 0.14f, 1.0f));
        if (ImGui::Button(label.c_str()) && !s.trash_selected) {
            s.trash_selected = true;
            s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
            s.dirty = true;
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (ImGui::Button("+")) {
        openBookmarkForm(s, 1, 0, "");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", s.language.text("New bookmark"));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    // --- Строка поиска: открывается кнопкой «Поиск» в баре ---
    if (s.search_open) {
        if (s.focus_search) {
            ImGui::SetKeyboardFocusHere();
            s.focus_search = false;
        }
        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x -
                                                   ImGui::GetFrameHeight() - style.ItemSpacing.x));
        if (ImGui::InputTextWithHint("##search", s.language.text("Search by name and command..."),
                                     &s.search)) {
            s.dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("×", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
            s.search_open = false;
            s.search.clear();
            s.dirty = true;
        }
    }

    // Перечитываем список только когда он изменился (закладка, поиск, CRUD, копирование).
    if (s.dirty) {
        std::vector<Brick> loaded_tree = s.trash_selected
                                             ? store.getTrashBricks()
                                             : store.getBrickTree(s.active_bookmark);
        if (!store.lastError().empty()) {
            s.status_error = store.lastError();
            store.addLog("list", "Ошибка чтения списка кирпичей: " + s.status_error, true);
            s.dirty = false;
        } else {
            std::unordered_set<int> matches;
            bool search_ok = true;
            if (!s.search.empty()) {
                const std::vector<Snippet> found = s.trash_selected
                                                       ? store.searchTrash(s.search)
                                                       : store.search(s.search);
                if (!store.lastError().empty()) {
                    s.status_error = store.lastError();
                    store.addLog("list", "Ошибка поиска: " + s.status_error, true);
                    search_ok = false;
                } else {
                    for (const Snippet& snippet : found) {
                        matches.insert(snippet.id);
                    }
                }
            }
            if (search_ok) {
                s.tree = std::move(loaded_tree);
                if (s.search.empty()) {
                    s.visible_ids.clear();
                } else {
                    s.visible_ids = visibleBrickIds(s.tree, matches);
                }
                auto flatten = [&](auto&& self, const Brick& root,
                                   const Brick& brick, int depth) -> void {
                    if (!s.search.empty() && s.visible_ids.count(brick.id) == 0) {
                        return;
                    }
                    s.list.push_back({&brick, &root, depth});
                    for (const Brick& child : brick.children) {
                        self(self, root, child, depth + 1);
                    }
                };
                s.list.clear();
                for (const Brick& root : s.tree) {
                    flatten(flatten, root, root, 0);
                }
                s.hovered_brick_id = 0;
            }
            s.dirty = false;
        }
    }

    if (s.trash_selected) {
        ImGui::TextDisabled("%s",
                            s.language.text("Deleted bricks — right-click to restore"));
        ImGui::SameLine();
        if (ImGui::Button(s.language.text("Purge deleted…"))) {
            s.purge_confirm_open = true;
        }
    }

    // --- Список блоков активной закладки (снизу остаётся место под новую строку) ---
    const float reserve = ImGui::GetFrameHeight() + style.ItemSpacing.y;
    const auto active_it = std::find_if(s.bookmarks.begin(), s.bookmarks.end(),
                                        [&](const Bookmark& b) { return b.id == s.active_bookmark; });
    const bool bookmark_colored = active_it != s.bookmarks.end() && active_it->color != 0;
    if (bookmark_colored) {
        const std::array<float, 3> rgb = colorToRgb(active_it->color);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(rgb[0], rgb[1], rgb[2], 1.0f));
    }
    if (s.view_mode == "free" && !s.trash_selected && s.selected_bricks.size() >= 2) {
        static constexpr std::array<std::pair<const char*, BrickAlignment>, 6> kAlign{{
            {"Left", BrickAlignment::Left}, {"Center", BrickAlignment::HCenter},
            {"Right", BrickAlignment::Right}, {"Top", BrickAlignment::Top},
            {"Middle", BrickAlignment::VCenter}, {"Bottom", BrickAlignment::Bottom}}};
        ImGui::TextDisabled("%s", s.language.text("Align:"));
        for (const auto& [label, alignment] : kAlign) {
            ImGui::SameLine();
            if (!ImGui::Button(s.language.text(label))) {
                continue;
            }
            int parent_id = -1;
            bool same_parent = true;
            BrickGeometry container{0, 0, 0, 0};
            for (const ui_detail::BrickRow& row : s.list) {
                if (row.brick == nullptr || s.selected_bricks.count(row.brick->id) == 0) {
                    continue;
                }
                if (parent_id < 0) {
                    parent_id = row.brick->parent_id;
                } else if (parent_id != row.brick->parent_id) {
                    same_parent = false;
                }
            }
            if (!same_parent) {
                store.addLog("layout", "Выровнять можно только соседние кирпичи", true);
                continue;
            }
            if (parent_id == 0) {
                for (const ui_detail::BrickRow& row : s.list) {
                    if (row.depth == 0 && row.brick != nullptr) {
                        container.width = std::max(container.width,
                            row.brick->geometry.x + row.brick->geometry.width);
                        container.height = std::max(container.height,
                            row.brick->geometry.y + row.brick->geometry.height);
                    }
                }
            } else {
                for (const ui_detail::BrickRow& row : s.list) {
                    if (row.brick != nullptr && row.brick->id == parent_id) {
                        container.width = row.brick->geometry.width - 2 * kBrickPadding;
                        container.height = row.brick->geometry.height - 2 * kBrickPadding;
                        break;
                    }
                }
            }
            std::vector<BrickGeometryUpdate> updates;
            std::vector<BrickGeometry> proposed;
            for (const ui_detail::BrickRow& row : s.list) {
                if (row.brick == nullptr) {
                    continue;
                }
                if (row.brick->id != parent_id && row.brick->parent_id == parent_id &&
                    !s.selected_bricks.count(row.brick->id)) {
                    proposed.push_back(row.brick->geometry);
                }
                if (s.selected_bricks.count(row.brick->id) != 0) {
                    const BrickGeometry geometry =
                        alignBrickGeometry(row.brick->geometry, container, alignment);
                    proposed.push_back(geometry);
                    if (geometry.x != row.brick->geometry.x || geometry.y != row.brick->geometry.y) {
                        updates.push_back({row.brick->id, geometry});
                    }
                }
            }
            bool overlap = false;
            for (std::size_t a = 0; a < proposed.size(); ++a) {
                for (std::size_t b = a + 1; b < proposed.size(); ++b) {
                    if (proposed[a].x < proposed[b].x + proposed[b].width &&
                        proposed[b].x < proposed[a].x + proposed[a].width &&
                        proposed[a].y < proposed[b].y + proposed[b].height &&
                        proposed[b].y < proposed[a].y + proposed[a].height) {
                        overlap = true;
                    }
                }
            }
            if (overlap) {
                s.status_error = "Выравнивание отменено: кирпичи пересекутся";
                store.addLog("layout", s.status_error, true);
            } else if (updates.empty() || store.setBrickGeometryBatch(updates)) {
                s.status_error.clear();
                store.addLog("layout", "Кирпичи выровнены");
                s.dirty = true;
            } else {
                s.status_error = store.lastError();
                store.addLog("layout", "Не удалось выровнять кирпичи: " + s.status_error, true);
            }
        }
    }
    if (s.view_mode == "free" && !s.trash_selected) {
        ImGui::BeginChild("##free_canvas",
                          ImVec2(0.0f, std::max(1.0f, ImGui::GetContentRegionAvail().y - reserve)),
                          false, ImGuiWindowFlags_HorizontalScrollbar);
        s.free_brick_hovered = false;
        const float cell = kBrickCell * std::max(1.0f, style.FontScaleDpi);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        if (s.list.empty()) {
            ImGui::TextDisabled(
                "%s", s.language.text(!s.search.empty()
                                          ? "Nothing found."
                                          : "This bookmark has no bricks yet."));
        } else {
            ImVec2 max_extent(0.0f, 0.0f);
            for (const ui_detail::BrickRow& row : s.list) {
                if (row.depth == 0 && row.brick != nullptr) {
                    max_extent.x = std::max(max_extent.x,
                        (row.brick->geometry.x + row.brick->geometry.width) * cell);
                    max_extent.y = std::max(max_extent.y,
                        (row.brick->geometry.y + row.brick->geometry.height) * cell);
                }
            }
            const ImVec2 view = ImGui::GetContentRegionAvail();
            ImGui::Dummy(ImVec2(std::max(view.x, max_extent.x + cell),
                                std::max(view.y, max_extent.y + cell)));
            for (const ui_detail::BrickRow& row : s.list) {
                if (row.depth == 0 && row.brick != nullptr && row.root != nullptr) {
                    drawFreeBrick(s, store, *row.brick, *row.root, origin, cell,
                                  kBrickMaxCoordinate, kBrickMaxCoordinate);
                }
            }
            if (s.press.active()) {
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                if (!ImGui::GetIO().MouseDown[0]) {
                    const GestureEvent event = s.press.release(mouse.x, mouse.y, ImGui::GetTime());
                    if (event.action == GestureAction::Click) {
                        for (const ui_detail::BrickRow& row : s.list) {
                            if (row.brick != nullptr && row.root != nullptr &&
                                row.brick->id == event.source_id) {
                                copyBrickToClipboard(store, *row.root);
                                s.dirty = true;
                                break;
                            }
                        }
                    } else if (event.action == GestureAction::DragEnd && s.drag_brick_id > 0) {
                        const int cell_x =
                            dropCell(event.x, origin.x, s.drag_offset.x, cell);
                        const int cell_y =
                            dropCell(event.y, origin.y, s.drag_offset.y, cell);
                        commitDropForLead(s, store, s.tree, s.drag_brick_id,
                                          cell_x, cell_y);
                    }
                    s.drag_brick_id = 0;
                    s.drag_plan = {};
                } else {
                    const GestureEvent event = s.press.update(mouse.x, mouse.y, ImGui::GetTime());
                    if (event.action == GestureAction::DragStart) {
                        s.drag_brick_id = event.source_id;
                    }
                    if (s.press.dragging() && s.drag_brick_id > 0) {
                        updateDropPreview(s, s.tree, mouse, origin, cell);
                    }
                }
            }
            if (s.interaction_mode == "select_first" && s.select_drag.active()) {
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                if (!ImGui::GetIO().MouseDown[0]) {
                    const GestureEvent event = s.select_drag.release(mouse.x, mouse.y);
                    if (event.action == GestureAction::DragEnd && s.drag_brick_id > 0) {
                        const int cell_x =
                            dropCell(event.x, origin.x, s.drag_offset.x, cell);
                        const int cell_y =
                            dropCell(event.y, origin.y, s.drag_offset.y, cell);
                        commitDropForLead(s, store, s.tree, s.drag_brick_id,
                                          cell_x, cell_y);
                    }
                    s.drag_brick_id = 0;
                    s.drag_plan = {};
                } else {
                    const GestureEvent event = s.select_drag.update(mouse.x, mouse.y);
                    if (event.action == GestureAction::DragStart) {
                        s.drag_brick_id = event.source_id;
                    }
                    if (s.select_drag.dragging() && s.drag_brick_id > 0) {
                        updateDropPreview(s, s.tree, mouse, origin, cell);
                    }
                }
            }
        }
        const bool canvas_hovered = ImGui::IsWindowHovered();
        const bool background_hovered =
            canvas_hovered && !s.free_brick_hovered && !ImGui::IsAnyItemHovered();
        if (background_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            s.press.cancel();
            s.select_drag.cancel();
            s.selected_bricks.clear();
            s.drag_brick_id = 0;
            s.drag_plan = {};
            s.resizing_brick = false;
            s.resize_brick_id = 0;
        }
        if (background_hovered && s.search.empty() &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            s.canvas_menu_cell_x = dropCell(mouse.x, origin.x, 0.0f, cell);
            s.canvas_menu_cell_y = dropCell(mouse.y, origin.y, 0.0f, cell);
            ImGui::OpenPopup("##canvas_context");
        }
        drawCanvasContextMenu(store, s);
        ImGui::EndChild();
    } else {
    ImGui::BeginChild("##list", ImVec2(0.0f, std::max(1.0f, ImGui::GetContentRegionAvail().y - reserve)));
    if (s.list.empty()) {
        ImGui::TextDisabled(
            "%s", s.language.text(!s.search.empty()
                                      ? "Nothing found."
                                      : "This bookmark has no snippets yet — type below to add one."));
    }

    const float pad_x = style.FramePadding.x * 1.5f;
    const float pad_y = style.FramePadding.y;
    const float line_h = ImGui::GetTextLineHeight();
    const float gap = style.ItemSpacing.y * 0.3f;
    const float spacing = style.ItemSpacing.x;
    const ImU32 col_dim = ImGui::GetColorU32(appearance::mix(fg, bg, 0.35f));

    // Перестановка удержанием доступна для плоского списка корней.
    const bool only_roots = std::all_of(s.list.begin(), s.list.end(),
                                        [](const ui_detail::BrickRow& row) { return row.depth == 0; });
    const bool can_drag = s.search.empty() && only_roots && !s.trash_selected;
    int hovered_comment_id = 0;
    std::vector<VerticalRowSlot> vertical_slots;
    vertical_slots.reserve(s.list.size());
    for (std::size_t i = 0; i < s.list.size(); ++i) {
        const ui_detail::BrickRow& row = s.list[i];
        if (row.brick == nullptr || row.root == nullptr) {
            continue;
        }
        const Brick& brick = *row.brick;
        const Snippet* snippet = brick.snippet.has_value() ? &*brick.snippet : nullptr;
        ImGui::PushID(brick.id);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + row.depth * 22.0f);
        const std::string title = snippet != nullptr ? snippet->title : std::string();
        const std::string preview = snippet != nullptr
                                        ? snippet->body.substr(0, snippet->body.find('\n'))
                                        : std::string();
        const bool single_line = snippet == nullptr || snippet->title == snippet->body;
        const float block_h = pad_y * 2.0f + (single_line ? line_h : line_h * 2.0f + gap);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);

        const bool pressed = ImGui::InvisibleButton("##block", ImVec2(width, block_h));
        const bool hovered = ImGui::IsItemHovered();
        if (can_drag) {
            vertical_slots.push_back({brick.id, pos.y, pos.y + block_h, pos.x, pos.x + width});
            if (hovered && ImGui::IsMouseClicked(0)) {
                s.press.press(brick.id, ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y,
                              ImGui::GetTime());
                s.drag_brick_id = 0;
                s.drag_plan = {};
            }
        } else if (pressed && !s.trash_selected) {
            copyBrickToClipboard(store, *row.root);
            s.dirty = true;
        }

        drawBrickContextMenu(store, s, brick, snippet, hovered, s.trash_selected);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 end(pos.x + width, pos.y + block_h);
        const bool colored = brick.style.color != 0;
        const std::array<float, 3> bg_rgb = colorToRgb(brick.style.color);
        const ImVec4 custom_bg = colored ? ImVec4(bg_rgb[0], bg_rgb[1], bg_rgb[2], 1.0f) : ImVec4();
        const ImVec4 brick_text_vec = colored ? contrastText(brick.style.color) : fg;
        const ImU32 brick_text = ImGui::GetColorU32(brick_text_vec);
        const ImU32 brick_dim = colored
                                    ? ImGui::GetColorU32(appearance::mix(brick_text_vec, custom_bg, 0.25f))
                                    : col_dim;
        const float rounding = static_cast<float>(brick.style.corner_radius);
        dl->AddRectFilled(pos, end,
                          colored ? ImGui::GetColorU32(appearance::mix(custom_bg, brick_text_vec,
                                                                        hovered ? 0.08f : 0.0f))
                                  : ImGui::GetColorU32(appearance::mix(bg, fg, hovered ? 0.16f : 0.07f)),
                          rounding);
        dl->AddRect(pos, end,
                    colored ? ImGui::GetColorU32(appearance::mix(custom_bg, brick_text_vec,
                                                                  hovered ? 0.50f : 0.25f))
                            : ImGui::GetColorU32(appearance::mix(bg, fg, hovered ? 0.40f : 0.18f)),
                    rounding);

        const std::string meta = snippet != nullptr ? snippetMeta(*snippet) : std::string();
        const float meta_x = pos.x + width - pad_x - ImGui::CalcTextSize(meta.c_str()).x;
        if (!meta.empty() && meta_x > pos.x + pad_x) {
            dl->AddText(ImVec2(meta_x, pos.y + pad_y), brick_dim, meta.c_str());
        }
        const float clip_right = std::max(pos.x + pad_x + 1.0f,
                                          meta.empty() ? pos.x + width - pad_x : meta_x - spacing);
        dl->PushClipRect(ImVec2(pos.x + pad_x, pos.y), ImVec2(clip_right, pos.y + block_h), true);
        if (single_line) {
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), brick_text,
                        snippet != nullptr ? snippet->body.c_str() : title.c_str());
        } else {
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), brick_text, title.c_str());
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y + line_h + gap), brick_dim, preview.c_str());
        }
        dl->PopClipRect();

        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (showBrickTooltip(s, brick, snippet)) {
                hovered_comment_id = brick.id;
            }
        }
        ImGui::PopID();
    }
    if (can_drag) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (s.press.active()) {
            if (!ImGui::GetIO().MouseDown[0]) {
                const GestureEvent event = s.press.release(mouse.x, mouse.y, ImGui::GetTime());
                if (event.action == GestureAction::Click) {
                    for (const ui_detail::BrickRow& row : s.list) {
                        if (row.brick != nullptr && row.root != nullptr &&
                            row.brick->id == event.source_id) {
                            copyBrickToClipboard(store, *row.root);
                            s.dirty = true;
                            break;
                        }
                    }
                } else if (event.action == GestureAction::DragEnd &&
                           s.drag_brick_id > 0) {
                    const int source_index =
                        verticalSourceIndex(vertical_slots, s.drag_brick_id);
                    const int target_index = reorderIndexAfterRemoval(
                        source_index, verticalInsertionBefore(vertical_slots, event.y));
                    if (source_index >= 0 && source_index != target_index &&
                        target_index >= 0 &&
                        target_index < static_cast<int>(vertical_slots.size())) {
                        ui_detail::BrickRow moved =
                            std::move(s.list[static_cast<std::size_t>(source_index)]);
                        s.list.erase(s.list.begin() + source_index);
                        s.list.insert(s.list.begin() + target_index, std::move(moved));
                    }
                    std::vector<int> ids;
                    ids.reserve(s.list.size());
                    for (const ui_detail::BrickRow& item : s.list) {
                        if (item.brick != nullptr) {
                            ids.push_back(item.brick->id);
                        }
                    }
                    if (source_index >= 0 && source_index != target_index &&
                        store.reorderBricks(s.active_bookmark, 0, ids)) {
                        s.status_error.clear();
                        store.addLog("reorder", "Изменён порядок кирпичей в закладке «" +
                                                    std::string(activeBookmarkName(s)) + "»");
                    } else if (source_index >= 0 && source_index != target_index) {
                        s.status_error = store.lastError();
                        store.addLog("reorder", "Не удалось сохранить порядок кирпичей: " +
                                                    s.status_error, true);
                    }
                    s.dirty = true;
                }
                s.drag_brick_id = 0;
                s.drag_plan = {};
            } else {
                const GestureEvent event = s.press.update(mouse.x, mouse.y, ImGui::GetTime());
                if (event.action == GestureAction::DragStart) {
                    s.drag_brick_id = event.source_id;
                }
            }
        }
        if (s.press.dragging() && s.drag_brick_id > 0 && !vertical_slots.empty()) {
            const int before = verticalInsertionBefore(vertical_slots, mouse.y);
            float line_y = vertical_slots.back().bottom + style.ItemSpacing.y * 0.5f;
            if (before == 0) {
                line_y = vertical_slots.front().top - style.ItemSpacing.y * 0.5f;
            } else if (before < static_cast<int>(vertical_slots.size())) {
                line_y = (vertical_slots[static_cast<std::size_t>(before - 1)].bottom +
                          vertical_slots[static_cast<std::size_t>(before)].top) * 0.5f;
            }
            ImGui::GetWindowDrawList()->AddLine(
                ImVec2(vertical_slots.front().left, line_y),
                ImVec2(vertical_slots.front().right, line_y), ImGui::GetColorU32(fg), 2.0f);
        }
    }
    if (hovered_comment_id == 0) {
        s.hovered_brick_id = 0;
    }
    ImGui::EndChild();
    }
    if (bookmark_colored) {
        ImGui::PopStyleColor();
    }

    // --- Inline-добавление: строка, Enter превращает её в блок-сниппет ---
    if (s.active_bookmark > 0 && !s.trash_selected) {
        if (s.focus_new) {
            ImGui::SetKeyboardFocusHere();
            s.focus_new = false;
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##new_snippet",
                                     s.language.text("New snippet: name or command, Enter to add"),
                                     &s.new_text,
                                     ImGuiInputTextFlags_EnterReturnsTrue)) {
            const std::string command = strutil::trim(s.new_text);
            if (!command.empty()) {
                const std::string bookmark_name = activeBookmarkName(s);
                const std::string title =
                    strutil::utf8Prefix(command, strutil::kMaxSnippetTitleLength);
                const int new_id = store.add(title, command, {}, s.active_bookmark);
                if (new_id > 0) {
                    s.add_error.clear();
                    s.status_error.clear();
                    s.new_text.clear();
                    s.search.clear();
                    s.dirty = true;
                    store.addLog("add", "Добавлен сниппет #" + std::to_string(new_id) +
                                             " в закладку «" + bookmark_name + "»");
                } else {
                    s.add_error = store.lastError();
                    store.addLog("add", "Не удалось добавить сниппет в закладку «" +
                                             bookmark_name + "»: " + s.add_error, true);
                }
            }
            s.focus_new = true; // можно сразу вводить следующую строку
        }
        if (ImGui::IsItemEdited()) {
            s.add_error.clear();
        }
        if (!s.add_error.empty()) {
            ImGui::TextColored(red, "%s", s.add_error.c_str());
        }
    }
    if (!s.status_error.empty()) {
        ImGui::TextColored(red, "%s", s.status_error.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x##clear_status")) {
            s.status_error.clear();
        }
    }

    // Esc в главном окне: сначала закрывает строку поиска, затем отменяет
    // активное взаимодействие и сбрасывает выделение. Открытое всплывающее
    // меню обрабатывает Esc само.
    if (escapePressed() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        if (s.search_open) {
            s.search_open = false;
            s.search.clear();
            s.dirty = true;
        } else if (!s.selected_bricks.empty() || s.press.active() || s.select_drag.active() ||
                   s.resizing_brick) {
            s.press.cancel();
            s.select_drag.cancel();
            s.selected_bricks.clear();
            s.drag_brick_id = 0;
            s.drag_plan = {};
            s.resizing_brick = false;
            s.resize_brick_id = 0;
        }
    }

    // --- Окно редактирования сниппета ---
    if (s.edit_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 28.0f, ImGui::GetFontSize() * 22.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Edit snippet")) + "##edit").c_str(),
                         &open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::InputText(s.language.text("Name"), &s.title);
            ImGui::InputTextMultiline(s.language.text("Command"), &s.body,
                                      ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 6.0f));
            ImGui::InputTextWithHint(s.language.text("Tags"),
                                     s.language.text("comma-separated: linux, git"), &s.tags);
            if (!s.form_error.empty()) {
                ImGui::TextColored(red, "%s", s.form_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Save"))) {
                if (store.update(s.edit_id, s.title, s.body, parseTags(s.tags.c_str()))) {
                    store.addLog("update", "Изменён сниппет #" + std::to_string(s.edit_id));
                    s.dirty = true;
                    open = false;
                } else {
                    s.form_error = store.lastError();
                    store.addLog("update", "Не удалось изменить сниппет #" + std::to_string(s.edit_id) +
                                               ": " + s.form_error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.edit_open = false;
            s.form_error.clear();
        }
    }

    // --- Окно подтверждения удаления сниппета ---
    if (s.delete_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Delete snippet?")) + "##delete_snippet").c_str(),
                         &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::Text(s.language.text(
                            "Delete snippet “%s” (#%d)?\nThe brick will be moved to Trash."),
                        s.delete_title.c_str(), s.delete_id);
            if (!s.delete_error.empty()) {
                ImGui::TextColored(red, "%s", s.delete_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Delete"))) {
                const int id = s.delete_id;
                if (store.remove(id)) {
                    store.addLog("delete", "Удалён сниппет #" + std::to_string(id));
                    s.status_error.clear();
                    s.dirty = true;
                    s.bookmarks_dirty = true;
                    open = false;
                } else {
                    s.delete_error = store.lastError();
                    store.addLog("delete", "Не удалось удалить сниппет #" +
                                               std::to_string(id) + ": " + s.delete_error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.delete_open = false;
            s.delete_id = 0;
            s.delete_title.clear();
            s.delete_error.clear();
        }
    }

    // --- Окно новой закладки / свойств закладки ------------------------------
    if (s.bookmark_form_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Bookmark properties")) + "##bookmark").c_str(),
                         &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(
                s.language.text(s.bookmark_mode == 1 ? "New bookmark" : "Name and color"));
            ImGui::Separator();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
            ImGui::InputText(s.language.text("Name"), &s.bookmark_name);
            ImGui::ColorEdit3(s.language.text("Bookmark color"), s.bookmark_color.data());
            if (!s.bookmark_error.empty()) {
                ImGui::TextColored(red, "%s", s.bookmark_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Save"))) {
                const std::string name = s.bookmark_name;
                const std::uint32_t color = rgbToColor(s.bookmark_color);
                bool ok = false;
                if (s.bookmark_mode == 1) {
                    int new_id = 0;
                    ok = store.runInTransaction([&]() -> bool {
                        new_id = store.addBookmark(name);
                        return new_id > 0 && store.setBookmarkColor(new_id, color);
                    });
                    if (ok) {
                        s.active_bookmark = new_id; // сразу переключаемся на новую закладку
                        s.trash_selected = false;
                        s.selected_bricks.clear();
                        s.resizing_brick = false;
                        s.resize_brick_id = 0;
                        s.dirty = true;
                        store.addLog("bookmark", "Создана закладка «" + name + "» (#" +
                                                     std::to_string(new_id) + ")");
                    } else {
                        s.bookmark_error = store.lastError();
                        store.addLog("bookmark", "Не удалось создать закладку «" + name + "»: " +
                                                     s.bookmark_error, true);
                    }
                } else {
                    ok = store.runInTransaction([&]() -> bool {
                        return store.renameBookmark(s.bookmark_edit_id, name) &&
                               store.setBookmarkColor(s.bookmark_edit_id, color);
                    });
                    if (ok) {
                        store.addLog("bookmark", "Закладка #" + std::to_string(s.bookmark_edit_id) +
                                                     " изменена: «" + name + "»");
                    } else {
                        s.bookmark_error = store.lastError();
                        store.addLog("bookmark", "Не удалось переименовать закладку #" +
                                                     std::to_string(s.bookmark_edit_id) + " в «" + name +
                                                     "»: " + s.bookmark_error, true);
                    }
                }
                // Даже при ошибке перечитываем список: транзакция могла быть
                // прервана после части вложенных операций.
                s.bookmarks_dirty = true;
                if (ok) {
                    open = false;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.bookmark_form_open = false;
            s.bookmark_error.clear();
        }
    }

    // --- Окно подтверждения удаления закладки ---
    if (s.delete_bookmark_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Delete bookmark?")) + "##delete_bookmark").c_str(),
                         &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::Text(s.language.text(
                            "Delete bookmark “%s”?\nThe bookmark and its bricks will be moved to Trash."),
                        s.delete_bookmark_name.c_str());
            if (!s.delete_bookmark_error.empty()) {
                ImGui::TextColored(red, "%s", s.delete_bookmark_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Delete"))) {
                const int id = s.delete_bookmark_id;
                const std::string name = s.delete_bookmark_name;
                if (store.removeBookmark(id)) {
                    store.addLog("bookmark", "Удалена закладка «" + name + "» (#" +
                                                 std::to_string(id) + ") в корзину");
                    s.status_error.clear();
                    s.bookmarks_dirty = true;
                    s.dirty = true;
                    open = false;
                } else {
                    s.delete_bookmark_error = store.lastError();
                    store.addLog("bookmark", "Не удалось удалить закладку «" + name +
                                                 "»: " + s.delete_bookmark_error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.delete_bookmark_open = false;
            s.delete_bookmark_id = 0;
            s.delete_bookmark_name.clear();
            s.delete_bookmark_error.clear();
        }
    }

    // --- Подтверждение окончательной очистки корзины -------------------------
    if (s.purge_confirm_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Purge deleted?")) + "##purge").c_str(),
                         &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(s.language.text(
                "Permanently delete all bricks from the trash?"));
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Purge"))) {
                if (store.purgeTrash()) {
                    store.addLog("trash", "Корзина очищена");
                    s.trash_selected = false;
                    s.bookmarks_dirty = true;
                    s.dirty = true;
                    open = false;
                } else {
                    store.addLog("trash", "Не удалось очистить корзину: " + store.lastError(), true);
                    s.general_error = store.lastError();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
            if (!s.general_error.empty()) {
                ImGui::TextColored(red, "%s", s.general_error.c_str());
            }
        }
        ImGui::End();
        if (!open) {
            s.purge_confirm_open = false;
            s.general_error.clear();
        }
    }

    // --- Свойства кирпича ---------------------------------------------------
    if (s.brick_props_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Brick properties")) + "##brick_props").c_str(),
                         &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::ColorEdit3(s.language.text("Color"), s.brick_color.data());
            ImGui::SliderInt(s.language.text("Corner radius"), &s.brick_radius, 0, kBrickMaxRadius,
                             "%d px");
            ImGui::InputTextMultiline(s.language.text("Comment"), &s.brick_comment,
                                      ImVec2(ImGui::GetFontSize() * 26.0f, ImGui::GetTextLineHeight() * 5.0f));
            ImGui::Spacing();
            ImGui::SeparatorText(s.language.text("Command separator"));
            ImGui::TextWrapped("%s", s.language.text("Between commands in a group; space by default"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##command_separator", s.language.text("Space"),
                                     &s.brick_command_separator);
            const std::string separator_sample = "cmd1" + s.brick_command_separator + "cmd2";
            ImGui::TextDisabled("%s", separator_sample.c_str());
            ImGui::TextUnformatted(s.language.text("Without spaces:"));
            ImGui::SameLine();
            if (ImGui::SmallButton(s.language.text("Space"))) {
                s.brick_command_separator = " ";
            }
            for (const char* preset : {"&&", "||", "|", ";"}) {
                ImGui::SameLine();
                if (ImGui::SmallButton(preset)) {
                    s.brick_command_separator = preset;
                }
            }
            ImGui::TextUnformatted(s.language.text("With spaces:"));
            ImGui::SameLine();
            bool first_spaced_preset = true;
            for (const char* preset : {" && ", " || ", " | ", "; "}) {
                if (!first_spaced_preset) {
                    ImGui::SameLine();
                }
                first_spaced_preset = false;
                if (ImGui::SmallButton(preset)) {
                    s.brick_command_separator = preset;
                }
            }
            if (!s.brick_error.empty()) {
                ImGui::TextColored(red, "%s", s.brick_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Save"))) {
                const BrickStyle brick_style{rgbToColor(s.brick_color), s.brick_radius, s.brick_comment};
                if (s.brick_command_separator.empty()) {
                    s.brick_error = s.language.text("Command separator cannot be empty");
                } else if (store.setBrickProperties(s.brick_props_id, brick_style,
                                                    s.brick_command_separator)) {
                    store.addLog("update", "Изменены свойства кирпича #" +
                                               std::to_string(s.brick_props_id));
                    s.dirty = true;
                    open = false;
                } else {
                    s.brick_error = store.lastError();
                    store.addLog("update", "Не удалось изменить кирпич #" +
                                               std::to_string(s.brick_props_id) + ": " + s.brick_error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.brick_props_open = false;
            s.brick_error.clear();
        }
    }

    // --- Окно настроек внешнего вида ---
    if (s.settings_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 32.0f, ImGui::GetFontSize() * 23.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin((std::string(s.language.text("Settings")) + "##settings").c_str(), &open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(s.language.text("View"));
            ImGui::Separator();
            const bool free_mode = s.view_mode == "free";
            if (ImGui::RadioButton(s.language.text("Vertical list"), !free_mode) && free_mode) {
                s.view_mode = "vertical";
                s.press.cancel();
                s.select_drag.cancel();
                s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
                if (!saveSetting(s, store, "view_mode", s.view_mode,
                                 "Режим отображения: вертикальный")) {
                    s.view_mode = "free";
                }
                s.dirty = true;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton(s.language.text("Free canvas"), free_mode) && !free_mode) {
                s.view_mode = "free";
                s.press.cancel();
                s.select_drag.cancel();
                s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
                if (!saveSetting(s, store, "view_mode", s.view_mode,
                                 "Режим отображения: свободный холст")) {
                    s.view_mode = "vertical";
                }
                s.dirty = true;
            }
            ImGui::Spacing();
            ImGui::TextUnformatted(s.language.text("Language"));
            ImGui::Separator();
            const localization::Language* current_language = nullptr;
            for (const localization::Language& language : s.language.languages()) {
                if (language.code == s.language.code()) {
                    current_language = &language;
                    break;
                }
            }
            const std::string preview =
                current_language != nullptr ? current_language->name : s.language.code();
            ImGui::TextUnformatted(s.language.text("Interface language"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##language", preview.c_str())) {
                for (const localization::Language& language : s.language.languages()) {
                    const std::string item = language.name + " (" + language.code + ")";
                    const bool selected = language.code == s.language.code();
                    if (ImGui::Selectable(item.c_str(), selected)) {
                        const std::string previous = s.language.code();
                        std::string error;
                        if (s.language.select(language.code, error)) {
                            if (saveSetting(s, store, "ui_language", language.code,
                                            "Язык интерфейса: " + language.name)) {
                                s.language_error.clear();
                            } else {
                                std::string revert_error;
                                s.language.select(previous, revert_error);
                            }
                        } else {
                            s.language_error = error;
                        }
                        break;
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            if (!s.language_error.empty()) {
                ImGui::TextColored(red, "%s", s.language_error.c_str());
            }
            ImGui::Spacing();
            ImGui::TextUnformatted(s.language.text("Controls"));
            ImGui::Separator();
            const bool select_first = s.interaction_mode == "select_first";
            if (ImGui::RadioButton(s.language.text("Click copies, hold moves"),
                                   !select_first) &&
                select_first) {
                s.interaction_mode = "copy_on_click";
                s.press.cancel();
                s.select_drag.cancel();
                s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
                if (!saveSetting(s, store, "interaction_mode", s.interaction_mode,
                                 "Режим управления: копирование кликом")) {
                    s.interaction_mode = "select_first";
                }
            }
            ImGui::SameLine();
            if (ImGui::RadioButton(s.language.text("Click selects, double-click copies"),
                                   select_first) &&
                !select_first) {
                s.interaction_mode = "select_first";
                s.press.cancel();
                s.select_drag.cancel();
                s.selected_bricks.clear();
                s.resizing_brick = false;
                s.resize_brick_id = 0;
                if (!saveSetting(s, store, "interaction_mode", s.interaction_mode,
                                 "Режим управления: выделение первым кликом")) {
                    s.interaction_mode = "copy_on_click";
                }
            }
            ImGui::Spacing();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
            if (ImGui::SliderInt(s.language.text("Move delay"), &s.move_delay_ms,
                                 100, 1000, s.language.text("%d ms"))) {
                s.press.setLongPressSeconds(static_cast<float>(s.move_delay_ms) / 1000.0f);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                saveSetting(s, store, "move_delay_ms", std::to_string(s.move_delay_ms),
                            "Задержка перемещения: " + std::to_string(s.move_delay_ms) + " мс");
            }
            ImGui::Spacing();
            ImGui::TextUnformatted(s.language.text("Appearance"));
            ImGui::Separator();
            bool changed = false;
            changed |= ImGui::ColorEdit3(s.language.text("Background color"), s.look.bg);
            changed |= ImGui::ColorEdit3(s.language.text("Text color"), s.look.text);
            changed |= ImGui::SliderInt(s.language.text("Font size"), &s.look.fontSize, 12,
                                        40, "%d px");
            ImGui::Spacing();
            if (ImGui::Button(s.language.text("Reset"))) {
                s.look = appearance::Settings{};
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Close"))) {
                open = false;
            }
            if (changed) {
                appearance::apply(s.look);
                s.appearance_dirty = true;
            }
        }
        ImGui::End();
        if (!open) {
            if (s.appearance_dirty) {
                saveAppearance(s, store);
            }
            s.settings_open = false;
        }
    }
    // Сохраняем настройки, когда пользователь отпустил виджет (не на каждом кадре перетаскивания).
    if (s.appearance_dirty && !ImGui::IsAnyItemActive()) {
        saveAppearance(s, store);
    }

    // --- Окно экспорта/импорта JSON (Файл → Экспорт/Импорт) ---
    if (s.transfer_open) {
        const bool is_export = s.transfer_mode == 1;
        const ImVec4 green(0.45f, 0.85f, 0.50f, 1.0f);
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 32.0f, ImGui::GetFontSize() * 11.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        const std::string transfer_title =
            std::string(s.language.text(is_export ? "Export snippets" : "Import snippets")) +
            "##transfer";
        if (ImGui::Begin(transfer_title.c_str(),
                         &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(s.language.text(
                is_export ? "JSON file to export:" : "JSON file to import:"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##transfer_path", &s.transfer_path);
            ImGui::Spacing();

            if (ImGui::Button(s.language.text(is_export ? "Export" : "Import"))) {
                const std::string path = strutil::trim(s.transfer_path);
                if (path.empty()) {
                    s.transfer_result = s.language.text("Enter a file path");
                    s.transfer_error = true;
                } else if (is_export) {
                    const transfer::ExportResult result = transfer::exportJson(store, path);
                    if (result.ok) {
                        s.transfer_result =
                            std::string(s.language.text("Snippets exported: ")) +
                            std::to_string(result.count) + "\n" + path;
                        s.transfer_error = false;
                        store.addLog("transfer", "Экспорт JSON: " + std::to_string(result.count) +
                                                     " сниппетов в " + path);
                    } else {
                        s.transfer_result = result.error;
                        s.transfer_error = true;
                        store.addLog("transfer", "Ошибка экспорта JSON в " + path + ": " +
                                                     result.error, true);
                    }
                } else {
                    const transfer::ImportResult result = transfer::importJson(store, path);
                    if (result.ok) {
                        s.transfer_result =
                            std::string(s.language.text("Snippets added: ")) +
                            std::to_string(result.added) +
                            s.language.text("\nSkipped (already present/invalid): ") +
                            std::to_string(result.skipped) +
                            s.language.text("\nBookmarks created: ") +
                            std::to_string(result.bookmarks_created) + "\n" + path;
                        s.transfer_error = false;
                        store.addLog("transfer", "Импорт JSON из " + path + ": добавлено=" +
                                                     std::to_string(result.added) + ", пропущено=" +
                                                     std::to_string(result.skipped) + ", новых закладок=" +
                                                     std::to_string(result.bookmarks_created));
                        s.bookmarks_dirty = true;
                        s.dirty = true;
                    } else {
                        s.transfer_result = result.error;
                        s.transfer_error = true;
                        store.addLog("transfer", "Ошибка импорта JSON из " + path + ": " +
                                                     result.error, true);
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Close"))) {
                open = false;
            }
            if (!s.transfer_result.empty()) {
                ImGui::Spacing();
                ImGui::TextColored(s.transfer_error ? red : green, "%s", s.transfer_result.c_str());
            }
        }
        ImGui::End();
        if (!open) {
            s.transfer_open = false;
            s.transfer_result.clear();
        }
    }

    // --- Окно логов (О программе → Логи...) ---
    s.logs.draw(store, s.logs_open, s.language);

    ImGui::End();
}
