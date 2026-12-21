// snip — общие помощники UI, меню и форматирование ошибок.

#include "UIInternal.h"

#include "Appearance.h"
#include "SnippetStore.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace ui_detail {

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

void openBookmarkForm(State& s, int mode, int id, const std::string& name, std::uint32_t color) {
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
                 const std::string& value) {
    if (store.setSetting(key, value)) {
        return true;
    }
    s.status_error = errorErrorf(s, "setting_save_failed", key.c_str(),
                                 store.lastError().c_str());
    return false;
}

bool saveAppearance(State& s, SnippetStore& store) {
    if (appearance::save(store, s.look)) {
        s.appearance_dirty = false;
        return true;
    }
    s.status_error = errorErrorf(s, "appearance_save_failed", store.lastError().c_str());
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

std::string errorMessage(State& s, const char* name) {
    const errors::Entry* entry = s.language.error(name);
    if (entry == nullptr) {
        return name != nullptr ? name : "";
    }
    return "[" + std::to_string(entry->code) + "] " + entry->msg;
}

void drawMainMenu(State& s, SnippetStore& store, bool& quit) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 bg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 fg = style.Colors[ImGuiCol_Text];

    if (!ImGui::BeginMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu(s.language.text("File"))) {
        if (ImGui::MenuItem(s.language.text("New snippet"))) {
            s.focus_new = true;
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
        ImGui::EndMenu();
    }
    ImGui::EndMenuBar();
}

} // namespace ui_detail
