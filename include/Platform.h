// snip — платформенные настройки OpenGL и шрифтов.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

// Подавляем предупреждения об устаревшем OpenGL на macOS; на других платформах макрос безвреден.
#define GL_SILENCE_DEPRECATION

namespace platform {

const char* glslVersion();
const std::vector<std::string>& fontPaths();
// Каталог, в котором находится исполняемый файл приложения.
std::filesystem::path executableDirectory();

} // namespace platform
