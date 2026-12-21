// snip — внутреннее состояние и контракты модулей UI.

#pragma once

#include "Appearance.h"
#include "Brick.h"
#include "Gesture.h"
#include "Localization.h"
#include "Text.h"

#include "imgui.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

class SnippetStore;

namespace ui_detail {

struct BrickRow {
    const Brick* brick = nullptr;
    const Brick* root = nullptr;
    int depth = 0;
};

struct State {
    explicit State(localization::Catalog& language) : language(language) {}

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
    localization::Catalog& language;
    std::string language_error;
    appearance::Settings look;


    // Окно экспорта/импорта JSON.
    bool transfer_open = false;
    int transfer_mode = 1;           // 1 — экспорт, 2 — импорт
    std::string transfer_path;
    std::string transfer_result;
    bool transfer_error = false;
};

struct VerticalRowSlot {
    int brick_id = 0;
    float top = 0.0f;
    float bottom = 0.0f;
    float left = 0.0f;
    float right = 0.0f;
};

// Общие помощники.
bool escapePressed();
std::array<float, 3> colorToRgb(std::uint32_t color);
std::uint32_t rgbToColor(const std::array<float, 3>& rgb);
ImVec4 contrastText(std::uint32_t color);
void openEditForm(State& s, const Snippet& snippet);
void openBookmarkForm(State& s, int mode, int id, const std::string& name,
                      std::uint32_t color = 0);
void openBrickProps(State& s, const Brick& brick);
void openTransferForm(State& s, int mode);
std::vector<std::string> parseTags(const char* text);
const char* activeBookmarkName(const State& s);
bool saveSetting(State& s, SnippetStore& store, const std::string& key,
                 const std::string& value);
bool saveAppearance(State& s, SnippetStore& store);
std::string snippetMeta(const Snippet& sn);
int verticalSourceIndex(const std::vector<VerticalRowSlot>& slots, int brick_id);
int verticalInsertionBefore(const std::vector<VerticalRowSlot>& slots, float mouse_y);
int dropCell(float screen_x, float canvas_origin, float grab_offset, float cell);

// Форматирование ошибки: [код] локализованное сообщение.
std::string errorMessage(State& s, const char* name);
template <typename... Args>
std::string errorErrorf(State& s, const char* name, Args... args) {
    return strutil::format(errorMessage(s, name).c_str(), args...);
}

// Крупные части главного окна.
void drawMainMenu(State& s, SnippetStore& store, bool& quit);
void loadBookmarks(State& s, SnippetStore& store);
void drawBookmarkTabs(State& s, SnippetStore& store);
void drawSearchBar(State& s);
void refreshTree(State& s, SnippetStore& store);
void drawTrashHeader(State& s);
void drawAlignmentBar(State& s, SnippetStore& store);
void drawFreeCanvas(State& s, SnippetStore& store, float reserve);
void drawVerticalList(State& s, SnippetStore& store, float reserve);
void drawInlineAdd(State& s, SnippetStore& store);
void drawStatusBar(State& s);
void handleEscape(State& s);
void drawDialogs(State& s, SnippetStore& store);
void drawSettings(State& s, SnippetStore& store);
void drawTransfer(State& s, SnippetStore& store);

// Canvas/context helpers used by list and canvas.
void copyBrickToClipboard(State& s, SnippetStore& store, const Brick& root);
bool showBrickTooltip(State& s, const Brick& brick, const Snippet* snippet);
void drawBrickContextMenu(SnippetStore& store, State& s, const Brick& brick,
                          const Snippet* snippet, bool item_hovered,
                          bool trashed = false);

} // namespace ui_detail
