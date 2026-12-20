// snip — платформенные настройки OpenGL и шрифтов.

#include "Platform.h"

namespace {

#if defined(__APPLE__)
constexpr bool kApple = true;
#else
constexpr bool kApple = false;
#endif

} // namespace

namespace platform {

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

} // namespace platform
