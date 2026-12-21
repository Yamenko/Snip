// snip — строгий разбор JSON: лимиты и проверки, общие для импорта и языков.

#include "Json.h"

#include <limits>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace json {
namespace {

bool isValidUtf8Impl(std::string_view text) {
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

// nlohmann копирует callback в std::function, поэтому состояние должно быть общим.
class StrictCallback {
public:
    StrictCallback() : state_(std::make_shared<State>()) {}

    bool operator()(int depth, nlohmann::json::parse_event_t event, Json& parsed) {
        if (state_->failed) {
            return false;
        }
        if (depth > kMaxJsonDepth) {
            return fail("Слишком большая вложенность JSON");
        }
        switch (event) {
            case nlohmann::json::parse_event_t::object_start:
                if (!countNode()) {
                    return false;
                }
                state_->objects.emplace_back();
                break;
            case nlohmann::json::parse_event_t::object_end:
                if (!state_->objects.empty()) {
                    state_->objects.pop_back();
                }
                break;
            case nlohmann::json::parse_event_t::array_start:
                if (!countNode()) {
                    return false;
                }
                break;
            case nlohmann::json::parse_event_t::key:
                if (!countNode()) {
                    return false;
                }
                if (state_->objects.empty()) {
                    return fail("Ключ JSON вне объекта");
                }
                if (!state_->objects.back().insert(parsed.get<std::string>()).second) {
                    return fail("Повторяющийся ключ объекта JSON");
                }
                break;
            case nlohmann::json::parse_event_t::value:
                if (parsed.is_number_float()) {
                    return fail("Дробные числа не поддерживаются");
                }
                if (parsed.is_number_unsigned() &&
                    parsed.get<std::uint64_t>() >
                        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                    return fail("Целое число вне диапазона int64");
                }
                if (!countNode()) {
                    return false;
                }
                break;
            default:
                break;
        }
        return true;
    }

    const std::string& error() const noexcept { return state_->error; }

private:
    struct State {
        std::size_t nodes = 0;
        bool failed = false;
        std::string error;
        std::vector<std::unordered_set<std::string>> objects;
    };

    bool countNode() {
        ++state_->nodes;
        return state_->nodes <= kMaxJsonNodes || fail("Слишком много элементов JSON");
    }

    bool fail(const char* message) {
        if (state_->error.empty()) {
            state_->error = message;
        }
        state_->failed = true;
        return false;
    }

    std::shared_ptr<State> state_;
};

} // namespace

bool isValidUtf8(std::string_view text) {
    return isValidUtf8Impl(text);
}

bool parse(const std::string& text, Json& out, std::string& error) {
    error.clear();
    std::string_view input(text);
    if (input.size() >= 3 && static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
        input.remove_prefix(3);
    }
    if (!isValidUtf8(input)) {
        error = "JSON содержит невалидный UTF-8";
        return false;
    }

    StrictCallback callback;
    try {
        out = Json::parse(input, callback);
    } catch (const nlohmann::json::exception& e) {
        error = callback.error().empty() ? e.what() : callback.error();
        return false;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
    if (!callback.error().empty()) {
        error = callback.error();
        return false;
    }
    return true;
}

} // namespace json