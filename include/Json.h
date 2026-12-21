// snip — минимальный JSON: парсер для импорта и языковых файлов.

#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace json {

inline constexpr std::size_t kMaxJsonNodes = 1000000;

// --- Разбор JSON ------------------------------------------------------------------

struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool boolean = false;
    std::int64_t number = 0;
    std::string string;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string, JsonValue>> object;

    const JsonValue* get(const std::string& key) const {
        if (type != Object) {
            return nullptr;
        }
        for (const auto& entry : object) {
            if (entry.first == key) {
                return &entry.second;
            }
        }
        return nullptr;
    }
};

inline bool isValidUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i]);
        if (first < 0x80) {
            ++i;
            continue;
        }

        int length = 0;
        std::uint32_t cp = 0;
        std::uint32_t minimum = 0;
        if (first >= 0xC2 && first <= 0xDF) {
            length = 2;
            cp = first & 0x1F;
            minimum = 0x80;
        } else if (first >= 0xE0 && first <= 0xEF) {
            length = 3;
            cp = first & 0x0F;
            minimum = 0x800;
        } else if (first >= 0xF0 && first <= 0xF4) {
            length = 4;
            cp = first & 0x07;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (i + static_cast<std::size_t>(length) > text.size()) {
            return false;
        }
        for (int j = 1; j < length; ++j) {
            const auto next = static_cast<unsigned char>(text[i + static_cast<std::size_t>(j)]);
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (next & 0x3F);
        }
        if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += static_cast<std::size_t>(length);
    }
    return true;
}

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : text_(text) {}

    bool parse(JsonValue& out, std::string& error) {
        // UTF-8 BOM часто добавляют редакторы Windows; для JSON он не значим.
        if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
            static_cast<unsigned char>(text_[1]) == 0xBB &&
            static_cast<unsigned char>(text_[2]) == 0xBF) {
            pos_ = 3;
        }
        skip();
        if (!parseValue(out, 0)) {
            error = error_.empty() ? "Ошибка разбора JSON" : error_;
            return false;
        }
        skip();
        if (pos_ != text_.size()) {
            error = "Лишние символы после JSON (позиция " + std::to_string(pos_) + ")";
            return false;
        }
        return true;
    }

private:
    const std::string& text_;
    std::size_t pos_ = 0;
    std::size_t nodes_ = 0;
    std::string error_;

    bool fail(const std::string& message) {
        if (error_.empty()) {
            error_ = message + " (позиция " + std::to_string(pos_) + ")";
        }
        return false;
    }

    void skip() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool consume(char c) {
        if (pos_ < text_.size() && text_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool matchLiteral(std::string_view literal) {
        if (text_.compare(pos_, literal.size(), literal) == 0) {
            pos_ += literal.size();
            return true;
        }
        return false;
    }

    bool parseValue(JsonValue& out, int depth) {
        if (++nodes_ > kMaxJsonNodes) {
            return fail("Слишком много элементов JSON");
        }
        if (depth > 64) {
            return fail("Слишком большая вложенность JSON");
        }
        skip();
        if (pos_ >= text_.size()) {
            return fail("Неожиданный конец файла");
        }
        const char c = text_[pos_];
        if (c == '{') {
            return parseObject(out, depth + 1);
        }
        if (c == '[') {
            return parseArray(out, depth + 1);
        }
        if (c == '"') {
            out.type = JsonValue::String;
            return parseString(out.string);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(out);
        }
        if (matchLiteral("true")) {
            out.type = JsonValue::Bool;
            out.boolean = true;
            return true;
        }
        if (matchLiteral("false")) {
            out.type = JsonValue::Bool;
            out.boolean = false;
            return true;
        }
        if (matchLiteral("null")) {
            out.type = JsonValue::Null;
            return true;
        }
        return fail("Некорректное значение JSON");
    }

    bool parseNumber(JsonValue& out) {
        const std::size_t start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
            return fail("Некорректное число");
        }
        if (text_[pos_] == '0') {
            ++pos_;
            if (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                return fail("Некорректное число: ведущий ноль");
            }
        } else {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < text_.size() && (text_[pos_] == '.' || text_[pos_] == 'e' || text_[pos_] == 'E')) {
            return fail("Дробные числа не поддерживаются");
        }
        std::int64_t value = 0;
        const auto [end, ec] = std::from_chars(text_.data() + start, text_.data() + pos_, value);
        if (ec != std::errc() || end != text_.data() + pos_) {
            return fail("Некорректное число");
        }
        out.type = JsonValue::Number;
        out.number = value;
        return true;
    }

    bool parseHex4(unsigned int& value) {
        if (pos_ + 4 > text_.size()) {
            return fail("Недостаточно цифр в \\u");
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = text_[pos_++];
            unsigned int digit = 0;
            if (h >= '0' && h <= '9') {
                digit = static_cast<unsigned int>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
                digit = static_cast<unsigned int>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
                digit = static_cast<unsigned int>(h - 'A' + 10);
            } else {
                return fail("Некорректная escape-последовательность \\u");
            }
            value = (value << 4) | digit;
        }
        return true;
    }

    static void appendUtf8(std::string& out, unsigned int cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parseString(std::string& out) {
        if (!consume('"')) {
            return fail("Ожидается строка");
        }
        out.clear();
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') {
                return isValidUtf8(out) || fail("Строка содержит невалидный UTF-8");
            }
            if (c != '\\') {
                if (static_cast<unsigned char>(c) < 0x20) {
                    return fail("Управляющий символ в строке");
                }
                out.push_back(c);
                continue;
            }
            if (pos_ >= text_.size()) {
                return fail("Незавершённая escape-последовательность");
            }
            const char esc = text_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned int cp = 0;
                    if (!parseHex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 1 < text_.size() && text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                            const std::size_t next_escape = pos_;
                            pos_ += 2;
                            unsigned int low = 0;
                            if (!parseHex4(low)) {
                                return false;
                            }
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            } else {
                                pos_ = next_escape;
                                cp = 0xFFFD;
                            }
                        } else {
                            cp = 0xFFFD;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("Неизвестная escape-последовательность");
            }
        }
        return fail("Незавершённая строка");
    }

    bool parseArray(JsonValue& out, int depth) {
        consume('[');
        out.type = JsonValue::Array;
        out.array.clear();
        skip();
        if (consume(']')) {
            return true;
        }
        for (;;) {
            JsonValue element;
            if (!parseValue(element, depth)) {
                return false;
            }
            out.array.push_back(std::move(element));
            skip();
            if (consume(']')) {
                return true;
            }
            if (!consume(',')) {
                return fail("Ожидается ',' или ']' в массиве");
            }
        }
    }

    bool parseObject(JsonValue& out, int depth) {
        consume('{');
        out.type = JsonValue::Object;
        out.object.clear();
        std::unordered_set<std::string> keys;
        skip();
        if (consume('}')) {
            return true;
        }
        for (;;) {
            skip();
            std::string key;
            if (!parseString(key)) {
                return false;
            }
            if (!keys.insert(key).second) {
                return fail("Повторяющийся ключ объекта JSON");
            }
            skip();
            if (!consume(':')) {
                return fail("Ожидается ':' после ключа");
            }
            JsonValue value;
            if (!parseValue(value, depth)) {
                return false;
            }
            out.object.emplace_back(std::move(key), std::move(value));
            skip();
            if (consume('}')) {
                return true;
            }
            if (!consume(',')) {
                return fail("Ожидается ',' или '}' в объекте");
            }
        }
    }
};


} // namespace json
