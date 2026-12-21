// snip — диалоги редактирования, подтверждений, импорта/экспорта и inline-ввод.

#include "UIInternal.h"

#include "Appearance.h"
#include "SnippetStore.h"
#include "Text.h"
#include "Transfer.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace ui_detail {

void drawInlineAdd(State& s, SnippetStore& store) {
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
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
                } else {
                    s.add_error = errorErrorf(s, "snippet_add_failed",
                                              bookmark_name.c_str(),
                                              store.lastError().c_str());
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
}

void drawStatusBar(State& s) {
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    if (!s.status_error.empty()) {
        ImGui::TextColored(red, "%s", s.status_error.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x##clear_status")) {
            s.status_error.clear();
        }
    }
}

void handleEscape(State& s) {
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
}

void drawDialogs(State& s, SnippetStore& store) {
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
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
                    s.dirty = true;
                    open = false;
                } else {
                    s.form_error = errorErrorf(s, "snippet_update_failed", s.edit_id,
                                               store.lastError().c_str());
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
                    s.status_error.clear();
                    s.dirty = true;
                    s.bookmarks_dirty = true;
                    open = false;
                } else {
                    s.delete_error = errorErrorf(s, "snippet_delete_failed", id,
                                                 store.lastError().c_str());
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
                    } else {
                        s.bookmark_error = errorErrorf(s, "bookmark_create_failed",
                                                       name.c_str(),
                                                       store.lastError().c_str());
                    }
                } else {
                    ok = store.runInTransaction([&]() -> bool {
                        return store.renameBookmark(s.bookmark_edit_id, name) &&
                               store.setBookmarkColor(s.bookmark_edit_id, color);
                    });
                    if (!ok) {
                        s.bookmark_error = errorErrorf(s, "bookmark_rename_failed",
                                                       s.bookmark_edit_id, name.c_str(),
                                                       store.lastError().c_str());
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
                    s.status_error.clear();
                    s.bookmarks_dirty = true;
                    s.dirty = true;
                    open = false;
                } else {
                    s.delete_bookmark_error = errorErrorf(s, "bookmark_delete_failed",
                                                          name.c_str(),
                                                          store.lastError().c_str());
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
                    s.trash_selected = false;
                    s.bookmarks_dirty = true;
                    s.dirty = true;
                    open = false;
                } else {
                    s.status_error = errorErrorf(s, "trash_purge_failed",
                                                 store.lastError().c_str());
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(s.language.text("Cancel"))) {
                open = false;
            }
            if (!s.status_error.empty()) {
                ImGui::TextColored(red, "%s", s.status_error.c_str());
            }
        }
        ImGui::End();
        if (!open) {
            s.purge_confirm_open = false;
            s.status_error.clear();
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
                    s.brick_error = errorMessage(s, "command_separator_empty");
                } else if (store.setBrickProperties(s.brick_props_id, brick_style,
                                                    s.brick_command_separator)) {
                    s.dirty = true;
                    open = false;
                } else {
                    s.brick_error = errorErrorf(s, "brick_update_failed",
                                                s.brick_props_id,
                                                store.lastError().c_str());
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
}

void drawTransfer(State& s, SnippetStore& store) {
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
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
                    s.transfer_result = errorMessage(s, "file_path_empty");
                    s.transfer_error = true;
                } else if (is_export) {
                    const transfer::ExportResult result = transfer::exportJson(store, path);
                    if (result.ok) {
                        s.transfer_result =
                            std::string(s.language.text("Snippets exported: ")) +
                            std::to_string(result.count) + "\n" + path;
                        s.transfer_error = false;
                    } else {
                        s.transfer_result = errorErrorf(s, "json_export_failed",
                                                        path.c_str(), result.error.c_str());
                        s.transfer_error = true;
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
                        s.bookmarks_dirty = true;
                        s.dirty = true;
                    } else {
                        s.transfer_result = errorErrorf(s, "json_import_failed",
                                                        path.c_str(), result.error.c_str());
                        s.transfer_error = true;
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
}

} // namespace ui_detail
