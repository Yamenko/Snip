// snip — строгий профиль JSON поверх nlohmann/json.
// Импорт и языковые файлы используют только целые числа, без duplicate keys,
// с ограничением глубины/узлов и проверкой UTF-8.

#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace json {

using Json = nlohmann::json;

inline constexpr std::size_t kMaxJsonNodes = 1000000;
inline constexpr int kMaxJsonDepth = 64;

bool isValidUtf8(std::string_view text);

// Разбирает один JSON-документ. При ошибке возвращает false и заполняет error.
bool parse(const std::string& text, Json& out, std::string& error);

} // namespace json
