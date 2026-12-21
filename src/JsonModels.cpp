// snip — преобразование JSON ↔ Snippet/Brick и архивных структур.

#include "JsonModels.h"

#include "Json.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using json::Json;

const Json* member(const Json& object, const char* key) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &*found;
}

std::string stringField(const Json& object, const char* key) {
    const Json* value = member(object, key);
    return value != nullptr && value->is_string() ? value->get<std::string>() : std::string();
}

std::int64_t intField(const Json& object, const char* key, std::int64_t fallback = 0) {
    const Json* value = member(object, key);
    if (value == nullptr || !value->is_number_integer()) {
        return fallback;
    }
    try {
        if (value->is_number_unsigned()) {
            const auto number = value->get<std::uint64_t>();
            return number > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                       ? std::numeric_limits<std::int64_t>::max()
                       : static_cast<std::int64_t>(number);
        }
        return value->get<std::int64_t>();
    } catch (const nlohmann::json::exception&) {
        return fallback;
    }
}

std::uint32_t colorField(const Json& object, const char* key) {
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(
        intField(object, key, 0), 0, static_cast<std::int64_t>(0xFFFFFFFFu)));
}

int clampedInt(const Json& object, const char* key, int fallback, int low, int high) {
    return static_cast<int>(std::clamp<std::int64_t>(intField(object, key, fallback), low, high));
}

} // namespace

void to_json(nlohmann::json& json, const Snippet& snippet) {
    json = nlohmann::json{{"title", snippet.title},
                          {"body", snippet.body},
                          {"tags", snippet.tags},
                          {"use_count", snippet.use_count},
                          {"created_at", snippet.created_at},
                          {"last_used", snippet.last_used}};
}

void from_json(const nlohmann::json& json, Snippet& snippet) {
    if (!json.is_object()) {
        throw std::runtime_error("Сниппет должен быть объектом");
    }
    snippet.title = stringField(json, "title");
    snippet.body = stringField(json, "body");
    snippet.tags.clear();
    if (const Json* tags = member(json, "tags"); tags != nullptr && tags->is_array()) {
        for (const Json& tag : *tags) {
            if (tag.is_string()) {
                std::string value = tag.get<std::string>();
                if (!value.empty()) {
                    snippet.tags.push_back(std::move(value));
                }
            }
        }
    }
    snippet.use_count = static_cast<int>(std::clamp<std::int64_t>(
        intField(json, "use_count", 0), 0, std::numeric_limits<int>::max()));
    snippet.created_at = intField(json, "created_at", 0);
    snippet.last_used = intField(json, "last_used", 0);
}

void to_json(nlohmann::json& json, const Brick& brick) {
    json = nlohmann::json{{"position", brick.position},
                          {"x", brick.geometry.x},
                          {"y", brick.geometry.y},
                          {"width", brick.geometry.width},
                          {"height", brick.geometry.height},
                          {"color", brick.style.color},
                          {"corner_radius", brick.style.corner_radius},
                          {"comment", brick.style.comment},
                          {"command_separator", brick.command_separator}};
    if (brick.snippet.has_value()) {
        json["snippet"] = *brick.snippet;
    }
    json["children"] = brick.children;
}

void from_json(const nlohmann::json& json, Brick& brick) {
    if (!json.is_object()) {
        throw std::runtime_error("Кирпич должен быть объектом");
    }
    brick.position = clampedInt(json, "position", 0, 0, std::numeric_limits<int>::max());
    brick.geometry.x = clampedInt(json, "x", 0, 0, kBrickMaxCoordinate);
    brick.geometry.y = clampedInt(json, "y", 0, 0, kBrickMaxCoordinate);
    brick.geometry.width = clampedInt(json, "width", 0, -kBrickMaxSize, kBrickMaxSize);
    brick.geometry.height = clampedInt(json, "height", 0, -kBrickMaxSize, kBrickMaxSize);
    brick.style.color = colorField(json, "color");
    brick.style.corner_radius =
        clampedInt(json, "corner_radius", 8, -kBrickMaxRadius, kBrickMaxRadius);
    brick.style.comment = stringField(json, "comment");
    const Json* separator = member(json, "command_separator");
    brick.command_separator = separator != nullptr && separator->is_string()
                                  ? separator->get<std::string>()
                                  : std::string(" ");

    brick.snippet.reset();
    if (const Json* snippet = member(json, "snippet");
        snippet != nullptr && snippet->is_object()) {
        brick.snippet = snippet->get<Snippet>();
    }
    brick.children.clear();
    if (const Json* children = member(json, "children");
        children != nullptr && children->is_array()) {
        brick.children.reserve(children->size());
        for (const Json& child : *children) {
            brick.children.push_back(child.get<Brick>());
        }
    }
}

namespace transfer {

void to_json(nlohmann::json& json, const BookmarkArchive& bookmark) {
    json = nlohmann::json{{"name", bookmark.name},
                          {"color", bookmark.color},
                          {"bricks", bookmark.bricks}};
}

void from_json(const nlohmann::json& json, BookmarkArchive& bookmark) {
    if (!json.is_object()) {
        throw std::runtime_error("Элемент \"bookmarks\" должен быть объектом");
    }
    bookmark.name = stringField(json, "name");
    bookmark.color = colorField(json, "color");
    const Json* bricks = member(json, "bricks");
    if (bricks == nullptr || !bricks->is_array()) {
        throw std::runtime_error("У закладки «" + bookmark.name + "» нет массива \"bricks\"");
    }
    bookmark.bricks = bricks->get<std::vector<Brick>>();
}

void to_json(nlohmann::json& json, const Document& document) {
    json = nlohmann::json{{"format", document.format},
                          {"version", document.version},
                          {"bookmarks", document.bookmarks}};
}

void from_json(const nlohmann::json& json, Document& document) {
    if (!json.is_object()) {
        throw std::runtime_error("Корень JSON должен быть объектом");
    }
    document.format = stringField(json, "format");
    document.version = intField(json, "version", 0);
    const Json* bookmarks = member(json, "bookmarks");
    if (bookmarks == nullptr || !bookmarks->is_array()) {
        throw std::runtime_error("В файле нет массива \"bookmarks\"");
    }
    document.bookmarks = bookmarks->get<std::vector<BookmarkArchive>>();
}

} // namespace transfer