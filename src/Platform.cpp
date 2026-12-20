// snip — платформенные настройки окна, OpenGL и шрифтов.
// Файловые утилиты с UTF-8 и атомарной заменой — в FileSystem.cpp.

#include "Platform.h"

#include <GLFW/glfw3.h>

namespace {

#if defined(__APPLE__)
constexpr bool kApple = true;
#else
constexpr bool kApple = false;
#endif

} // namespace

namespace platform {

void applyWindowHints() {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    if constexpr (kApple) {
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    }
}

const char* glslVersion() {
    return kApple ? "#version 150" : "#version 130";
}

const std::vector<const char*>& fontPaths() {
    static const std::vector<const char*> kPaths = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
    };
    return kPaths;
}

float primaryContentScale() {
    float sx = 1.0f;
    float sy = 1.0f;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (monitor != nullptr) {
        glfwGetMonitorContentScale(monitor, &sx, &sy);
    }
    return sx > 0.0f ? sx : 1.0f;
}

} // namespace platform
