// snip — платформенные настройки и утилиты.
// Все проверки ОС (#if) собраны в Platform.cpp; остальной код о платформах не знает.

#pragma once

#include <string>
#include <vector>

// Подавляем предупреждения об устаревшем OpenGL на macOS; на других платформах макрос безвреден.
#define GL_SILENCE_DEPRECATION

namespace platform {

// --- Настройки приложения ---
inline constexpr int kWindowWidth = 900;
inline constexpr int kWindowHeight = 600;
inline constexpr const char* kWindowTitle = "snip — snippet manager";

// --- Платформенные утилиты ---
void applyWindowHints();
const char* glslVersion();
const std::vector<const char*>& fontPaths();
std::string defaultDbPath();
float primaryContentScale();

// Атомарно заменяет target файлом source. Пути задаются в UTF-8.
// При ошибке возвращает false и заполняет error.
bool replaceFileAtomically(const std::string& source, const std::string& target, std::string& error);

} // namespace platform
