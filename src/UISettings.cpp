// snip — окно настроек: вид, язык, управление, внешний вид.

#include "UIInternal.h"

#include "Appearance.h"
#include "SnippetStore.h"

#include "imgui.h"

#include <string>

namespace ui_detail {

void drawSettings(State& s, SnippetStore& store) {
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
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
                if (!saveSetting(s, store, "view_mode", s.view_mode)) {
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
                if (!saveSetting(s, store, "view_mode", s.view_mode)) {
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
                            if (saveSetting(s, store, "ui_language", language.code)) {
                                s.language_error.clear();
                            } else {
                                std::string revert_error;
                                s.language.select(previous, revert_error);
                            }
                        } else {
                            s.language_error = errorErrorf(s, "language_load_failed",
                                                           language.code.c_str(),
                                                           error.c_str());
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
                if (!saveSetting(s, store, "interaction_mode", s.interaction_mode)) {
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
                if (!saveSetting(s, store, "interaction_mode", s.interaction_mode)) {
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
                saveSetting(s, store, "move_delay_ms", std::to_string(s.move_delay_ms));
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
}

} // namespace ui_detail
