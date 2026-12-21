// snip — главный UI: оркестрация меню, закладок, списка/холста и диалогов.
// Реализация разделена на UICommon, UIList, UICanvas, UIDialogs, UISettings.

#include "UI.h"

#include "UIInternal.h"

#include "Appearance.h"
#include "SnippetStore.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

Ui::Ui(localization::Catalog& language)
    : state_(std::make_unique<ui_detail::State>(language)) {}

Ui::~Ui() = default;

void Ui::draw(SnippetStore& store, bool& quit) {
    ui_detail::State& s = *state_;
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::Begin("snip", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar);

    if (!store.isOpen()) {
        const std::string message =
            ui_detail::errorErrorf(s, "storage_open_failed", store.lastError().c_str());
        ImGui::TextColored(red, "%s", message.c_str());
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

    ui_detail::drawMainMenu(s, store, quit);
    ui_detail::loadBookmarks(s, store);
    ui_detail::drawBookmarkTabs(s, store);
    ui_detail::drawSearchBar(s);
    ui_detail::refreshTree(s, store);
    if (s.trash_selected) {
        ui_detail::drawTrashHeader(s);
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float reserve = ImGui::GetFrameHeight() + style.ItemSpacing.y;
    const auto active_it = std::find_if(s.bookmarks.begin(), s.bookmarks.end(),
                                        [&](const Bookmark& b) {
                                            return b.id == s.active_bookmark;
                                        });
    const bool bookmark_colored =
        active_it != s.bookmarks.end() && active_it->color != 0;
    if (bookmark_colored) {
        const std::array<float, 3> rgb = ui_detail::colorToRgb(active_it->color);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(rgb[0], rgb[1], rgb[2], 1.0f));
    }

    ui_detail::drawAlignmentBar(s, store);
    if (s.view_mode == "free" && !s.trash_selected) {
        ui_detail::drawFreeCanvas(s, store, reserve);
    } else {
        ui_detail::drawVerticalList(s, store, reserve);
    }

    if (bookmark_colored) {
        ImGui::PopStyleColor();
    }

    ui_detail::drawInlineAdd(s, store);
    ui_detail::drawStatusBar(s);
    ui_detail::handleEscape(s);
    ui_detail::drawDialogs(s, store);
    ui_detail::drawSettings(s, store);
    ui_detail::drawTransfer(s, store);

    ImGui::End();
}
