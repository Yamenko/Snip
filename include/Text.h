// snip — небольшие общие операции над строками.

#pragma once

#include <charconv>
#include <string>
#include <string_view>

namespace strutil {

inline std::string trim(std::string_view value) {
    const auto begin = value.find_first_not_of(" \t\n\r\f\v");
    if (begin == std::string_view::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(" \t\n\r\f\v");
    return std::string(value.substr(begin, end - begin + 1));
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
