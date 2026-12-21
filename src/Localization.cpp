// snip — загрузка языковых файлов и перевод строк интерфейса.

#include "Localization.h"

#include "Platform.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace localization {
namespace {

constexpr std::size_t kMaxLanguageFileBytes = 4 * 1024 * 1024;

struct LanguageData {
    std::string name;
    std::map<std::string, std::string, std::less<>> strings;
};

void appendUtf8(std::string& out, std::uint32_t code_point) {
    if (code_point <= 0x7Fu) {
        out.push_back(static_cast<char>(code_point));
    } else if (code_point <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (code_point >> 6)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    } else if (code_point <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (code_point >> 12)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (code_point >> 18)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((code_point >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (code_point & 0x3Fu)));
    }
}

class JsonReader final {
public:
    explicit JsonReader(std::string_view source) : source_(source) {}

    bool parseLanguage(LanguageData& out) {
        skipWhitespace();
        if (!consume('{')) {
            return fail("корень должен быть JSON-объектом");
        }
        skipWhitespace();
        if (consume('}')) {
            return finish();
        }
        for (;;) {
            std::string key;
            if (!parseString(key)) {
                return false;
            }
            skipWhitespace();
            if (!consume(':')) {
                return fail("ожидается ':'");
            }
            skipWhitespace();
            if (key == "language") {
                if (!parseString(out.name)) {
                    return false;
                }
            } else if (key == "strings") {
                if (!parseStringMap(out.strings, 1)) {
                    return false;
                }
            } else if (!skipValue(1)) {
                return false;
            }
            skipWhitespace();
            if (consume(',')) {
                skipWhitespace();
                continue;
            }
            if (consume('}')) {
                return finish();
            }
            return fail("ожидается ',' или '}'");
        }
    }

    const std::string& error() const noexcept { return error_; }

private:
    bool fail(const char* message) {
        if (error_.empty()) {
            error_ = message;
        }
        return false;
    }

    bool finish() {
        skipWhitespace();
        return pos_ == source_.size() || fail("лишние данные после JSON-объекта");
    }

    void skipWhitespace() {
        while (pos_ < source_.size()) {
            const char c = source_[pos_];
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
                break;
            }
            ++pos_;
        }
    }

    bool consume(char expected) {
        if (pos_ < source_.size() && source_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool readHex4(std::uint32_t& value) {
        if (pos_ + 4 > source_.size()) {
            return fail("незавершённая escape-последовательность \\u");
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = source_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= static_cast<std::uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value |= static_cast<std::uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                value |= static_cast<std::uint32_t>(c - 'A' + 10);
            } else {
                return fail("некорректная escape-последовательность \\u");
            }
        }
        return true;
    }

    bool parseString(std::string& out) {
        if (!consume('"')) {
            return fail("ожидается строка в кавычках");
        }
        std::string value;
        while (pos_ < source_.size()) {
            const char c = source_[pos_++];
            if (c == '"') {
                out = std::move(value);
                return true;
            }
            if (c != '\\') {
                if (static_cast<unsigned char>(c) < 0x20u) {
                    return fail("управляющий символ внутри строки");
                }
                value.push_back(c);
                continue;
            }
            if (pos_ >= source_.size()) {
                return fail("незавершённая escape-последовательность");
            }
            const char escaped = source_[pos_++];
            switch (escaped) {
                case '"': value.push_back('"'); break;
                case '\\': value.push_back('\\'); break;
                case '/': value.push_back('/'); break;
                case 'b': value.push_back('\b'); break;
                case 'f': value.push_back('\f'); break;
                case 'n': value.push_back('\n'); break;
                case 'r': value.push_back('\r'); break;
                case 't': value.push_back('\t'); break;
                case 'u': {
                    std::uint32_t code_point = 0;
                    if (!readHex4(code_point)) {
                        return false;
                    }
                    if (code_point >= 0xD800u && code_point <= 0xDBFFu) {
                        if (pos_ + 2 > source_.size() || source_[pos_] != '\\' ||
                            source_[pos_ + 1] != 'u') {
                            return fail("незавершённая суррогатная пара");
                        }
                        pos_ += 2;
                        std::uint32_t low = 0;
                        if (!readHex4(low) || low < 0xDC00u || low > 0xDFFFu) {
                            return fail("некорректная суррогатная пара");
                        }
                        code_point = 0x10000u + ((code_point - 0xD800u) << 10) + (low - 0xDC00u);
                    } else if (code_point >= 0xDC00u && code_point <= 0xDFFFu) {
                        return fail("некорректный суррогат");
                    }
                    appendUtf8(value, code_point);
                    break;
                }
                default:
                    return fail("неизвестная escape-последовательность");
            }
        }
        return fail("незакрытая строка");
    }

    bool skipValue(int depth) {
        if (depth > 48) {
            return fail("слишком глубокая вложенность JSON");
        }
        skipWhitespace();
        if (pos_ >= source_.size()) {
            return fail("ожидается значение");
        }
        const char c = source_[pos_];
        if (c == '"') {
            std::string ignored;
            return parseString(ignored);
        }
        if (c == '{') {
            ++pos_;
            skipWhitespace();
            if (consume('}')) {
                return true;
            }
            for (;;) {
                std::string ignored;
                skipWhitespace();
                if (!parseString(ignored)) {
                    return false;
                }
                skipWhitespace();
                if (!consume(':') || !skipValue(depth + 1)) {
                    return false;
                }
                skipWhitespace();
                if (consume(',')) {
                    continue;
                }
                return consume('}') || fail("ожидается ',' или '}'");
            }
        }
        if (c == '[') {
            ++pos_;
            skipWhitespace();
            if (consume(']')) {
                return true;
            }
            for (;;) {
                if (!skipValue(depth + 1)) {
                    return false;
                }
                skipWhitespace();
                if (consume(',')) {
                    continue;
                }
                return consume(']') || fail("ожидается ',' или ']'");
            }
        }
        for (const char* literal : {"true", "false", "null"}) {
            const std::string_view word(literal);
            if (source_.substr(pos_, word.size()) == word) {
                pos_ += word.size();
                return true;
            }
        }
        const std::size_t start = pos_;
        while (pos_ < source_.size()) {
            const char d = source_[pos_];
            if ((d >= '0' && d <= '9') || d == '-' || d == '+' || d == '.' || d == 'e' ||
                d == 'E') {
                ++pos_;
            } else {
                break;
            }
        }
        return pos_ > start || fail("некорректное значение JSON");
    }

    bool parseStringMap(std::map<std::string, std::string, std::less<>>& out, int depth) {
        if (depth > 48) {
            return fail("слишком глубокая вложенность JSON");
        }
        if (!consume('{')) {
            return fail("поле strings должно быть объектом");
        }
        skipWhitespace();
        if (consume('}')) {
            return true;
        }
        for (;;) {
            std::string key;
            std::string value;
            if (!parseString(key)) {
                return false;
            }
            skipWhitespace();
            if (!consume(':')) {
                return fail("ожидается ':'");
            }
            skipWhitespace();
            if (!parseString(value)) {
                return false;
            }
            out.insert_or_assign(std::move(key), std::move(value));
            skipWhitespace();
            if (consume(',')) {
                skipWhitespace();
                continue;
            }
            return consume('}') || fail("ожидается ',' или '}'");
        }
    }

    std::string_view source_;
    std::size_t pos_ = 0;
    std::string error_;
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
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        text.erase(0, 3);
    }
    JsonReader reader(text);
    if (!reader.parseLanguage(out)) {
        error = path.u8string() + ": " + reader.error();
        return false;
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
    if (found->file.empty()) {
        strings_.clear();
        current_code_ = found->code;
        return true;
    }
    LanguageData data;
    std::string load_error;
    if (!loadLanguageFile(found->file, data, load_error)) {
        error = std::move(load_error);
        return false;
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
