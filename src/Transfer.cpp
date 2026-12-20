// snip — экспорт/импорт сниппетов в JSON (собственный минимальный писатель/парсер).

#include "Transfer.h"

#include "Platform.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace transfer {
namespace {

constexpr std::uintmax_t kMaxImportFileSize = 64u * 1024u * 1024u;
constexpr std::size_t kMaxJsonNodes = 1000000;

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

bool isValidUtf8(std::string_view text) {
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

ExportResult exportJson(SnippetStore& store, const std::string& path) try {
    ExportResult result;

    const std::vector<Bookmark> bookmarks = store.getBookmarks();
    if (!store.lastError().empty()) {
        result.error = store.lastError();
        return result;
    }
    const std::vector<Snippet> snippets = store.getAll();
    if (!store.lastError().empty()) {
        result.error = store.lastError();
        return result;
    }

    // Принадлежность сниппетов закладкам (сниппет может быть в нескольких).
    std::map<int, std::vector<std::string>> membership;
    for (const Bookmark& b : bookmarks) {
        const std::vector<Snippet> items = store.getBookmarkSnippets(b.id, "");
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return result;
        }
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

    namespace fs = std::filesystem;
    const fs::path target = fs::u8path(path);
    fs::path temporary = target;
    temporary += ".tmp";
    std::error_code ec;

    // Пишем рядом с целью и заменяем её только после успешного закрытия:
    // прежний удачный экспорт не должен пропадать из-за частичной записи.
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file) {
        result.error = "Не удалось открыть файл для записи: " + path;
        return result;
    }
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
    file.flush();
    const bool written = static_cast<bool>(file);
    file.close();
    if (!written || !file) {
        fs::remove(temporary, ec);
        result.error = "Ошибка записи в файл: " + path;
        return result;
    }
    std::string replace_error;
    if (!platform::replaceFileAtomically(temporary.u8string(), target.u8string(), replace_error)) {
        fs::remove(temporary, ec);
        result.error = "Не удалось заменить файл " + path + ": " + replace_error;
        return result;
    }

    result.ok = true;
    result.count = static_cast<int>(snippets.size());
    return result;
} catch (const std::bad_alloc&) {
    ExportResult result;
    result.error = "Недостаточно памяти для экспорта JSON";
    return result;
}

ImportResult importJson(SnippetStore& store, const std::string& path) try {
    ImportResult result;

    if (!store.isOpen()) {
        result.error = "Хранилище не инициализировано";
        return result;
    }

    namespace fs = std::filesystem;
    const fs::path file_path = fs::u8path(path);
    std::error_code ec;
    const std::uintmax_t file_size = fs::file_size(file_path, ec);
    if (!ec && file_size > kMaxImportFileSize) {
        result.error = "Файл слишком большой: максимум " +
                       std::to_string(kMaxImportFileSize / (1024u * 1024u)) + " МиБ";
        return result;
    }

    std::ifstream file(file_path, std::ios::binary);
    if (!file) {
        result.error = "Не удалось открыть файл: " + path;
        return result;
    }
    std::string text;
    if (!ec) {
        text.reserve(static_cast<std::size_t>(std::min<std::uintmax_t>(file_size, kMaxImportFileSize)));
    }
    char buffer[64 * 1024];
    while (file) {
        file.read(buffer, static_cast<std::streamsize>(sizeof(buffer)));
        const std::streamsize got = file.gcount();
        if (got <= 0) {
            break;
        }
        if (text.size() + static_cast<std::size_t>(got) > kMaxImportFileSize) {
            result.error = "Файл слишком большой: максимум " +
                           std::to_string(kMaxImportFileSize / (1024u * 1024u)) + " МиБ";
            return result;
        }
        text.append(buffer, static_cast<std::size_t>(got));
    }
    if (file.bad() || (!file.eof() && file.fail())) {
        result.error = "Ошибка чтения файла: " + path;
        return result;
    }

    JsonValue root;
    std::string parse_error;
    JsonParser parser(text);
    if (!parser.parse(root, parse_error) || root.type != JsonValue::Object) {
        result.error = "Ошибка JSON: " + (parse_error.empty() ? "ожидается объект" : parse_error);
        return result;
    }

    const JsonValue* format = root.get("format");
    if (format == nullptr || format->type != JsonValue::String || format->string != "snip-snippets") {
        result.error = "Неподдерживаемый формат JSON: ожидается \"snip-snippets\"";
        return result;
    }
    const JsonValue* version = root.get("version");
    if (version == nullptr || version->type != JsonValue::Number || version->number != 1) {
        result.error = "Неподдерживаемая версия формата JSON: ожидается 1";
        return result;
    }

    const JsonValue* snippets = root.get("snippets");
    if (snippets == nullptr || snippets->type != JsonValue::Array) {
        result.error = "В файле нет массива \"snippets\"";
        return result;
    }

    // Разбор закончен до начала записи. Все изменения БД ниже выполняются
    // одной транзакцией: ошибка в любом элементе возвращает БД как было.
    const bool committed = store.runInTransaction([&]() -> bool {
        std::map<std::string, int> bookmark_ids;
        const std::vector<Bookmark> initial_bookmarks = store.getBookmarks();
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return false;
        }
        for (const Bookmark& b : initial_bookmarks) {
            bookmark_ids[b.name] = b.id;
        }

        auto ensureBookmark = [&](const std::string& raw_name, int& id) -> bool {
            id = 0;
            const std::string name = trim(raw_name);
            if (name.empty()) {
                return true;
            }
            const auto it = bookmark_ids.find(name);
            if (it != bookmark_ids.end()) {
                id = it->second;
                return true;
            }
            id = store.addBookmark(name);
            if (id <= 0) {
                result.error = "Не удалось создать закладку «" + name + "»: " + store.lastError();
                return false;
            }
            bookmark_ids[name] = id;
            ++result.bookmarks_created;
            return true;
        };

        // Закладки из шапки файла создаём/находим заранее (в том числе пустые).
        if (const JsonValue* bms = root.get("bookmarks"); bms != nullptr && bms->type == JsonValue::Array) {
            for (const JsonValue& item : bms->array) {
                int unused = 0;
                if (item.type == JsonValue::String && !ensureBookmark(item.string, unused)) {
                    return false;
                }
            }
        }

        // Закладка по умолчанию — первая существующая (обычно «Общие»).
        const std::vector<Bookmark> bookmarks = store.getBookmarks();
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return false;
        }
        int default_bookmark = bookmarks.empty() ? 0 : bookmarks.front().id;
        if (default_bookmark == 0 && !ensureBookmark("Общие", default_bookmark)) {
            return false;
        }
        if (default_bookmark <= 0) {
            result.error = "Не удалось определить закладку по умолчанию";
            return false;
        }

        // Пара title+body как ключ, без склейки через NUL: NUL допустим в строке.
        std::map<std::pair<std::string, std::string>, int> existing;
        const std::vector<Snippet> stored = store.getAll();
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return false;
        }
        for (const Snippet& sn : stored) {
            existing.emplace(std::make_pair(sn.title, sn.body), sn.id);
        }

        for (const JsonValue& item : snippets->array) {
            if (item.type != JsonValue::Object) {
                ++result.skipped;
                continue;
            }
            const std::string title = stringField(item, "title");
            const std::string body = stringField(item, "body");
            if (trim(title).empty() || body.empty()) {
                ++result.skipped;
                continue;
            }

            std::vector<int> bookmark_list;
            for (const std::string& name : stringArrayField(item, "bookmarks")) {
                int id = 0;
                if (!ensureBookmark(name, id)) {
                    return false;
                }
                if (id > 0 && std::find(bookmark_list.begin(), bookmark_list.end(), id) == bookmark_list.end()) {
                    bookmark_list.push_back(id);
                }
            }
            const auto existing_it = existing.find(std::make_pair(title, body));
            if (existing_it != existing.end()) {
                // Содержимое дубликата не перезаписываем, но недостающие
                // закладки восстанавливаем: иначе перенос теряет членство.
                for (const int bookmark_id : bookmark_list) {
                    if (!store.linkBookmark(bookmark_id, existing_it->second)) {
                        result.error = "Не удалось привязать существующий сниппет «" + title +
                                       "» к закладке: " + store.lastError();
                        return false;
                    }
                }
                ++result.skipped;
                continue;
            }

            if (bookmark_list.empty()) {
                bookmark_list.push_back(default_bookmark);
            }
            const int primary = bookmark_list.front();
            const std::vector<std::string> tags = stringArrayField(item, "tags");
            const int new_id = store.add(title, body, tags, primary);
            if (new_id <= 0) {
                result.error = "Не удалось добавить сниппет «" + title + "»: " + store.lastError();
                return false;
            }
            for (std::size_t k = 1; k < bookmark_list.size(); ++k) {
                if (!store.linkBookmark(bookmark_list[k], new_id)) {
                    result.error = "Не удалось привязать сниппет «" + title +
                                   "» к закладке: " + store.lastError();
                    return false;
                }
            }

            const int use_count = static_cast<int>(std::clamp<std::int64_t>(
                intField(item, "use_count"), 0, std::numeric_limits<int>::max()));
            const std::int64_t created_at = intField(item, "created_at");
            const std::int64_t last_used = intField(item, "last_used");
            if (!store.setSnippetStats(new_id, use_count, created_at, last_used)) {
                result.error = "Не удалось восстановить статистику сниппета «" + title + "»: " +
                               store.lastError();
                return false;
            }

            existing.emplace(std::make_pair(title, body), new_id);
            ++result.added;
        }
        return true;
    });

    if (!committed) {
        const std::string error = !result.error.empty() ? result.error : store.lastError();
        result = ImportResult{};
        result.error = error.empty() ? "Не удалось импортировать данные" : error;
        return result;
    }

    result.ok = true;
    return result;
} catch (const std::bad_alloc&) {
    ImportResult result;
    result.error = "Недостаточно памяти для импорта JSON";
    return result;
}

} // namespace transfer
