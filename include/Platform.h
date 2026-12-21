// snip — платформенные настройки OpenGL и шрифтов.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace platform {

const char* glslVersion();
const std::vector<std::string>& fontPaths();
// Каталог, в котором находится исполняемый файл приложения.
std::filesystem::path executableDirectory();
// Показывает фатальную ошибку: MessageBox на Windows, stderr на остальных ОС.
void showFatalError(const std::string& message);

} // namespace platform
