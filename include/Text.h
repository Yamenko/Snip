// snip — небольшие общие операции над строками.

#pragma once

#include <charconv>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace strutil {

// Лимиты пользовательских полей. Это ограничение прототипа, а не схемы БД:
// SQLite хранит TEXT произвольной длины, поэтому проверка выполняется в коде.
inline constexpr std::size_t kMaxSnippetTitleLength = 256;
inline constexpr std::size_t kMaxSnippetBodyLength = 2048;
inline constexpr std::size_t kMaxBrickCommentLength = 1024;

// Количество Unicode code points в UTF-8. Для невалитной последовательности
// каждый байт, не являющийся continuation-байтом, считается отдельным символом.
inline std::size_t utf8Length(std::string_view value) {
    std::size_t length = 0;
    for (const unsigned char byte : value) {
        if ((byte & 0xC0u) != 0x80u) {
            ++length;
        }
    }
    return length;
}

// Префикс не длиннее max_length code points, не разрывая UTF-8 последовательность.
inline std::string utf8Prefix(std::string_view value, std::size_t max_length) {
    std::size_t length = 0;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto byte = static_cast<unsigned char>(value[i]);
        if ((byte & 0xC0u) == 0x80u) {
            continue;
        }
        if (length == max_length) {
            return std::string(value.substr(0, i));
        }
        ++length;
    }
    return std::string(value);
}

inline std::string trim(std::string_view value) {
    const auto begin = value.find_first_not_of(" \t\n\r\f\v");
    if (begin == std::string_view::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\n\r\f\v");
    return std::string(value.substr(begin, end - begin + 1));
}

// Форматирование коротких сообщений через snprintf. Строки передавать через
// c_str(): функция не знает их тип и не может преобразовать std::string сама.
template <typename... Args>
std::string format(const char* pattern, Args... args) {
    const int size = std::snprintf(nullptr, 0, pattern, args...);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    std::snprintf(out.data(), static_cast<std::size_t>(size) + 1, pattern, args...);
    return out;
}

inline bool parseInt(std::string_view value, int& result) {
    if (value.empty()) {
        return false;
    }
    int parsed = 0;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (ec != std::errc() || end != value.data() + value.size()) {
        return false;
    }
    result = parsed;
    return true;
}

} // namespace strutil
