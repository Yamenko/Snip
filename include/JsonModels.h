// snip — JSON-представление существующих моделей Snippet/Brick.
// Импорт и экспорт работают со структурами, а не с ручным обходом DOM.

#pragma once

#include "Transfer.h"

#include <nlohmann/json.hpp>

void to_json(nlohmann::json& json, const Snippet& snippet);
void from_json(const nlohmann::json& json, Snippet& snippet);

void to_json(nlohmann::json& json, const Brick& brick);
void from_json(const nlohmann::json& json, Brick& brick);

namespace transfer {

void to_json(nlohmann::json& json, const BookmarkArchive& bookmark);
void from_json(const nlohmann::json& json, BookmarkArchive& bookmark);

void to_json(nlohmann::json& json, const Document& document);
void from_json(const nlohmann::json& json, Document& document);

} // namespace transfer