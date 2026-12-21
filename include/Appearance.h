// snip — внешний вид: цвета, размер шрифта, загрузка шрифта.

#pragma once

#include "SnippetStore.h"

#include "imgui.h"

namespace appearance {

struct Settings {
    float bg[3] = {0.10f, 0.10f, 0.12f};
    float text[3] = {0.92f, 0.92f, 0.92f};
    int fontSize = 20;
};

// Загрузка/сохранение в settings (ui_bg, ui_text, ui_font_size).
Settings load(SnippetStore& store);
// Атомарно сохраняет все три настройки. false — ни одна настройка не изменена.
bool save(SnippetStore& store, const Settings& settings);

// Применяет цвета и размер шрифта к текущему ImGuiStyle.
void apply(const Settings& settings);

// Подключает системный TTF с кириллицей (или встроенный шрифт, если TTF не найден).
void loadFont(ImGuiIO& io);

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t);

} // namespace appearance
