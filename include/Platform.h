// snip — платформенные настройки OpenGL и шрифтов.

#pragma once

#include <vector>

// Подавляем предупреждения об устаревшем OpenGL на macOS; на других платформах макрос безвреден.
#define GL_SILENCE_DEPRECATION

namespace platform {

const char* glslVersion();
const std::vector<const char*>& fontPaths();

} // namespace platform
