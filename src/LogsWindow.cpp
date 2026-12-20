// snip — окно журнала событий (таблица logs): фильтр ошибок и страницы по 25 записей.

#include "LogsWindow.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace {

constexpr int kPageSize = 25;

struct LogsState {
    bool was_open = false;
    bool dirty = true;
    bool errors_only = false;
    int page = 0;
    int total = 0;
    std::string error;
    std::vector<LogEntry> rows;
};

LogsState& state() {
    static LogsState s;
    return s;
}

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

void drawLogsWindow(SnippetStore& store, bool& open) {
    LogsState& s = state();
    if (!open) {
        s.was_open = false;
        return;
    }
    if (!s.was_open) {
        s.page = 0; // при открытии показываем первую (самую свежую) страницу
        s.dirty = true;
    }

    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 fg = style.Colors[ImGuiCol_Text];
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.86f, viewport->WorkSize.y * 0.82f),
                             ImGuiCond_Appearing);

    bool is_open = true;
    if (ImGui::Begin("Логи##logs", &is_open,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        if (escapePressed()) {
            is_open = false;
        }

        if (s.dirty) {
            s.total = store.countLogs(s.errors_only);
            const int pages = std::max(1, (s.total + kPageSize - 1) / kPageSize);
            s.page = std::clamp(s.page, 0, pages - 1);
            s.rows = store.getLogs(s.page * kPageSize, kPageSize, s.errors_only);
            s.dirty = false;
            s.error = store.lastError();
        }

        // Фильтр и обновление.
        if (ImGui::Checkbox("Только ошибки", &s.errors_only)) {
            s.page = 0;
            s.dirty = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Записей: %d", s.total);
        ImGui::SameLine();
        if (ImGui::Button("Обновить")) {
            s.dirty = true;
        }
        ImGui::Separator();

        if (!s.error.empty()) {
            ImGui::TextColored(red, "Ошибка чтения журнала: %s", s.error.c_str());
        }

        // Прокручиваемая область таблицы; внизу всегда видна навигация по страницам.
        const float footer_h = ImGui::GetFrameHeight() + style.ItemSpacing.y;
        ImGui::BeginChild("##loglist",
                          ImVec2(0.0f, std::max(1.0f, ImGui::GetContentRegionAvail().y - footer_h)));
        if (s.rows.empty()) {
            ImGui::TextDisabled("%s", s.errors_only ? "Ошибок нет." : "Логов пока нет.");
        } else if (ImGui::BeginTable("##logtable", 4,
                                     ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                                         ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn("Время", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 11.5f);
            ImGui::TableSetupColumn("Уровень", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 4.5f);
            ImGui::TableSetupColumn("Действие", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::GetFontSize() * 7.0f);
            ImGui::TableSetupColumn("Сообщение", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const LogEntry& entry : s.rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(formatTime(entry.created_at).c_str());
                ImGui::TableNextColumn();
                ImGui::TextColored(entry.is_error ? red : fg, "%s", entry.level.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.action.c_str());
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

        const int pages = std::max(1, (s.total + kPageSize - 1) / kPageSize);
        if (ImGui::Button("Назад") && s.page > 0) {
            --s.page;
            s.dirty = true;
        }
        ImGui::SameLine();
        ImGui::Text("Стр. %d из %d", s.page + 1, pages);
        ImGui::SameLine();
        if (ImGui::Button("Вперёд") && s.page + 1 < pages) {
            ++s.page;
            s.dirty = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("по %d записей", kPageSize);
        ImGui::SameLine();
        if (ImGui::Button("Закрыть")) {
            is_open = false;
        }
    }
    ImGui::End();

    if (!is_open) {
        open = false;
    }
    s.was_open = open;
}
