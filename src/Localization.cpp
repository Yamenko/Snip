// snip — загрузка языковых файлов и перевод строк интерфейса.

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
};

bool loadLanguageFile(const std::filesystem::path& path, LanguageData& out, std::string& error) {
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

    json::JsonParser parser(text);
    json::JsonValue root;
    std::string parse_error;
    if (!parser.parse(root, parse_error) || root.type != json::JsonValue::Object) {
        error = path.u8string() + ": " +
                (parse_error.empty() ? "корень должен быть JSON-объектом" : parse_error);
        return false;
    }
    if (const json::JsonValue* language = root.get("language")) {
        if (language->type != json::JsonValue::String) {
            error = path.u8string() + ": поле language должно быть строкой";
            return false;
        }
        out.name = language->string;
    }
    if (const json::JsonValue* strings = root.get("strings")) {
        if (strings->type != json::JsonValue::Object) {
            error = path.u8string() + ": поле strings должно быть объектом";
            return false;
        }
        for (const auto& [key, value] : strings->object) {
            if (value.type != json::JsonValue::String) {
                error = path.u8string() + ": поле strings должно содержать только строки";
                return false;
            }
            out.strings.insert_or_assign(key, value.string);
        }
    }
    return true;
}

} // namespace

void Catalog::discover(const std::filesystem::path& directory) {
    languages_.clear();
    directory_ = directory;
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
    // Сообщения журнала лежат отдельно от строк интерфейса: langs/logs/<code>.json.
    // Файл необязателен: без него остаются английские исходные строки.
    if (!directory_.empty()) {
        const std::filesystem::path log_file =
            directory_ / "logs" / (found->code + ".json");
        std::error_code ec;
        if (std::filesystem::is_regular_file(log_file, ec)) {
            LanguageData logs;
            if (!loadLanguageFile(log_file, logs, load_error)) {
                error = std::move(load_error);
                return false;
            }
            for (auto& [key, value] : logs.strings) {
                data.strings.insert_or_assign(std::move(key), std::move(value));
            }
        }
    }
    strings_ = std::move(data.strings);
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
