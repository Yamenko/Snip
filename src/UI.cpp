// snip — главный UI: меню, вкладки-закладки, поиск, блоки сниппетов (drag-and-drop),
// inline-добавление, окна редактирования/удаления/закладок/настроек.
// Окна — обычные перемещаемые окна ImGui (с multi-viewport их можно выносить
// за пределы главного окна); закрываются крестиком, кнопкой или Esc.

#include "UI.h"

#include "Appearance.h"
#include "LogsWindow.h"
#include "Transfer.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

// Тип payload для drag-and-drop сниппетов (перетаскивание меняет порядок).
constexpr const char* kSnippetDragType = "SNIP_SNIPPET";

// --- Состояние UI между кадрами ---------------------------------------------------

struct State {
    std::array<char, 256> search{};
    bool search_open = false;
    bool focus_search = false;
    bool dirty = true;                 // нужно перечитать список сниппетов
    std::vector<Snippet> list;

    std::vector<Bookmark> bookmarks;
    bool bookmarks_dirty = true;
    int active_bookmark = 0;

    std::array<char, 512> new_text{};  // inline-строка нового сниппета
    bool focus_new = false;

    bool edit_open = false;            // окно редактирования сниппета
    int edit_id = 0;
    std::array<char, 256> title{};
    std::array<char, 4096> body{};
    std::array<char, 512> tags{};
    std::string form_error;

    bool delete_open = false;          // подтверждение удаления сниппета
    int delete_id = 0;
    std::string delete_title;

    bool bookmark_form_open = false;   // добавление/переименование закладки
    int bookmark_mode = 1;             // 1 — добавить, 2 — переименовать
    int bookmark_edit_id = 0;
    std::array<char, 128> bookmark_name{};
    std::string bookmark_error;

    bool delete_bookmark_open = false;
    int delete_bookmark_id = 0;
    std::string delete_bookmark_name;

    bool appearance_loaded = false;
    bool appearance_dirty = false;
    bool settings_open = false;
    appearance::Settings look;

    bool logs_open = false;

    // Окно экспорта/импорта JSON.
    bool transfer_open = false;
    int transfer_mode = 1;           // 1 — экспорт, 2 — импорт
    std::array<char, 1024> transfer_path{};
    std::string transfer_result;
    bool transfer_error = false;
};

State& state() {
    static State s;
    return s;
}

// Закрытие окна по Esc: срабатывает только для окна, находящегося в фокусе.
bool escapePressed() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           ImGui::IsKeyPressed(ImGuiKey_Escape);
}

template <std::size_t N>
void copyTo(std::array<char, N>& dst, const std::string& src) {
    std::snprintf(dst.data(), dst.size(), "%s", src.c_str());
}

std::string trim(const std::string& text) {
    const auto begin = text.find_first_not_of(" \t\n\r\f\v");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = text.find_last_not_of(" \t\n\r\f\v");
    return text.substr(begin, end - begin + 1);
}

void openEditForm(const Snippet& snippet) {
    State& s = state();
    s.edit_id = snippet.id;
    s.form_error.clear();
    copyTo(s.title, snippet.title);
    copyTo(s.body, snippet.body);

    std::string joined;
    for (std::size_t i = 0; i < snippet.tags.size(); ++i) {
        if (i > 0) {
            joined += ", ";
        }
        joined += snippet.tags[i];
    }
    copyTo(s.tags, joined);
    s.edit_open = true;
}

void openBookmarkForm(int mode, int id, const std::string& name) {
    State& s = state();
    s.bookmark_mode = mode;
    s.bookmark_edit_id = id;
    copyTo(s.bookmark_name, name);
    s.bookmark_error.clear();
    s.bookmark_form_open = true;
}

// Открывает окно экспорта (mode=1) или импорта (mode=2) JSON. По умолчанию путь —
// snip-snippets.json в текущем каталоге (его можно изменить в поле).
void openTransferForm(int mode) {
    State& s = state();
    s.transfer_mode = mode;
    s.transfer_result.clear();
    s.transfer_error = false;
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    const std::filesystem::path file("snip-snippets.json");
    const std::string path = ec ? file.string() : (cwd / file).string();
    copyTo(s.transfer_path, path);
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

// Копирование сниппета в буфер с записью события (или ошибки) в журнал.
void copySnippetToClipboard(SnippetStore& store, const Snippet& snippet) {
    ImGui::SetClipboardText(snippet.body.c_str());
    if (store.incrementUse(snippet.id)) {
        store.addLog("copy", "Скопировано в буфер: «" + snippet.title + "»");
    } else {
        const std::string error = store.lastError();
        store.addLog("copy", "Ошибка копирования «" + snippet.title + "»: " + error, true);
    }
}

} // namespace

void drawUI(SnippetStore& store, bool& quit) {
    State& s = state();
    const ImVec4 red(1.0f, 0.45f, 0.45f, 1.0f);

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::Begin("snip", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar);

    if (!store.isOpen()) {
        ImGui::TextColored(red, "Не удалось открыть БД: %s", store.lastError().c_str());
        ImGui::End();
        return;
    }

    if (!s.appearance_loaded) {
        s.look = appearance::load(store);
        appearance::apply(s.look);
        s.appearance_loaded = true;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 bg = style.Colors[ImGuiCol_WindowBg];
    const ImVec4 fg = style.Colors[ImGuiCol_Text];

    // --- Меню приложения; «О программе» всегда последним пунктом бара ---
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("Файл")) {
            if (ImGui::MenuItem("Новый сниппет")) {
                s.focus_new = true; // фокус на inline-строку добавления
            }
            if (ImGui::MenuItem("Новая закладка...")) {
                openBookmarkForm(1, 0, "");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Экспорт в JSON...")) {
                openTransferForm(1);
            }
            if (ImGui::MenuItem("Импорт из JSON...")) {
                openTransferForm(2);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Выход")) {
                if (s.appearance_dirty) {
                    appearance::save(store, s.look);
                    s.appearance_dirty = false;
                }
                quit = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Настройки")) {
            if (ImGui::MenuItem("Внешний вид...")) {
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
        if (ImGui::Button("Поиск")) {
            s.search_open = !s.search_open;
            if (s.search_open) {
                s.focus_search = true;
            } else {
                s.search[0] = '\0';
                s.dirty = true;
                s.focus_search = false;
            }
        }
        if (s.search_open) {
            ImGui::PopStyleColor(3);
        }
        ImGui::SameLine();
        if (ImGui::BeginMenu("О программе")) {
            ImGui::TextDisabled("snip 0.1.0");
            ImGui::Separator();
            if (ImGui::MenuItem("Логи...")) {
                s.logs_open = true;
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    // --- Закладки: загрузка и выбор активной ---
    if (s.bookmarks_dirty) {
        s.bookmarks = store.getBookmarks();
        s.bookmarks_dirty = false;
        const bool found = std::any_of(s.bookmarks.begin(), s.bookmarks.end(),
                                       [&](const Bookmark& b) { return b.id == s.active_bookmark; });
        if (!found) {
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
            s.dirty = true;
        }
        ImGui::PopStyleColor(3);
        if (ImGui::BeginPopupContextItem("##tabctx")) {
            if (ImGui::MenuItem("Переименовать")) {
                openBookmarkForm(2, b.id, b.name);
            }
            if (ImGui::MenuItem("Удалить")) {
                s.delete_bookmark_id = b.id;
                s.delete_bookmark_name = b.name;
                s.delete_bookmark_open = true;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::PopID();
    }
    if (ImGui::Button("+")) {
        openBookmarkForm(1, 0, "");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Новая закладка");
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
        if (ImGui::InputTextWithHint("##search", "Поиск по названию и команде...",
                                     s.search.data(), s.search.size())) {
            s.dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("×", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
            s.search_open = false;
            s.search[0] = '\0';
            s.dirty = true;
        }
    }

    // Перечитываем список только когда он изменился (закладка, поиск, CRUD, копирование).
    if (s.dirty) {
        s.list = store.getBookmarkSnippets(s.active_bookmark, s.search.data());
        s.dirty = false;
        const std::string error = store.lastError();
        if (!error.empty()) {
            store.addLog("list", "Ошибка чтения списка сниппетов: " + error, true);
        }
    }

    // --- Список блоков активной закладки (снизу остаётся место под новую строку) ---
    const float reserve = ImGui::GetFrameHeight() + style.ItemSpacing.y;
    ImGui::BeginChild("##list", ImVec2(0.0f, std::max(1.0f, ImGui::GetContentRegionAvail().y - reserve)));
    if (s.list.empty()) {
        ImGui::TextDisabled("%s", s.search[0] != '\0'
                                      ? "Ничего не найдено."
                                      : "В этой закладке пока нет сниппетов — введите строку ниже.");
    }

    const float pad_x = style.FramePadding.x * 1.5f;
    const float pad_y = style.FramePadding.y;
    const float line_h = ImGui::GetTextLineHeight();
    const float gap = style.ItemSpacing.y * 0.3f;
    const float spacing = style.ItemSpacing.x;
    const ImU32 col_text = ImGui::GetColorU32(fg);
    const ImU32 col_dim = ImGui::GetColorU32(appearance::mix(fg, bg, 0.35f));

    // Перетаскивание меняет ручной порядок; при активном поиске оно отключено.
    const bool can_drag = s.search[0] == '\0';
    for (std::size_t i = 0; i < s.list.size(); ++i) {
        const Snippet sn = s.list[i]; // копия: при drop список будет изменён
        ImGui::PushID(sn.id);

        const bool single_line = sn.title == sn.body;
        const float block_h = pad_y * 2.0f + (single_line ? line_h : line_h * 2.0f + gap);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);

        const bool pressed = ImGui::InvisibleButton("##block", ImVec2(width, block_h));
        const bool hovered = ImGui::IsItemHovered();
        if (pressed) {
            copySnippetToClipboard(store, sn); // левый клик копирует команду
            s.dirty = true;                    // use_count изменился
        }

        // Правый клик — редактирование/удаление.
        if (ImGui::BeginPopupContextItem("##context")) {
            if (ImGui::MenuItem("Редактировать")) {
                openEditForm(sn);
            }
            if (ImGui::MenuItem("Удалить")) {
                s.delete_id = sn.id;
                s.delete_title = sn.title;
                s.delete_open = true;
            }
            ImGui::EndPopup();
        }

        // Drag-and-drop: источник и цель — блок; линия показывает, куда упадёт.
        float indicator_y = -1.0f;
        bool dropped_here = false;
        if (can_drag) {
            if (ImGui::BeginDragDropSource()) {
                const int source_index = static_cast<int>(i);
                ImGui::SetDragDropPayload(kSnippetDragType, &source_index, sizeof(source_index));
                ImGui::TextUnformatted(sn.title.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                const ImGuiPayload* payload = ImGui::GetDragDropPayload();
                if (payload != nullptr && payload->IsDataType(kSnippetDragType)) {
                    const bool after = ImGui::GetIO().MousePos.y > pos.y + block_h * 0.5f;
                    indicator_y = after ? pos.y + block_h - 1.0f : pos.y + 1.0f;
                }
                if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload(kSnippetDragType)) {
                    const int source_index = *static_cast<const int*>(accepted->Data);
                    int target_index = static_cast<int>(i);
                    if (ImGui::GetIO().MousePos.y > pos.y + block_h * 0.5f) {
                        ++target_index;
                    }
                    if (source_index < target_index) {
                        --target_index;
                    }
                    if (source_index != target_index && source_index >= 0 &&
                        source_index < static_cast<int>(s.list.size())) {
                        Snippet moved = std::move(s.list[static_cast<std::size_t>(source_index)]);
                        s.list.erase(s.list.begin() + source_index);
                        s.list.insert(s.list.begin() + target_index, std::move(moved));
                        std::vector<int> ids;
                        ids.reserve(s.list.size());
                        for (const Snippet& item : s.list) {
                            ids.push_back(item.id);
                        }
                        if (store.reorderBookmark(s.active_bookmark, ids)) {
                            store.addLog("reorder", "Изменён порядок сниппетов в закладке «" +
                                                        std::string(activeBookmarkName(s)) + "»");
                        } else {
                            const std::string error = store.lastError();
                            store.addLog("reorder", "Не удалось сохранить порядок сниппетов: " + error, true);
                        }
                        dropped_here = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 end(pos.x + width, pos.y + block_h);
        dl->AddRectFilled(pos, end,
                          ImGui::GetColorU32(appearance::mix(bg, fg, hovered ? 0.16f : 0.07f)),
                          style.FrameRounding);
        dl->AddRect(pos, end,
                    ImGui::GetColorU32(appearance::mix(bg, fg, hovered ? 0.40f : 0.18f)),
                    style.FrameRounding);

        const std::string meta = snippetMeta(sn);
        const float meta_x = pos.x + width - pad_x - ImGui::CalcTextSize(meta.c_str()).x;
        if (!meta.empty() && meta_x > pos.x + pad_x) {
            dl->AddText(ImVec2(meta_x, pos.y + pad_y), col_dim, meta.c_str());
        }
        const float clip_right = std::max(pos.x + pad_x + 1.0f,
                                          meta.empty() ? pos.x + width - pad_x : meta_x - spacing);
        dl->PushClipRect(ImVec2(pos.x + pad_x, pos.y), ImVec2(clip_right, pos.y + block_h), true);
        if (single_line) {
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), col_text, sn.body.c_str());
        } else {
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y), col_text, sn.title.c_str());
            const std::string preview = sn.body.substr(0, sn.body.find('\n'));
            dl->AddText(ImVec2(pos.x + pad_x, pos.y + pad_y + line_h + gap), col_dim, preview.c_str());
        }
        dl->PopClipRect();

        if (indicator_y >= 0.0f) {
            dl->AddLine(ImVec2(pos.x, indicator_y), ImVec2(end.x, indicator_y),
                        ImGui::GetColorU32(fg), 2.0f);
        }

        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("%s", sn.body.c_str());
        }
        ImGui::PopID();
        if (dropped_here) {
            break; // список изменился — остаток перерисуется в следующем кадре
        }
    }
    ImGui::EndChild();

    // --- Inline-добавление: строка, Enter превращает её в блок-сниппет ---
    if (s.focus_new) {
        ImGui::SetKeyboardFocusHere();
        s.focus_new = false;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##new_snippet", "Новый сниппет: название или команда, Enter — добавить",
                                 s.new_text.data(), s.new_text.size(),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        const std::string text = trim(s.new_text.data());
        if (!text.empty()) {
            const std::string bookmark_name = activeBookmarkName(s);
            if (store.add(text, text, {}, s.active_bookmark) > 0) {
                s.new_text.fill(0);
                s.search[0] = '\0';
                s.dirty = true;
                store.addLog("add", "Добавлен сниппет «" + text + "» в закладку «" + bookmark_name + "»");
            } else {
                const std::string error = store.lastError();
                store.addLog("add", "Не удалось добавить сниппет «" + text + "»: " + error, true);
            }
        }
        s.focus_new = true; // можно сразу вводить следующую строку
    }

    // Esc в главном окне закрывает строку поиска (если она открыта).
    if (s.search_open && escapePressed()) {
        s.search_open = false;
        s.search[0] = '\0';
        s.dirty = true;
    }

    // --- Окно редактирования сниппета ---
    if (s.edit_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 28.0f, ImGui::GetFontSize() * 22.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin("Редактирование сниппета##edit", &open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::InputText("Название", s.title.data(), s.title.size());
            ImGui::InputTextMultiline("Команда", s.body.data(), s.body.size(),
                                      ImVec2(-FLT_MIN, ImGui::GetTextLineHeightWithSpacing() * 6.0f));
            ImGui::InputTextWithHint("Теги", "через запятую: linux, git", s.tags.data(), s.tags.size());
            if (!s.form_error.empty()) {
                ImGui::TextColored(red, "%s", s.form_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button("Сохранить")) {
                const std::string new_title = s.title.data();
                if (store.update(s.edit_id, s.title.data(), s.body.data(), parseTags(s.tags.data()))) {
                    store.addLog("update", "Изменён сниппет «" + new_title + "» (#" +
                                               std::to_string(s.edit_id) + ")");
                    s.dirty = true;
                    open = false;
                } else {
                    s.form_error = store.lastError();
                    store.addLog("update", "Не удалось изменить сниппет #" + std::to_string(s.edit_id) +
                                               ": " + s.form_error, true);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Отмена")) {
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
        if (ImGui::Begin("Удалить сниппет?##delete_snippet", &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::Text("Удалить сниппет «%s» (#%d)?\nЭто действие нельзя отменить.",
                        s.delete_title.c_str(), s.delete_id);
            ImGui::Spacing();
            if (ImGui::Button("Удалить")) {
                const int id = s.delete_id;
                const std::string title = s.delete_title;
                if (store.remove(id)) {
                    store.addLog("delete", "Удалён сниппет «" + title + "» (#" + std::to_string(id) + ")");
                    s.dirty = true;
                } else {
                    const std::string error = store.lastError();
                    store.addLog("delete", "Не удалось удалить сниппет «" + title + "» (#" +
                                               std::to_string(id) + "): " + error, true);
                }
                open = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Отмена")) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.delete_open = false;
            s.delete_id = 0;
            s.delete_title.clear();
        }
    }

    // --- Окно добавления/переименования закладки ---
    if (s.bookmark_form_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true;
        if (ImGui::Begin("Закладка##bookmark", &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(s.bookmark_mode == 1 ? "Новая закладка" : "Переименовать закладку");
            ImGui::Separator();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
            ImGui::InputText("Название", s.bookmark_name.data(), s.bookmark_name.size());
            if (!s.bookmark_error.empty()) {
                ImGui::TextColored(red, "%s", s.bookmark_error.c_str());
            }
            ImGui::Spacing();
            if (ImGui::Button("Сохранить")) {
                const std::string name = s.bookmark_name.data();
                bool ok = false;
                if (s.bookmark_mode == 1) {
                    const int new_id = store.addBookmark(name);
                    ok = new_id > 0;
                    if (ok) {
                        s.active_bookmark = new_id; // сразу переключаемся на новую закладку
                        s.dirty = true;
                        store.addLog("bookmark", "Создана закладка «" + name + "» (#" +
                                                     std::to_string(new_id) + ")");
                    } else {
                        s.bookmark_error = store.lastError();
                        store.addLog("bookmark", "Не удалось создать закладку «" + name + "»: " +
                                                     s.bookmark_error, true);
                    }
                } else {
                    ok = store.renameBookmark(s.bookmark_edit_id, name);
                    if (ok) {
                        store.addLog("bookmark", "Закладка #" + std::to_string(s.bookmark_edit_id) +
                                                     " переименована в «" + name + "»");
                    } else {
                        s.bookmark_error = store.lastError();
                        store.addLog("bookmark", "Не удалось переименовать закладку #" +
                                                     std::to_string(s.bookmark_edit_id) + " в «" + name +
                                                     "»: " + s.bookmark_error, true);
                    }
                }
                if (ok) {
                    s.bookmarks_dirty = true;
                    open = false;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Отмена")) {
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
        if (ImGui::Begin("Удалить закладку?##delete_bookmark", &open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::Text("Удалить закладку «%s»?\nЕё сниппеты будут перенесены в другую закладку.",
                        s.delete_bookmark_name.c_str());
            ImGui::Spacing();
            if (ImGui::Button("Удалить")) {
                const int id = s.delete_bookmark_id;
                const std::string name = s.delete_bookmark_name;
                if (store.removeBookmark(id)) {
                    store.addLog("bookmark", "Удалена закладка «" + name + "» (#" +
                                                 std::to_string(id) + "), сниппеты перенесены");
                    s.bookmarks_dirty = true;
                    s.dirty = true;
                } else {
                    const std::string error = store.lastError();
                    store.addLog("bookmark", "Не удалось удалить закладку «" + name + "»: " + error, true);
                }
                open = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Отмена")) {
                open = false;
            }
        }
        ImGui::End();
        if (!open) {
            s.delete_bookmark_open = false;
            s.delete_bookmark_id = 0;
            s.delete_bookmark_name.clear();
        }
    }

    // --- Окно настроек внешнего вида ---
    if (s.settings_open) {
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 24.0f, ImGui::GetFontSize() * 12.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin("Настройки##settings", &open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted("Внешний вид");
            ImGui::Separator();
            bool changed = false;
            changed |= ImGui::ColorEdit3("Цвет фона", s.look.bg);
            changed |= ImGui::ColorEdit3("Цвет шрифта", s.look.text);
            changed |= ImGui::SliderInt("Размер шрифта", &s.look.fontSize, 12, 40, "%d px");
            ImGui::Spacing();
            if (ImGui::Button("Сбросить")) {
                s.look = appearance::Settings{};
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Закрыть")) {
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
                appearance::save(store, s.look);
                s.appearance_dirty = false;
            }
            s.settings_open = false;
        }
    }
    // Сохраняем настройки, когда пользователь отпустил виджет (не на каждом кадре перетаскивания).
    if (s.appearance_dirty && !ImGui::IsAnyItemActive()) {
        appearance::save(store, s.look);
        s.appearance_dirty = false;
    }

    // --- Окно экспорта/импорта JSON (Файл → Экспорт/Импорт) ---
    if (s.transfer_open) {
        const bool is_export = s.transfer_mode == 1;
        const ImVec4 green(0.45f, 0.85f, 0.50f, 1.0f);
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 32.0f, ImGui::GetFontSize() * 11.0f),
                                 ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin(is_export ? "Экспорт сниппетов##transfer" : "Импорт сниппетов##transfer",
                         &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (escapePressed()) {
                open = false;
            }
            ImGui::TextUnformatted(is_export ? "Файл JSON для экспорта:"
                                             : "Файл JSON для импорта:");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##transfer_path", s.transfer_path.data(), s.transfer_path.size());
            ImGui::Spacing();

            if (ImGui::Button(is_export ? "Экспортировать" : "Импортировать")) {
                const std::string path = trim(s.transfer_path.data());
                if (path.empty()) {
                    s.transfer_result = "Укажите путь к файлу";
                    s.transfer_error = true;
                } else if (is_export) {
                    const transfer::ExportResult result = transfer::exportJson(store, path);
                    if (result.ok) {
                        s.transfer_result = "Экспортировано сниппетов: " +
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
                        s.transfer_result = "Добавлено сниппетов: " + std::to_string(result.added) +
                                            "\nПропущено (уже есть/некорректные): " +
                                            std::to_string(result.skipped) +
                                            "\nСоздано закладок: " +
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
            if (ImGui::Button("Закрыть")) {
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
    drawLogsWindow(store, s.logs_open);

    ImGui::End();
}
