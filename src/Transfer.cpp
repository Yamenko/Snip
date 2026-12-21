// snip — экспорт/импорт сниппетов в JSON (собственный минимальный писатель/парсер).

#include "Transfer.h"

#include "FileSystem.h"
#include "Text.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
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

namespace {

std::string brickJson(const Brick& brick, int& snippet_count) {
    std::string out = "{";
    out += "\"position\":" + std::to_string(brick.position);
    out += ",\"x\":" + std::to_string(brick.geometry.x);
    out += ",\"y\":" + std::to_string(brick.geometry.y);
    out += ",\"width\":" + std::to_string(brick.geometry.width);
    out += ",\"height\":" + std::to_string(brick.geometry.height);
    out += ",\"color\":" + std::to_string(brick.style.color);
    out += ",\"corner_radius\":" + std::to_string(brick.style.corner_radius);
    out += ",\"comment\":" + quote(brick.style.comment);
    out += ",\"command_separator\":" + quote(brick.command_separator);
    if (brick.snippet.has_value()) {
        const Snippet& sn = *brick.snippet;
        ++snippet_count;
        out += ",\"snippet\":{\"title\":" + quote(sn.title);
        out += ",\"body\":" + quote(sn.body);
        out += ",\"tags\":" + quoteStrings(sn.tags);
        out += ",\"use_count\":" + std::to_string(sn.use_count);
        out += ",\"created_at\":" + std::to_string(sn.created_at);
        out += ",\"last_used\":" + std::to_string(sn.last_used) + "}";
    }
    out += ",\"children\":[";
    for (std::size_t i = 0; i < brick.children.size(); ++i) {
        if (i > 0) {
            out += ",";
        }
        out += brickJson(brick.children[i], snippet_count);
    }
    out += "]}";
    return out;
}

std::uint32_t colorField(const JsonValue& obj, const char* key) {
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(
        intField(obj, key, 0), 0, static_cast<std::int64_t>(0xFFFFFFFFu)));
}


// --- Индекс дерева для импорта -------------------------------------------------
// Импорт не должен перечитывать всё дерево на каждый узел. Индекс хранит узлы,
// детей, быстрый поиск одинаковых пустых кирпичей и пространственную hash-сетку
// для проверки пересечений. Это убирает O(N^2) обходы и запросы к БД.

struct IndexedBrick {
    int id = 0;
    int parent_id = 0;
    int snippet_id = 0;
    BrickGeometry geometry;
    BrickStyle style;
    std::string command_separator;
};

struct EmptyBrickKey {
    int parent_id = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    std::uint32_t color = 0;
    int corner_radius = 0;
    std::string comment;
    std::string command_separator;

    bool operator<(const EmptyBrickKey& other) const {
        return std::tie(parent_id, x, y, width, height, color, corner_radius,
                        comment, command_separator) <
               std::tie(other.parent_id, other.x, other.y, other.width, other.height,
                        other.color, other.corner_radius, other.comment,
                        other.command_separator);
    }
};

EmptyBrickKey emptyBrickKey(int parent_id, const BrickGeometry& geometry,
                            const BrickStyle& style,
                            const std::string& command_separator) {
    return EmptyBrickKey{parent_id, geometry.x, geometry.y, geometry.width,
                         geometry.height, style.color, style.corner_radius,
                         style.comment, command_separator};
}

bool boxesOverlap(const BrickGeometry& a, const BrickGeometry& b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

class SpatialGrid {
public:
    void insert(int id, const BrickGeometry& geometry) {
        boxes_[id] = geometry;
        if (cellCount(geometry) > kMaxCellsPerObject) {
            large_.push_back(id);
            return;
        }
        forEachCell(geometry, [&](const CellKey& key) {
            cells_[key].push_back(id);
        });
    }

    void erase(int id) {
        const auto found = boxes_.find(id);
        if (found == boxes_.end()) {
            return;
        }
        const BrickGeometry geometry = found->second;
        if (cellCount(geometry) > kMaxCellsPerObject) {
            large_.erase(std::remove(large_.begin(), large_.end(), id), large_.end());
        } else {
            forEachCell(geometry, [&](const CellKey& key) {
                const auto cell = cells_.find(key);
                if (cell == cells_.end()) {
                    return;
                }
                cell->second.erase(
                    std::remove(cell->second.begin(), cell->second.end(), id),
                    cell->second.end());
            });
        }
        boxes_.erase(found);
    }

    void update(int id, const BrickGeometry& geometry) {
        erase(id);
        insert(id, geometry);
    }

    bool anyOverlap(const BrickGeometry& geometry, int ignore_id,
                    const std::unordered_map<int, IndexedBrick>& nodes) const {
        auto overlaps = [&](int id) {
            if (id == ignore_id) {
                return false;
            }
            const auto found = nodes.find(id);
            return found != nodes.end() && boxesOverlap(geometry, found->second.geometry);
        };

        if (cellCount(geometry) > kMaxCellsPerObject) {
            for (const auto& [id, box] : boxes_) {
                (void)box;
                if (overlaps(id)) {
                    return true;
                }
            }
            return false;
        }
        for (const int id : large_) {
            if (overlaps(id)) {
                return true;
            }
        }
        bool found = false;
        forEachCell(geometry, [&](const CellKey& key) {
            if (found) {
                return;
            }
            const auto cell = cells_.find(key);
            if (cell == cells_.end()) {
                return;
            }
            for (const int id : cell->second) {
                if (overlaps(id)) {
                    found = true;
                    return;
                }
            }
        });
        return found;
    }

    private:
    struct CellKey {
        int x = 0;
        int y = 0;
        bool operator==(const CellKey& other) const {
            return x == other.x && y == other.y;
        }
    };
    struct CellHash {
        std::size_t operator()(const CellKey& key) const {
            const auto x = static_cast<std::uint32_t>(key.x);
            const auto y = static_cast<std::uint32_t>(key.y);
            return (static_cast<std::size_t>(x) << 32) ^ y;
        }
    };

    static constexpr int kCellSize = 4;
    static constexpr long long kMaxCellsPerObject = 256;

    static int cellCoord(int value) {
        return value >= 0 ? value / kCellSize : -((-value + kCellSize - 1) / kCellSize);
    }
    static long long cellCount(const BrickGeometry& geometry) {
        const long long x0 = cellCoord(geometry.x);
        const long long y0 = cellCoord(geometry.y);
        const long long x1 = cellCoord(geometry.x + geometry.width - 1);
        const long long y1 = cellCoord(geometry.y + geometry.height - 1);
        return (x1 - x0 + 1) * (y1 - y0 + 1);
    }
    template <typename Fn>
    static void forEachCell(const BrickGeometry& geometry, Fn&& fn) {
        const int x0 = cellCoord(geometry.x);
        const int y0 = cellCoord(geometry.y);
        const int x1 = cellCoord(geometry.x + geometry.width - 1);
        const int y1 = cellCoord(geometry.y + geometry.height - 1);
        for (int x = x0; x <= x1; ++x) {
            for (int y = y0; y <= y1; ++y) {
                fn(CellKey{x, y});
            }
        }
    }

    std::unordered_map<CellKey, std::vector<int>, CellHash> cells_;
    std::unordered_map<int, BrickGeometry> boxes_;
    std::vector<int> large_;
};

class ImportIndex {
public:
    void addTree(const std::vector<Brick>& roots) {
        for (const Brick& root : roots) {
            addExisting(root);
        }
    }

    void addNew(int id, const BrickDraft& draft, int snippet_id) {
        IndexedBrick node;
        node.id = id;
        node.parent_id = draft.parent_id;
        node.snippet_id = snippet_id;
        node.geometry = draft.geometry;
        node.style = draft.style;
        node.command_separator = draft.command_separator;
        nodes_.emplace(id, node);
        children_[draft.parent_id].push_back(id);
        grids_[draft.parent_id].insert(id, draft.geometry);
        if (snippet_id == 0) {
            empty_.emplace(emptyBrickKey(draft.parent_id, draft.geometry,
                                         draft.style, draft.command_separator),
                           id);
        }
    }

    const IndexedBrick* find(int id) const {
        const auto found = nodes_.find(id);
        return found == nodes_.end() ? nullptr : &found->second;
    }

    std::vector<BrickGeometry> siblingGeometries(int parent_id,
                                               int exclude_id = 0) const {
        std::vector<BrickGeometry> out;
        const auto ids = children_.find(parent_id);
        if (ids == children_.end()) {
            return out;
        }
        out.reserve(ids->second.size());
        for (const int id : ids->second) {
            if (id == exclude_id) {
                continue;
            }
            const auto node = nodes_.find(id);
            if (node != nodes_.end()) {
                out.push_back(node->second.geometry);
            }
        }
        return out;
    }

    bool isFree(int parent_id, const BrickGeometry& geometry,
                int bounds_width, int bounds_height, int ignore_id = 0) const {
        if (geometry.width < kBrickMinWidth || geometry.height < kBrickMinHeight ||
            geometry.width > kBrickMaxSize || geometry.height > kBrickMaxSize ||
            geometry.x < 0 || geometry.y < 0 ||
            static_cast<long long>(geometry.x) + geometry.width > bounds_width ||
            static_cast<long long>(geometry.y) + geometry.height > bounds_height) {
            return false;
        }
        const auto grid = grids_.find(parent_id);
        return grid == grids_.end() ||
               !grid->second.anyOverlap(geometry, ignore_id, nodes_);
    }

    std::optional<BrickGeometry> findFree(int parent_id, const BrickGeometry& desired,
                                       int bounds_width, int bounds_height,
                                       int ignore_id = 0) const {
        if (desired.width < kBrickMinWidth || desired.height < kBrickMinHeight ||
            desired.width > bounds_width || desired.height > bounds_height ||
            bounds_width <= 0 || bounds_height <= 0) {
            return std::nullopt;
        }
        if (isFree(parent_id, desired, bounds_width, bounds_height, ignore_id)) {
            return desired;
        }

        const int max_x = bounds_width - desired.width;
        const int max_y = bounds_height - desired.height;
        const int center_x = std::clamp(desired.x, 0, max_x);
        const int center_y = std::clamp(desired.y, 0, max_y);
        BrickGeometry target = desired;
        target.x = center_x;
        target.y = center_y;
        if (isFree(parent_id, target, bounds_width, bounds_height, ignore_id)) {
            return target;
        }

        // Быстрый путь для плотных раскладок: кольца вокруг целевой точки.
        // Первое кольцо, где есть свободная клетка, содержит и ближайшую:
        // все следующие кольца имеют квадрат расстояния не меньше (r+1)^2,
        // что больше максимального 2*r^2 в текущем кольце.
        constexpr long long kMaxRingChecks = 200000;
        long long checks = 0;
        bool overflow = false;
        std::optional<BrickGeometry> best;
        long long best_distance = 0;
        auto consider = [&](int x, int y) {
            if (overflow) {
                return;
            }
            if (++checks > kMaxRingChecks) {
                overflow = true;
                return;
            }
            BrickGeometry candidate = desired;
            candidate.x = x;
            candidate.y = y;
            if (!isFree(parent_id, candidate, bounds_width, bounds_height, ignore_id)) {
                return;
            }
            const long long dx = static_cast<long long>(x) - center_x;
            const long long dy = static_cast<long long>(y) - center_y;
            const long long distance = dx * dx + dy * dy;
            if (!best.has_value() || distance < best_distance ||
                (distance == best_distance &&
                 (y < best->y || (y == best->y && x < best->x)))) {
                best = candidate;
                best_distance = distance;
            }
        };

        const int max_radius = std::max(
            std::max(center_x, max_x - center_x),
            std::max(center_y, max_y - center_y));
        const auto hint_key = std::make_tuple(
            parent_id, desired.x, desired.y, desired.width, desired.height,
            bounds_width, bounds_height, ignore_id);
        int start_radius = 1;
        if (const auto hint = radius_hints_.find(hint_key);
            hint != radius_hints_.end()) {
            start_radius = std::max(1, hint->second);
        }
        for (int radius = start_radius; radius <= max_radius && !overflow; ++radius) {
            for (int x = center_x - radius; x <= center_x + radius && !overflow; ++x) {
                consider(x, center_y - radius);
                consider(x, center_y + radius);
            }
            for (int y = center_y - radius + 1;
                 y <= center_y + radius - 1 && !overflow; ++y) {
                consider(center_x - radius, y);
                consider(center_x + radius, y);
            }
            if (best.has_value()) {
                radius_hints_[hint_key] = radius;
                return best;
            }
        }
        if (!overflow) {
            radius_hints_[hint_key] = max_radius;
            return std::nullopt;
        }

        // Для огромных разреженных bounds кольца невыгодны. Точный алгоритм
        // по границам препятствий не зависит от площади и завершится быстро.
        const std::vector<BrickGeometry> occupied =
            siblingGeometries(parent_id, ignore_id);
        const auto fallback =
            nearestFreeGeometry(occupied, target, bounds_width, bounds_height);
        if (fallback.has_value()) {
            const int dx = fallback->x > center_x ? fallback->x - center_x
                                                  : center_x - fallback->x;
            const int dy = fallback->y > center_y ? fallback->y - center_y
                                                  : center_y - fallback->y;
            radius_hints_[hint_key] = std::max(dx, dy);
        } else {
            radius_hints_[hint_key] = max_radius;
        }
        return fallback;
    }

    int findEmpty(int parent_id, const BrickDraft& draft) const {
        const auto found = empty_.find(emptyBrickKey(
            parent_id, draft.geometry, draft.style, draft.command_separator));
        return found == empty_.end() ? 0 : found->second;
    }

    void updateGeometry(int id, const BrickGeometry& geometry) {
        const auto found = nodes_.find(id);
        if (found == nodes_.end()) {
            return;
        }
        IndexedBrick& node = found->second;
        if (node.snippet_id == 0) {
            empty_.erase(emptyBrickKey(node.parent_id, node.geometry,
                                       node.style, node.command_separator));
        }
        grids_[node.parent_id].update(id, geometry);
        node.geometry = geometry;
        if (node.snippet_id == 0) {
            empty_.emplace(emptyBrickKey(node.parent_id, node.geometry,
                                         node.style, node.command_separator),
                           id);
        }
    }

private:
    void addExisting(const Brick& brick) {
        IndexedBrick node;
        node.id = brick.id;
        node.parent_id = brick.parent_id;
        node.snippet_id = brick.snippet_id;
        node.geometry = brick.geometry;
        node.style = brick.style;
        node.command_separator = brick.command_separator;
        nodes_.emplace(brick.id, std::move(node));
        children_[brick.parent_id].push_back(brick.id);
        grids_[brick.parent_id].insert(brick.id, brick.geometry);
        if (brick.snippet_id == 0) {
            empty_.emplace(emptyBrickKey(brick.parent_id, brick.geometry,
                                         brick.style, brick.command_separator),
                           brick.id);
        }
        for (const Brick& child : brick.children) {
            addExisting(child);
        }
    }

    std::unordered_map<int, IndexedBrick> nodes_;
    std::unordered_map<int, std::vector<int>> children_;
    std::map<EmptyBrickKey, int> empty_;
    std::unordered_map<int, SpatialGrid> grids_;
    using HintKey = std::tuple<int, int, int, int, int, int, int, int>;
    mutable std::map<HintKey, int> radius_hints_;
};

} // namespace

ExportResult exportJson(SnippetStore& store, const std::string& path) try {
    ExportResult result;
    const std::vector<Bookmark> bookmarks = store.getBookmarks();
    if (!store.lastError().empty()) {
        result.error = store.lastError();
        return result;
    }

    int snippet_count = 0;
    std::string out = "{\n  \"format\": \"snip-snippets\",\n  \"version\": 2,\n  \"bookmarks\": [\n";
    for (std::size_t i = 0; i < bookmarks.size(); ++i) {
        const Bookmark& bookmark = bookmarks[i];
        const std::vector<Brick> bricks = store.getBrickTree(bookmark.id);
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return result;
        }
        out += "    {\"name\":" + quote(bookmark.name);
        out += ",\"color\":" + std::to_string(bookmark.color) + ",\"bricks\":[";
        for (std::size_t k = 0; k < bricks.size(); ++k) {
            if (k > 0) {
                out += ",";
            }
            out += brickJson(bricks[k], snippet_count);
        }
        out += "]}";
        out += (i + 1 < bookmarks.size()) ? ",\n" : "\n";
    }
    out += "  ]\n}\n";

    namespace fs = std::filesystem;
    const fs::path target = fs::u8path(path);
    fs::path temporary = target;
    temporary += ".tmp";
    std::error_code ec;
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file) {
        result.error = "Не удалось открыть файл для записи: " + path;
        return result;
    }
    std::string permission_error;
    if (!file::restrictToOwner(temporary.u8string(), false, permission_error)) {
        file.close();
        fs::remove(temporary, ec);
        result.error = "Не удалось ограничить права на файл экспорта: " + permission_error;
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
    if (!file::replaceAtomically(temporary.u8string(), target.u8string(), replace_error)) {
        fs::remove(temporary, ec);
        result.error = "Не удалось заменить файл " + path + ": " + replace_error;
        return result;
    }

    result.ok = true;
    result.count = snippet_count;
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
    if (version == nullptr || version->type != JsonValue::Number || version->number != 2) {
        result.error = "Неподдерживаемая версия формата JSON: ожидается 2";
        return result;
    }
    const JsonValue* bookmarks = root.get("bookmarks");
    if (bookmarks == nullptr || bookmarks->type != JsonValue::Array) {
        result.error = "В файле нет массива \"bookmarks\"";
        return result;
    }

    const bool committed = store.runInTransaction([&]() -> bool {
        const std::vector<Bookmark> existing_bookmarks = store.getBookmarks();
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return false;
        }
        std::map<std::string, int> bookmark_ids;
        std::map<int, ImportIndex> indexes;
        for (const Bookmark& bookmark : existing_bookmarks) {
            bookmark_ids[bookmark.name] = bookmark.id;
        }

        auto ensureBookmark = [&](const std::string& raw_name, std::uint32_t color, int& id) -> bool {
            id = 0;
            const std::string name = strutil::trim(raw_name);
            if (name.empty()) {
                return true;
            }
            const auto found = bookmark_ids.find(name);
            if (found != bookmark_ids.end()) {
                id = found->second;
            } else {
                id = store.addBookmark(name);
                if (id <= 0) {
                    result.error = "Не удалось создать закладку «" + name + "»: " + store.lastError();
                    return false;
                }
                bookmark_ids[name] = id;
                indexes[id] = ImportIndex();
                ++result.bookmarks_created;
            }
            if (!store.setBookmarkColor(id, color)) {
                result.error = "Не удалось сохранить цвет закладки «" + name + "»: " + store.lastError();
                return false;
            }
            return true;
        };

        struct ExistingSnippet {
            int brick_id = 0;
            int bookmark_id = 0;
        };
        std::map<std::pair<std::string, std::string>, ExistingSnippet> existing;
        auto indexTree = [&](auto&& self, const std::vector<Brick>& nodes,
                             int bookmark_id) -> void {
            for (const Brick& node : nodes) {
                if (node.snippet.has_value()) {
                    existing.emplace(std::make_pair(node.snippet->title, node.snippet->body),
                                     ExistingSnippet{node.id, bookmark_id});
                }
                self(self, node.children, bookmark_id);
            }
        };
        for (const Bookmark& bookmark : existing_bookmarks) {
            const std::vector<Brick> tree = store.getBrickTree(bookmark.id);
            if (!store.lastError().empty()) {
                result.error = store.lastError();
                return false;
            }
            indexTree(indexTree, tree, bookmark.id);
            indexes[bookmark.id].addTree(tree);
        }
        // Сниппеты без кирпича тоже участвуют в проверке дубликатов, но для
        // продолжения обхода потомков у них нет существующего узла.
        for (const Snippet& snippet : store.getAll()) {
            existing.emplace(std::make_pair(snippet.title, snippet.body), ExistingSnippet{});
        }
        if (!store.lastError().empty()) {
            result.error = store.lastError();
            return false;
        }

        // Добавляет кирпич, сохраняя исходную геометрию, если она свободна.
        // При коллизии ищет ближайшее место через индекс; если родитель мал,
        // один раз увеличивает его и повторяет размещение. Все изменения
        // выполняются в общей транзакции импорта.
        auto addBrickWithFallback = [&](ImportIndex& index, BrickDraft& draft,
                                        int parent_id) -> int {
            if (draft.geometry.width < kBrickMinWidth ||
                draft.geometry.height < kBrickMinHeight ||
                draft.geometry.width > kBrickMaxSize ||
                draft.geometry.height > kBrickMaxSize ||
                draft.style.corner_radius < 0 ||
                draft.style.corner_radius > kBrickMaxRadius) {
                return -1;
            }
            if (parent_id == 0) {
                const auto free = index.findFree(
                    0, draft.geometry, kBrickMaxCoordinate, kBrickMaxCoordinate);
                if (!free.has_value()) {
                    return -1;
                }
                draft.geometry = *free;
                return store.addBrick(draft);
            }

            const IndexedBrick* parent = index.find(parent_id);
            if (parent == nullptr) {
                return -1;
            }
            const int inner_w = parent->geometry.width - 2 * kBrickPadding;
            const int inner_h = parent->geometry.height - 2 * kBrickPadding;
            if (const auto free =
                    index.findFree(parent_id, draft.geometry, inner_w, inner_h);
                free.has_value()) {
                draft.geometry = *free;
                return store.addBrick(draft);
            }

            BrickGeometry desired = draft.geometry;
            desired.x = std::clamp(
                desired.x, 0,
                std::max(0, kBrickMaxSize - desired.width - 2 * kBrickPadding));
            desired.y = std::clamp(
                desired.y, 0,
                std::max(0, kBrickMaxSize - desired.height - 2 * kBrickPadding));
            const int needed_w = desired.x + desired.width + 2 * kBrickPadding;
            const int needed_h = desired.y + desired.height + 2 * kBrickPadding;
            if (needed_w > kBrickMaxSize || needed_h > kBrickMaxSize) {
                return -1;
            }
            BrickGeometry grown = parent->geometry;
            grown.width = std::max(grown.width, needed_w);
            grown.height = std::max(grown.height, needed_h);
            if (grown.width == parent->geometry.width &&
                grown.height == parent->geometry.height) {
                return -1;
            }

            int parent_bounds_w = kBrickMaxCoordinate;
            int parent_bounds_h = kBrickMaxCoordinate;
            if (parent->parent_id != 0) {
                const IndexedBrick* grandparent = index.find(parent->parent_id);
                if (grandparent == nullptr) {
                    return -1;
                }
                parent_bounds_w = grandparent->geometry.width - 2 * kBrickPadding;
                parent_bounds_h = grandparent->geometry.height - 2 * kBrickPadding;
            }
            if (!index.isFree(parent->parent_id, grown,
                              parent_bounds_w, parent_bounds_h, parent_id)) {
                return -1;
            }
            if (!store.setBrickGeometry(parent_id, grown)) {
                return -1;
            }
            index.updateGeometry(parent_id, grown);

            const auto free = index.findFree(
                parent_id, desired,
                grown.width - 2 * kBrickPadding,
                grown.height - 2 * kBrickPadding);
            if (!free.has_value()) {
                return -1;
            }
            draft.geometry = *free;
            return store.addBrick(draft);
        };

        for (const JsonValue& bookmark_value : bookmarks->array) {
            if (bookmark_value.type != JsonValue::Object) {
                result.error = "Элемент \"bookmarks\" должен быть объектом";
                return false;
            }
            int bookmark_id = 0;
            if (!ensureBookmark(stringField(bookmark_value, "name"), colorField(bookmark_value, "color"),
                                bookmark_id)) {
                return false;
            }
            if (bookmark_id <= 0) {
                continue;
            }
            const JsonValue* nodes = bookmark_value.get("bricks");
            if (nodes == nullptr || nodes->type != JsonValue::Array) {
                result.error = "У закладки «" + stringField(bookmark_value, "name") +
                               "» нет массива \"bricks\"";
                return false;
            }
            ImportIndex& index = indexes[bookmark_id];

            std::function<bool(const JsonValue&, int)> importBrick =
                [&](const JsonValue& value, int parent_id) -> bool {
                if (value.type != JsonValue::Object) {
                    result.error = "Кирпич должен быть объектом";
                    return false;
                }
                const JsonValue* snippet_value = value.get("snippet");
                bool has_snippet =
                    snippet_value != nullptr && snippet_value->type == JsonValue::Object;
                bool duplicate_snippet = false;
                std::string title;
                std::string body;
                std::vector<std::string> tags;
                std::pair<std::string, std::string> key;
                if (has_snippet) {
                    title = stringField(*snippet_value, "title");
                    body = stringField(*snippet_value, "body");
                    if (strutil::trim(title).empty() || body.empty() ||
                        strutil::utf8Length(title) > strutil::kMaxSnippetTitleLength ||
                        strutil::utf8Length(body) > strutil::kMaxSnippetBodyLength) {
                        // Невалидный или слишком длинный сниппет пропускаем, но
                        // сохраняем его потомков под пустым кирпичом-заглушкой.
                        ++result.skipped;
                        has_snippet = false;
                    } else {
                        key = std::make_pair(title, body);
                        if (existing.count(key) != 0) {
                            ++result.skipped;
                            duplicate_snippet = true;
                            has_snippet = false;
                        } else {
                            tags = stringArrayField(*snippet_value, "tags");
                        }
                    }
                }

                BrickDraft draft;
                draft.bookmark_id = bookmark_id;
                draft.parent_id = parent_id;
                draft.geometry = {
                    static_cast<int>(std::clamp<std::int64_t>(
                        intField(value, "x"), 0, kBrickMaxCoordinate)),
                    static_cast<int>(std::clamp<std::int64_t>(
                        intField(value, "y"), 0, kBrickMaxCoordinate)),
                    static_cast<int>(std::clamp<std::int64_t>(
                        intField(value, "width"), -kBrickMaxSize, kBrickMaxSize)),
                    static_cast<int>(std::clamp<std::int64_t>(
                        intField(value, "height"), -kBrickMaxSize, kBrickMaxSize))};
                draft.style.color = colorField(value, "color");
                draft.style.corner_radius = static_cast<int>(std::clamp<std::int64_t>(
                    intField(value, "corner_radius", 8), -kBrickMaxRadius, kBrickMaxRadius));
                draft.style.comment = stringField(value, "comment");
                if (strutil::utf8Length(draft.style.comment) >
                    strutil::kMaxBrickCommentLength) {
                    result.error = "Комментарий кирпича длиннее 1024 символов";
                    return false;
                }
                const JsonValue* separator = value.get("command_separator");
                draft.command_separator =
                    separator != nullptr && separator->type == JsonValue::String
                        ? separator->string
                        : std::string(" ");
                if (has_snippet) {
                    draft.title = title;
                    draft.body = body;
                    draft.tags = std::move(tags);
                    draft.use_count = static_cast<int>(std::clamp<std::int64_t>(
                        intField(*snippet_value, "use_count"), 0, std::numeric_limits<int>::max()));
                    draft.created_at = intField(*snippet_value, "created_at");
                    draft.last_used = intField(*snippet_value, "last_used");
                }
                int brick_id = 0;
                if (duplicate_snippet) {
                    const auto found = existing.find(key);
                    if (found != existing.end() && found->second.brick_id > 0 &&
                        found->second.bookmark_id == bookmark_id) {
                        // Дубликат в той же закладке: продолжаем обход его детей,
                        // чтобы новые потомки не потерялись.
                        brick_id = found->second.brick_id;
                    }
                }
                if (brick_id == 0 && !has_snippet) {
                    brick_id = index.findEmpty(parent_id, draft);
                }
                if (brick_id == 0) {
                    brick_id = addBrickWithFallback(index, draft, parent_id);
                    if (brick_id <= 0) {
                        result.error = "Не удалось добавить кирпич: " + store.lastError();
                        return false;
                    }
                    index.addNew(brick_id, draft, has_snippet ? 1 : 0);
                }
                if (has_snippet) {
                    existing[key] = ExistingSnippet{brick_id, bookmark_id};
                    ++result.added;
                }
                if (const JsonValue* children = value.get("children");
                    children != nullptr && children->type == JsonValue::Array) {
                    for (const JsonValue& child : children->array) {
                        if (!importBrick(child, brick_id)) {
                            return false;
                        }
                    }
                }
                return true;
            };

            for (const JsonValue& node : nodes->array) {
                if (!importBrick(node, 0)) {
                    return false;
                }
            }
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
