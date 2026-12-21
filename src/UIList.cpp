// snip — закладки, поиск, загрузка дерева и вертикальный список.

#include "UIInternal.h"

#include "Appearance.h"
#include "SnippetStore.h"
#include "Text.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ui_detail {

void loadBookmarks(State& s, SnippetStore& store) {
    // --- Закладки: загрузка и выбор активной ---
    if (s.bookmarks_dirty) {
        std::vector<Bookmark> loaded_bookmarks = store.getBookmarks();
        if (!store.lastError().empty()) {
            s.status_error = errorErrorf(s, "bookmarks_read_failed",
                                         store.lastError().c_str());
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
            s.status_error = errorErrorf(s, "trash_read_failed",
                                         store.lastError().c_str());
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
}

void drawBookmarkTabs(State& s, SnippetStore& store) {
    (void)store;
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 bg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 fg = style.Colors[ImGuiCol_Text];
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
}

void drawSearchBar(State& s) {
    const ImGuiStyle& style = ImGui::GetStyle();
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
}

void refreshTree(State& s, SnippetStore& store) {
    // Перечитываем список только когда он изменился (закладка, поиск, CRUD, копирование).
    if (s.dirty) {
        std::vector<Brick> loaded_tree = s.trash_selected
                                             ? store.getTrashBricks()
                                             : store.getBrickTree(s.active_bookmark);
        if (!store.lastError().empty()) {
            s.status_error = errorErrorf(s, "brick_list_read_failed",
                                         store.lastError().c_str());
            s.dirty = false;
        } else {
            std::unordered_set<int> matches;
            bool search_ok = true;
            if (!s.search.empty()) {
                const std::vector<Snippet> found = s.trash_selected
                                                       ? store.searchTrash(s.search)
                                                       : store.search(s.search);
                if (!store.lastError().empty()) {
                    s.status_error = errorErrorf(s, "search_failed",
                                                 store.lastError().c_str());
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
}

void drawTrashHeader(State& s) {
    if (s.trash_selected) {
        ImGui::TextDisabled("%s",
                            s.language.text("Deleted bricks — right-click to restore"));
        ImGui::SameLine();
        if (ImGui::Button(s.language.text("Purge deleted…"))) {
            s.status_error.clear();
            s.purge_confirm_open = true;
        }
    }
}

void drawVerticalList(State& s, SnippetStore& store, float reserve) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 bg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 fg = style.Colors[ImGuiCol_Text];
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
            copyBrickToClipboard(s, store, *row.root);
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
                            copyBrickToClipboard(s, store, *row.root);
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
                    } else if (source_index >= 0 && source_index != target_index) {
                        s.status_error = errorErrorf(s, "brick_order_save_failed",
                                                     store.lastError().c_str());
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

} // namespace ui_detail
