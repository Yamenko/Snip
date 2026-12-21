// snip — файловые утилиты: UTF-8 пути данных и атомарная замена файла.

#include "FileSystem.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace file {
namespace {

void createPrivateDirectory(const std::filesystem::path& directory) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        return; // основную ошибку создания/открытия сообщит SnippetStore::init
    }
    std::string ignored;
    restrictToOwner(directory.u8string(), true, ignored);
}

} // namespace

std::string defaultDatabasePath() {
    namespace fs = std::filesystem;
#if defined(_WIN32)
    // SQLite и интерфейс работают с UTF-8, а среда Windows — с UTF-16.
    const wchar_t* base = _wgetenv(L"LOCALAPPDATA");
    if (base == nullptr || *base == L'\0') {
        base = _wgetenv(L"APPDATA");
    }
    if (base == nullptr || *base == L'\0') {
        return "snippets.db";
    }
    const fs::path directory = fs::path(base) / L"snip";
    createPrivateDirectory(directory);
    return (directory / L"snippets.db").u8string();
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg != nullptr && *xdg != '\0') {
        const fs::path directory = fs::path(xdg) / "snip";
        createPrivateDirectory(directory);
        return (directory / "snippets.db").u8string();
    }
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
        return "snippets.db";
    }
    const fs::path directory = fs::path(home) / ".local" / "share" / "snip";
    createPrivateDirectory(directory);
    return (directory / "snippets.db").u8string();
#endif
}

bool restrictToOwner(const std::string& path, bool directory, std::string& error) {
#if defined(_WIN32)
    (void)path;
    (void)directory;
    error.clear();
    return true;
#else
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::perms permissions = directory
                                      ? (fs::perms::owner_all)
                                      : (fs::perms::owner_read | fs::perms::owner_write);
    fs::permissions(fs::u8path(path), permissions, fs::perm_options::replace, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    error.clear();
    return true;
#endif
}

bool replaceAtomically(const std::string& source, const std::string& target, std::string& error) {
    namespace fs = std::filesystem;
    const fs::path source_path = fs::u8path(source);
    const fs::path target_path = fs::u8path(target);
#if defined(_WIN32)
    if (MoveFileExW(source_path.c_str(), target_path.c_str(), MOVEFILE_REPLACE_EXISTING) == 0) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category()).message();
        return false;
    }
    return true;
#else
    std::error_code ec;
    fs::rename(source_path, target_path, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    return true;
#endif
}

} // namespace file
