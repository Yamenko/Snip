// snip — экспорт/импорт сниппетов в JSON (собственный минимальный писатель/парсер).

#include "Transfer.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace transfer {
namespace {

// --- Запись JSON ------------------------------------------------------------------

std::string escapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (const unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string quote(const std::string& s) {
    return "\"" + escapeJson(s) + "\"";
}

std::string quoteStrings(const std::vector<std::string>& items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += quote(items[i]);
    }
    out += "]";
    return out;
}

std::string trim(const std::string& text) {
    const auto begin = text.find_first_not_of(" \t\n\r\f\v");
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = text.find_last_not_of(" \t\n\r\f\v");
    return text.substr(begin, end - begin + 1);
}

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

class JsonParser {
public:
    explicit JsonParser(const std::string& text) : text_(text) {}

    bool parse(JsonValue& out, std::string& error) {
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
        const std::size_t digits_begin = pos_;
        while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
            ++pos_;
        }
        if (pos_ == digits_begin) {
            return fail("Некорректное число");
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
                return true;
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
                            pos_ += 2;
                            unsigned int low = 0;
                            if (!parseHex4(low)) {
                                return false;
                            }
                            cp = (low >= 0xDC00 && low <= 0xDFFF)
                                     ? 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00)
                                     : 0xFFFD;
                        } else {
                            cp = 0xFFFD;
                        }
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

std::string stringField(const JsonValue& obj, const char* key) {
    const JsonValue* v = obj.get(key);
    return v != nullptr && v->type == JsonValue::String ? v->string : std::string();
}

std::int64_t intField(const JsonValue& obj, const char* key, std::int64_t fallback = 0) {
    const JsonValue* v = obj.get(key);
    return v != nullptr && v->type == JsonValue::Number ? v->number : fallback;
}

std::vector<std::string> stringArrayField(const JsonValue& obj, const char* key) {
    std::vector<std::string> out;
    const JsonValue* v = obj.get(key);
    if (v != nullptr && v->type == JsonValue::Array) {
        for (const JsonValue& item : v->array) {
            if (item.type == JsonValue::String && !item.string.empty()) {
                out.push_back(item.string);
            }
        }
    }
    return out;
}

} // namespace

ExportResult exportJson(SnippetStore& store, const std::string& path) {
    ExportResult result;

    const std::vector<Bookmark> bookmarks = store.getBookmarks();
    const std::vector<Snippet> snippets = store.getAll();
    if (!store.lastError().empty()) {
        result.error = store.lastError();
        return result;
    }

    // Принадлежность сниппетов закладкам (сниппет может быть в нескольких).
    std::map<int, std::vector<std::string>> membership;
    for (const Bookmark& b : bookmarks) {
        const std::vector<Snippet> items = store.getBookmarkSnippets(b.id, "");
        for (const Snippet& sn : items) {
            membership[sn.id].push_back(b.name);
        }
    }

    std::string out;
    out += "{\n";
    out += "  \"format\": \"snip-snippets\",\n";
    out += "  \"version\": 1,\n";

    out += "  \"bookmarks\": [";
    for (std::size_t i = 0; i < bookmarks.size(); ++i) {
        if (i > 0) {
            out += ", ";
        }
        out += quote(bookmarks[i].name);
    }
    out += "],\n";

    out += "  \"snippets\": [\n";
    for (std::size_t i = 0; i < snippets.size(); ++i) {
        const Snippet& sn = snippets[i];
        const auto member_it = membership.find(sn.id);
        const std::vector<std::string> empty;
        const std::vector<std::string>& sn_bookmarks =
            member_it != membership.end() ? member_it->second : empty;

        out += "    {\n";
        out += "      \"title\": " + quote(sn.title) + ",\n";
        out += "      \"body\": " + quote(sn.body) + ",\n";
        out += "      \"tags\": " + quoteStrings(sn.tags) + ",\n";
        out += "      \"bookmarks\": " + quoteStrings(sn_bookmarks) + ",\n";
        out += "      \"use_count\": " + std::to_string(sn.use_count) + ",\n";
        out += "      \"created_at\": " + std::to_string(sn.created_at) + ",\n";
        out += "      \"last_used\": " + std::to_string(sn.last_used) + "\n";
        out += "    }";
        out += (i + 1 < snippets.size()) ? ",\n" : "\n";
    }
    out += "  ]\n";
    out += "}\n";

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        result.error = "Не удалось открыть файл для записи: " + path;
        return result;
    }
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
    if (!file) {
        result.error = "Ошибка записи в файл: " + path;
        return result;
    }

    result.ok = true;
    result.count = static_cast<int>(snippets.size());
    return result;
}

ImportResult importJson(SnippetStore& store, const std::string& path) {
    ImportResult result;

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        result.error = "Не удалось открыть файл: " + path;
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    JsonValue root;
    std::string parse_error;
    JsonParser parser(text);
    if (!parser.parse(root, parse_error) || root.type != JsonValue::Object) {
        result.error = "Ошибка JSON: " + (parse_error.empty() ? "ожидается объект" : parse_error);
        return result;
    }

    const JsonValue* snippets = root.get("snippets");
    if (snippets == nullptr || snippets->type != JsonValue::Array) {
        result.error = "В файле нет массива \"snippets\"";
        return result;
    }

    // Существующие закладки (имя -> id).
    std::map<std::string, int> bookmark_ids;
    for (const Bookmark& b : store.getBookmarks()) {
        bookmark_ids[b.name] = b.id;
    }

    auto ensureBookmark = [&](const std::string& raw_name) -> int {
        const std::string name = trim(raw_name);
        if (name.empty()) {
            return 0;
        }
        const auto it = bookmark_ids.find(name);
        if (it != bookmark_ids.end()) {
            return it->second;
        }
        const int id = store.addBookmark(name);
        if (id > 0) {
            bookmark_ids[name] = id;
            ++result.bookmarks_created;
        }
        return id;
    };

    // Закладки из шапки файла создаём/находим заранее (в том числе пустые).
    if (const JsonValue* bms = root.get("bookmarks"); bms != nullptr && bms->type == JsonValue::Array) {
        for (const JsonValue& item : bms->array) {
            if (item.type == JsonValue::String) {
                ensureBookmark(item.string);
            }
        }
    }

    // Закладка по умолчанию — первая существующая (обычно «Общие»).
    int default_bookmark = 0;
    for (const Bookmark& b : store.getBookmarks()) {
        default_bookmark = b.id;
        break;
    }
    if (default_bookmark == 0) {
        default_bookmark = ensureBookmark("Общие");
    }
    if (default_bookmark <= 0) {
        result.error = "Не удалось определить закладку по умолчанию";
        return result;
    }

    // Уже существующие сниппеты (ключ title + '\0' + body) — для пропуска дубликатов.
    std::set<std::string> existing;
    for (const Snippet& sn : store.getAll()) {
        existing.insert(sn.title + '\0' + sn.body);
    }

    for (const JsonValue& item : snippets->array) {
        if (item.type != JsonValue::Object) {
            ++result.skipped;
            continue;
        }
        const std::string title = stringField(item, "title");
        const std::string body = stringField(item, "body");
        if (title.empty() || body.empty()) {
            ++result.skipped;
            continue;
        }
        const std::string key = title + '\0' + body;
        if (existing.count(key) != 0) {
            ++result.skipped;
            continue;
        }

        std::vector<int> bookmark_list;
        for (const std::string& name : stringArrayField(item, "bookmarks")) {
            const int id = ensureBookmark(name);
            if (id > 0) {
                bookmark_list.push_back(id);
            }
        }
        const int primary = bookmark_list.empty() ? default_bookmark : bookmark_list.front();
        const std::vector<std::string> tags = stringArrayField(item, "tags");

        const int new_id = store.add(title, body, tags, primary);
        if (new_id <= 0) {
            result.error = "Не удалось добавить сниппет «" + title + "»: " + store.lastError();
            return result;
        }
        for (std::size_t k = 1; k < bookmark_list.size(); ++k) {
            if (bookmark_list[k] != primary && !store.linkBookmark(bookmark_list[k], new_id)) {
                result.error = "Не удалось привязать сниппет «" + title + "» к закладке: " + store.lastError();
                return result;
            }
        }

        const int use_count = static_cast<int>(std::clamp<std::int64_t>(intField(item, "use_count"), 0, 1000000000));
        const std::int64_t created_at = intField(item, "created_at");
        const std::int64_t last_used = intField(item, "last_used");
        if (use_count > 0 || created_at > 0 || last_used > 0) {
            if (!store.setSnippetStats(new_id, use_count, created_at, last_used)) {
                result.error = "Не удалось восстановить статистику сниппета «" + title + "»: " +
                               store.lastError();
                return result;
            }
        }

        existing.insert(key);
        ++result.added;
    }

    result.ok = true;
    return result;
}

} // namespace transfer
