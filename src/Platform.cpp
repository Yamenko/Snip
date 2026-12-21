// snip — платформенные настройки OpenGL и шрифтов.

#include "Platform.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#if defined(SNIP_HAVE_FONTCONFIG)
#include <fontconfig/fontconfig.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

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

const std::vector<std::string>& fontPaths() {
    static const std::vector<std::string> kPaths = [] {
        std::vector<std::string> paths;
        auto append = [&paths](const std::string& path) {
            if (!path.empty() &&
                std::find(paths.begin(), paths.end(), path) == paths.end()) {
                paths.push_back(path);
            }
        };

#if defined(SNIP_HAVE_FONTCONFIG)
        if (FcInit() != 0) {
            for (const char* family : {"DejaVu Sans", "Liberation Sans", "Noto Sans", "sans"}) {
                FcPattern* pattern =
                    FcNameParse(reinterpret_cast<const FcChar8*>(family));
                if (pattern == nullptr) {
                    continue;
                }
                FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
                FcDefaultSubstitute(pattern);
                FcPattern* match = FcFontMatch(nullptr, pattern, nullptr);
                if (match != nullptr) {
                    FcChar8* file = nullptr;
                    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch &&
                        file != nullptr) {
                        append(reinterpret_cast<const char*>(file));
                    }
                    FcPatternDestroy(match);
                }
                FcPatternDestroy(pattern);
            }
        }
#endif

        // Fallback для систем без Fontconfig и нестандартных каталогов.
        for (const char* path : {
                 "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                 "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                 "/usr/share/fonts/TTF/DejaVuSans.ttf",
                 "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                 "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
                 "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                 "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
                 "C:/Windows/Fonts/segoeui.ttf",
                 "/System/Library/Fonts/Supplemental/Arial.ttf",
             }) {
            append(path);
        }
        return paths;
    }();
    return kPaths;
}

void showFatalError(const std::string& message) {
#if defined(_WIN32)
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, message.c_str(), -1, nullptr, 0);
    std::wstring wide(size > 0 ? static_cast<std::size_t>(size) : 0, L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1,
                            wide.data(), size);
    }
    MessageBoxW(nullptr, wide.c_str(), L"snip", MB_OK | MB_ICONERROR);
#else
    std::fprintf(stderr, "%s\n", message.c_str());
#endif
}

std::filesystem::path executableDirectory() {
#if defined(_WIN32)
    std::wstring buffer(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size);
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path canonical =
        std::filesystem::weakly_canonical(std::filesystem::path(buffer.data()), ec);
    return (ec ? std::filesystem::path(buffer.data()) : canonical).parent_path();
#else
    std::vector<char> buffer(4096);
    for (;;) {
        const ssize_t length = readlink("/proc/self/exe", buffer.data(), buffer.size());
        if (length < 0) {
            return {};
        }
        if (static_cast<std::size_t>(length) < buffer.size()) {
            return std::filesystem::path(std::string(buffer.data(), static_cast<std::size_t>(length)))
                .parent_path();
        }
        buffer.resize(buffer.size() * 2);
    }
#endif
}

} // namespace platform
