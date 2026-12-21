// snip — тесты строгого JSON-профиля и каталога ошибок.

#include "ErrorCatalog.h"
#include "Json.h"

#include <cstdio>
#include <string>

namespace {

int checks = 0;
int failures = 0;

#define CHECK(condition)                                                       \
    do {                                                                       \
        ++checks;                                                              \
        if (!(condition)) {                                                    \
            ++failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,       \
                         #condition);                                           \
        }                                                                      \
    } while (false)

} // namespace

int main() {
    {
        json::Json value;
        std::string error;
        CHECK(json::parse("{\"a\":[1,true,null,\"text\"]}", value, error));
        CHECK(value.at("a").at(0).get<int>() == 1);
        CHECK(error.empty());
    }
    {
        json::Json value;
        std::string error;
        CHECK(json::parse("\xEF\xBB\xBF{\"a\":1}", value, error));
        CHECK(value.at("a").get<int>() == 1);
    }
    {
        json::Json value;
        std::string error;
        CHECK(!json::parse("{\"a\":1,\"a\":2}", value, error));
        CHECK(error.find("Повторяющийся") != std::string::npos);
    }
    {
        json::Json value;
        std::string error;
        CHECK(!json::parse("{\"a\":1.5}", value, error));
        CHECK(error.find("Дробные") != std::string::npos);
    }
    {
        json::Json value;
        std::string error;
        CHECK(!json::parse("{\"a\":18446744073709551615}", value, error));
        CHECK(error.find("int64") != std::string::npos);
    }
    {
        json::Json value;
        std::string error;
        const std::string invalid_utf8 = "{\"a\":\"\xC0\xAF\"}";
        CHECK(!json::parse(invalid_utf8, value, error));
        CHECK(error.find("UTF-8") != std::string::npos);
    }
    {
        json::Json value;
        std::string error;
        CHECK(!json::parse("{} trailing", value, error));
        CHECK(!error.empty());
    }
    {
        json::Json value;
        std::string error;
        const std::string deep = std::string(66, '[') + "0" + std::string(66, ']');
        CHECK(!json::parse(deep, value, error));
        CHECK(!error.empty());
    }
    {
        errors::Catalog catalog;
        std::string error;
        CHECK(catalog.add({1, 1000, "unknown_error", "Unknown"}, error));
        CHECK(catalog.add({2, 1100, "ui_error", "UI error"}, error));
        CHECK(catalog.find(1000) != nullptr);
        CHECK(catalog.find("ui_error") != nullptr);
        CHECK(catalog.code("ui_error") == 1100);
        CHECK(!catalog.add({3, 1100, "duplicate_code", "Duplicate"}, error));
        CHECK(!catalog.add({3, 1101, "ui_error", "Duplicate"}, error));
        CHECK(!catalog.add({4, 1102, "bad_id", "Bad id"}, error));
        CHECK(!catalog.add({3, 999, "bad_code", "Bad code"}, error));
    }

    if (failures == 0) {
        std::printf("JSON: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "JSON: FAILED (%d из %d)\n", failures, checks);
    return 1;
}