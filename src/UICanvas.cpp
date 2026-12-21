// snip — свободный холст, drag-and-drop, контекстные меню и выравнивание.

#include "UIInternal.h"

#include "Appearance.h"
#include "BrickCommand.h"
#include "SnippetStore.h"
#include "Text.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ui_detail {

// Выращивает родителя и его предков под новые дочерние геометрии. После
// успешного изменения roots перечитываются из хранилища.
bool growParentForIncoming(State& s, SnippetStore& store, std::vector<Brick>& roots,
                           int parent_id, const std::vector<int>& replaced,
                           const std::vector<BrickGeometry>& incoming) {
    const auto updates = planParentGrowth(roots, parent_id, replaced, incoming);
    if (!updates.has_value()) {
        s.status_error = errorMessage(s, "brick_parent_not_found");
        return false;
    }
    if (updates->empty()) {
        return true;
    }
    if (!store.applyBrickGeometryPlan(*updates)) {
        s.status_error = errorErrorf(s, "brick_parent_grow_failed",
                                     store.lastError().c_str());
        return false;
    }
    roots = store.getBrickTree(s.active_bookmark);
    if (roots.empty() && !store.lastError().empty()) {
        s.status_error = errorErrorf(s, "brick_tree_reload_failed",
                                     store.lastError().c_str());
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
                failure = errorMessage(s, "brick_place_failed");
                return false;
            }
            if (!growParentForIncoming(s, store, roots, plan.parent_id, {}, {plan.geometry})) {
                failure = s.status_error;
                return false;
            }
            plan = planBrickDrop(roots, brick_id, cell_x, cell_y);
        }
        if (!plan.valid) {
            failure = errorMessage(s, "brick_place_failed");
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
    } else if (!failure.empty()) {
        s.status_error = failure;
    } else {
        const std::string error = store.lastError();
        if (!error.empty()) {
            s.status_error = errorErrorf(s, "brick_move_failed", error.c_str());
        } else {
            s.status_error = errorMessage(s, "brick_move_no_space");
        }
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
        s.status_error = errorMessage(s, "group_common_parent_required");
        return false;
    }
    std::string failure;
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
                failure = errorMessage(s, "brick_group_place_failed");
                return false;
            }
        }
        const auto layout = planGroupDropWithPush(roots, plan);
        if (!layout.has_value()) {
            return false;
        }
        std::vector<BrickGeometryUpdate> updates = layout->sibling_updates;
        updates.insert(updates.end(), layout->moving.begin(), layout->moving.end());
        if (!store.setBrickGeometryBatch(updates)) {
            failure = store.lastError();
            return false;
        }
        return true;
    });
    if (!moved) {
        if (!failure.empty()) {
            s.status_error = failure;
        } else {
            const std::string error = store.lastError();
            if (!error.empty()) {
                s.status_error = errorErrorf(s, "group_move_failed", error.c_str());
            } else {
                s.status_error = errorMessage(s, "group_move_no_space");
            }
        }
        s.dirty = true;
        return false;
    }
    s.status_error.clear();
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
void copyBrickToClipboard(State& s, SnippetStore& store, const Brick& root) {
    std::vector<int> ids;
    const std::string command = composeBrickCommand(root, ids);
    if (command.empty() || ids.empty()) {
        return;
    }
    ImGui::SetClipboardText(command.c_str());
    if (!store.incrementUse(ids)) {
        s.status_error = errorErrorf(s, "copy_statistics_failed",
                                     store.lastError().c_str());
    }
}

void drawBrickContextMenu(SnippetStore& store, State& s, const Brick& brick, const Snippet* snippet,
                          bool item_hovered, bool trashed) {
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
            } else {
                s.status_error = errorErrorf(s, "brick_restore_failed",
                                             store.lastError().c_str());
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
        } else {
            s.status_error = errorErrorf(s, "brick_delete_failed",
                                         store.lastError().c_str());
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
            s.selected_bricks.clear();
            s.selected_bricks.insert(created);
            s.dirty = true;
        } else {
            s.status_error = errorErrorf(s, "empty_brick_create_failed",
                                         store.lastError().c_str());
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
                copyBrickToClipboard(s, store, root);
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
            if (!store.setBrickGeometry(brick.id, target)) {
                s.status_error = errorErrorf(s, "brick_resize_failed",
                                             store.lastError().c_str());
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
void drawAlignmentBar(State& s, SnippetStore& store) {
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
                s.status_error = errorMessage(s, "alignment_adjacent_required");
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
                s.status_error = errorMessage(s, "alignment_overlap");
            } else if (updates.empty() || store.setBrickGeometryBatch(updates)) {
                s.status_error.clear();
                s.dirty = true;
            } else {
                s.status_error = errorErrorf(s, "alignment_failed",
                                             store.lastError().c_str());
            }
        }
    }
}

void drawFreeCanvas(State& s, SnippetStore& store, float reserve) {
    const ImGuiStyle& style = ImGui::GetStyle();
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
                                copyBrickToClipboard(s, store, *row.root);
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
    }
}

} // namespace ui_detail
