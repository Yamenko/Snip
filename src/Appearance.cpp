// snip — внешний вид: цвета, размер шрифта, загрузка шрифта.

#include "Appearance.h"

#include "Platform.h"
#include "Text.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

namespace appearance {
namespace {

float byteToFloat(int value) {
    return static_cast<float>(std::clamp(value, 0, 255)) / 255.0f;
}

std::string colorToSetting(const float color[3]) {
    const auto toByte = [](float v) {
        return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return std::to_string(toByte(color[0])) + "," + std::to_string(toByte(color[1])) + "," +
           std::to_string(toByte(color[2]));
}

void loadColor(SnippetStore& store, const char* key, float color[3]) {
    int r = 0, g = 0, b = 0;
    if (std::sscanf(store.getSetting(key, "").c_str(), "%d,%d,%d", &r, &g, &b) == 3) {
        color[0] = byteToFloat(r);
        color[1] = byteToFloat(g);
        color[2] = byteToFloat(b);
    }
}

} // namespace

Settings load(SnippetStore& store) {
    Settings s;
    loadColor(store, "ui_bg", s.bg);
    loadColor(store, "ui_text", s.text);
    int fontSize = s.fontSize;
    if (strutil::parseInt(store.getSetting("ui_font_size", ""), fontSize)) {
        s.fontSize = std::clamp(fontSize, 12, 40);
    }
    return s;
}

bool save(SnippetStore& store, const Settings& s) {
    const std::string bg = colorToSetting(s.bg);
    const std::string text = colorToSetting(s.text);
    const std::string font_size = std::to_string(s.fontSize);
    const bool saved = store.runInTransaction([&]() -> bool {
        return store.setSetting("ui_bg", bg) &&
               store.setSetting("ui_text", text) &&
               store.setSetting("ui_font_size", font_size);
    });
    if (!saved) {
        return false;
    }
    store.addLog("settings", "Сохранены настройки внешнего вида: фон=" + bg + ", текст=" + text +
                                 ", шрифт=" + font_size + " px");
    return true;
}

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1.0f);
}

void apply(const Settings& a) {
    ImGuiStyle& st = ImGui::GetStyle();
    st.FontSizeBase = static_cast<float>(a.fontSize); // применится со следующего кадра

    const ImVec4 bg(a.bg[0], a.bg[1], a.bg[2], 1.0f);
    const ImVec4 fg(a.text[0], a.text[1], a.text[2], 1.0f);
    st.Colors[ImGuiCol_Text] = fg;
    st.Colors[ImGuiCol_TextDisabled] = mix(fg, bg, 0.45f);
    st.Colors[ImGuiCol_WindowBg] = bg;
    st.Colors[ImGuiCol_PopupBg] = bg;
    st.Colors[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    st.Colors[ImGuiCol_FrameBg] = mix(bg, fg, 0.10f);
    st.Colors[ImGuiCol_FrameBgHovered] = mix(bg, fg, 0.16f);
    st.Colors[ImGuiCol_FrameBgActive] = mix(bg, fg, 0.22f);
    st.Colors[ImGuiCol_Button] = mix(bg, fg, 0.16f);
    st.Colors[ImGuiCol_ButtonHovered] = mix(bg, fg, 0.26f);
    st.Colors[ImGuiCol_ButtonActive] = mix(bg, fg, 0.34f);
    st.Colors[ImGuiCol_Header] = mix(bg, fg, 0.18f);
    st.Colors[ImGuiCol_HeaderHovered] = mix(bg, fg, 0.26f);
    st.Colors[ImGuiCol_HeaderActive] = mix(bg, fg, 0.32f);
    st.Colors[ImGuiCol_Border] = mix(bg, fg, 0.28f);
    st.Colors[ImGuiCol_Separator] = mix(bg, fg, 0.28f);
    st.Colors[ImGuiCol_CheckMark] = fg;
    st.Colors[ImGuiCol_SliderGrab] = mix(bg, fg, 0.45f);
    st.Colors[ImGuiCol_SliderGrabActive] = fg;
}

void loadFont(ImGuiIO& io) {
    for (const std::string& path : platform::fontPaths()) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) &&
            io.Fonts->AddFontFromFileTTF(path.c_str()) != nullptr) {
            return;
        }
    }
    io.Fonts->AddFontDefault();
}

} // namespace appearance
