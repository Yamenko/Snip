// snip — окно журнала событий (таблица logs): фильтр ошибок и страницы по 25 записей.

#include "LogsWindow.h"

#include "Localization.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kPageSize = 25;

// Локальное время события с миллисекундами.
std::string formatTime(std::int64_t ms) {
    const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
    const std::tm* tm = std::localtime(&seconds);
    char date[32] = "?";
    if (tm != nullptr) {
        std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", tm);
    }
    char out[48];
    const int millis = static_cast<int>(ms % 1000);
    std::snprintf(out, sizeof(out), "%s.%03d", date, millis < 0 ? 0 : millis);
    return out;
}

bool escapePressed() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           ImGui::IsKeyPressed(ImGuiKey_Escape);
}

} // namespace

void LogsWindow::draw(SnippetStore& store, bool& open, const localization::Catalog& loc) {
    if (!open) {
        was_open_ = false;
        return;
    }
    if (!was_open_) {
        page_ = 0; // при открытии показываем первую (самую свежую) страницу
        dirty_ = true;
    }

    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 fg = style.Colors[ImGuiCol_Text];
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.86f, viewport->WorkSize.y * 0.82f),
                             ImGuiCond_Appearing);

    bool is_open = true;
    if (ImGui::Begin((std::string(loc.text("Logs")) + "##logs").c_str(), &is_open,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        if (escapePressed()) {
            is_open = false;
        }

        if (dirty_) {
            const int loaded_total = store.countLogs(errors_only_);
            const std::string count_error = store.lastError();
            if (count_error.empty()) {
                total_ = loaded_total;
            }
            const int pages = std::max(1, (total_ + kPageSize - 1) / kPageSize);
            page_ = std::clamp(page_, 0, pages - 1);
            std::vector<LogEntry> loaded_rows =
                store.getLogs(page_ * kPageSize, kPageSize, errors_only_);
            const std::string rows_error = store.lastError();
            if (rows_error.empty()) {
                rows_ = std::move(loaded_rows);
            }
            error_ = !count_error.empty() ? count_error : rows_error;
            dirty_ = false;
        }

        // Фильтр и обновление.
        if (ImGui::Checkbox(loc.text("Errors only"), &errors_only_)) {
            page_ = 0;
            dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled(loc.text("Entries: %d"), total_);
        ImGui::SameLine();
        if (ImGui::Button(loc.text("Refresh"))) {
            dirty_ = true;
        }
        ImGui::Separator();

        if (!error_.empty()) {
            ImGui::TextColored(red, loc.text("Failed to read logs: %s"), error_.c_str());
        }

        // Прокручиваемая область таблицы; внизу всегда видна навигация по страницам.
        const float footer_h = ImGui::GetFrameHeight() + style.ItemSpacing.y;
        ImGui::BeginChild("##loglist",
                          ImVec2(0.0f, std::max(1.0f, ImGui::GetContentRegionAvail().y - footer_h)));
        if (rows_.empty()) {
            ImGui::TextDisabled("%s", loc.text(errors_only_ ? "No errors." : "No logs yet."));
        } else if (ImGui::BeginTable("##logtable", 4,
                                     ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                                         ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn(loc.text("Time"), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 11.5f);
            ImGui::TableSetupColumn(loc.text("Level"), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 4.5f);
            ImGui::TableSetupColumn(loc.text("Action"), ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 7.0f);
            ImGui::TableSetupColumn(loc.text("Message"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const LogEntry& entry : rows_) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(formatTime(entry.created_at).c_str());
                ImGui::TableNextColumn();
                ImGui::TextColored(entry.is_error ? red : fg, "%s",
                                   loc.text(entry.level.c_str()));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(loc.text(entry.action.c_str()));
                ImGui::TableNextColumn();
                if (entry.is_error) {
                    ImGui::TextColored(red, "%s", entry.message.c_str());
                } else {
                    ImGui::TextUnformatted(entry.message.c_str());
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();

        const int pages = std::max(1, (total_ + kPageSize - 1) / kPageSize);
        if (ImGui::Button(loc.text("Back")) && page_ > 0) {
            --page_;
            dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::Text(loc.text("Page %d of %d"), page_ + 1, pages);
        ImGui::SameLine();
        if (ImGui::Button(loc.text("Next")) && page_ + 1 < pages) {
            ++page_;
            dirty_ = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled(loc.text("%d per page"), kPageSize);
        ImGui::SameLine();
        if (ImGui::Button(loc.text("Close"))) {
            is_open = false;
        }
    }
    ImGui::End();

    if (!is_open) {
        open = false;
    }
    was_open_ = open;
}
