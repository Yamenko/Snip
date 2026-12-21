// snip — загрузка языковых файлов, строк интерфейса и каталога ошибок.

#include "Localization.h"

#include "Json.h"
#include "Platform.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace localization {
namespace {

constexpr std::size_t kMaxLanguageFileBytes = 4 * 1024 * 1024;

struct LanguageData {
    std::string name;
    std::map<std::string, std::string, std::less<>> strings;
    errors::Catalog errors;
};

bool loadLanguageFile(const std::filesystem::path& path, LanguageData& out,
                      std::string& error) {
    std::error_code ec;
    const std::uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "не удалось определить размер файла языка: " + path.u8string();
        return false;
    }
    if (file_size > kMaxLanguageFileBytes) {
        error = "файл языка слишком большой: " + path.u8string();
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "не удалось открыть файл языка: " + path.u8string();
        return false;
    }
    std::string text;
    text.reserve(static_cast<std::size_t>(file_size));
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (text.size() > kMaxLanguageFileBytes) {
        error = "файл языка слишком большой: " + path.u8string();
        return false;
    }

    json::Json root;
    std::string parse_error;
    if (!json::parse(text, root, parse_error) || !root.is_object()) {
        error = path.u8string() + ": " +
                (parse_error.empty() ? "корень должен быть JSON-объектом" : parse_error);
        return false;
    }
    if (const auto language = root.find("language"); language != root.end()) {
        if (!language->is_string()) {
            error = path.u8string() + ": поле language должно быть строкой";
            return false;
        }
        out.name = language->get<std::string>();
    }
    if (const auto strings = root.find("strings"); strings != root.end()) {
        if (!strings->is_object()) {
            error = path.u8string() + ": поле strings должно быть объектом";
            return false;
        }
        for (auto it = strings->begin(); it != strings->end(); ++it) {
            if (!it.value().is_string()) {
                error = path.u8string() + ": поле strings должно содержать только строки";
                return false;
            }
            out.strings.insert_or_assign(it.key(), it.value().get<std::string>());
        }
    }
    if (const auto errors_json = root.find("errors"); errors_json != root.end()) {
        if (!errors_json->is_array()) {
            error = path.u8string() + ": поле errors должно быть массивом";
            return false;
        }
        errors::Catalog loaded;
        for (const json::Json& item : *errors_json) {
            errors::Entry entry;
            try {
                entry = item.get<errors::Entry>();
            } catch (const std::exception& e) {
                error = path.u8string() + ": некорректная запись errors: " + e.what();
                return false;
            }
            std::string add_error;
            if (!loaded.add(std::move(entry), add_error)) {
                error = path.u8string() + ": " + add_error;
                return false;
            }
        }
        out.errors = std::move(loaded);
    }
    return true;
}

} // namespace

void Catalog::discover(const std::filesystem::path& directory) {
    languages_.clear();
    std::error_code ec;
    if (std::filesystem::is_directory(directory, ec)) {
        std::filesystem::directory_iterator it(directory, ec);
        while (!ec && it != std::filesystem::directory_iterator()) {
            const std::filesystem::directory_entry& entry = *it;
            if (entry.path().extension() == ".json" && entry.is_regular_file(ec)) {
                Language language;
                language.code = entry.path().stem().u8string();
                language.file = entry.path();
                LanguageData data;
                std::string ignored;
                if (!language.code.empty() &&
                    loadLanguageFile(language.file, data, ignored)) {
                    language.name = data.name.empty() ? language.code : data.name;
                    languages_.push_back(std::move(language));
                }
            }
            it.increment(ec);
        }
    }
    const auto has_english = std::any_of(
        languages_.begin(), languages_.end(),
        [](const Language& language) { return language.code == "en"; });
    if (!has_english) {
        languages_.push_back({"en", "English", {}});
    }
    std::sort(languages_.begin(), languages_.end(),
              [](const Language& a, const Language& b) {
                  return a.name == b.name ? a.code < b.code : a.name < b.name;
              });
}

bool Catalog::select(const std::string& language_code, std::string& error) {
    error.clear();
    const auto found = std::find_if(
        languages_.begin(), languages_.end(),
        [&](const Language& language) { return language.code == language_code; });
    if (found == languages_.end()) {
        error = "язык не найден: " + language_code;
        return false;
    }
    LanguageData data;
    std::string load_error;
    if (!found->file.empty() && !loadLanguageFile(found->file, data, load_error)) {
        error = std::move(load_error);
        return false;
    }
    strings_ = std::move(data.strings);
    errors_ = std::move(data.errors);
    current_code_ = found->code;
    return true;
}

const char* Catalog::text(const char* source) const noexcept {
    if (source == nullptr) {
        return "";
    }
    const auto found = strings_.find(source);
    return found == strings_.end() ? source : found->second.c_str();
}

const errors::Entry* Catalog::error(const char* name) const noexcept {
    return name != nullptr ? errors_.find(name) : nullptr;
}

const char* Catalog::errorText(const char* name) const noexcept {
    if (name == nullptr) {
        return "";
    }
    const char* message = errors_.message(name);
    return message != nullptr ? message : name;
}

int Catalog::errorCode(const char* name) const noexcept {
    return name != nullptr ? errors_.code(name) : 0;
}

std::filesystem::path defaultDirectory() {
    const std::filesystem::path executable_dir = platform::executableDirectory();
    if (!executable_dir.empty()) {
        return executable_dir / "langs";
    }
    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    return (ec ? std::filesystem::path(".") : cwd) / "langs";
}

} // namespace localization
