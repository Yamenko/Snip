// snip — тесты каталога языков и JSON-файлов переводов.

#include "Localization.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

int checks = 0;
int failures = 0;

#define CHECK(condition)                                                           \
    do {                                                                           \
        ++checks;                                                                  \
        if (!(condition)) {                                                        \
            ++failures;                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                          \
    } while (false)

bool containsLanguage(const std::vector<localization::Language>& languages,
                      const std::string& code, const std::string& name) {
    for (const localization::Language& language : languages) {
        if (language.code == code && language.name == name) {
            return true;
        }
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path languages_dir = argc > 1 ? fs::path(argv[1]) : fs::path("langs");

    localization::Catalog catalog;
    catalog.discover(languages_dir);
    CHECK(containsLanguage(catalog.languages(), "ru", "Русский"));
    CHECK(containsLanguage(catalog.languages(), "en", "English"));

    // Английский — базовый язык и fallback до выбора перевода.
    CHECK(catalog.code() == "en");
    CHECK(std::strcmp(catalog.text("File"), "File") == 0);

    std::string error;
    CHECK(catalog.select("ru", error));
    CHECK(catalog.code() == "ru");
    CHECK(std::strcmp(catalog.text("File"), "Файл") == 0);
    CHECK(std::strcmp(catalog.text("Settings"), "Настройки") == 0);
    CHECK(std::strcmp(catalog.text("Unknown source string"), "Unknown source string") == 0);

    // Ошибка выбора не должна сбрасывать уже загруженный перевод.
    CHECK(!catalog.select("missing", error));
    CHECK(!error.empty());
    CHECK(catalog.code() == "ru");
    CHECK(std::strcmp(catalog.text("File"), "Файл") == 0);
    CHECK(catalog.select("en", error));
    CHECK(std::strcmp(catalog.text("File"), "File") == 0);

    // Сообщения журнала лежат в отдельном подкаталоге logs и подключаются
    // к выбранному языку, не попадая в список языков.
    if (fs::exists(languages_dir / "logs" / "ru.json")) {
        localization::Catalog logs;
        logs.discover(languages_dir);
        CHECK(logs.select("ru", error));
        CHECK(std::strcmp(logs.text("Application started"), "Запуск snip") == 0);
        CHECK(std::strcmp(logs.text("app"), "Приложение") == 0);
        CHECK(logs.select("en", error));
        CHECK(std::strcmp(logs.text("Application started"), "Application started") == 0);
        CHECK(std::strcmp(logs.text("app"), "Application") == 0);
    }

    // Новый язык добавляется отдельным файлом и находится без пересборки.
    const fs::path temp_dir = fs::temp_directory_path() / "snip_localization_test";
    std::error_code ec;
    fs::remove_all(temp_dir, ec);
    fs::create_directories(temp_dir, ec);
    {
        std::ofstream file(temp_dir / "xx.json", std::ios::binary | std::ios::trunc);
        file << "\xEF\xBB\xBF" << R"({"language":"Test language","strings":{"File":"Datei","Settings":"Einstellungen"}})";
    }
    fs::create_directories(temp_dir / "logs", ec);
    {
        std::ofstream file(temp_dir / "logs" / "xx.json", std::ios::binary | std::ios::trunc);
        file << R"({"language":"Test language","strings":{"Log message":"Log-Nachricht"}})";
    }
    localization::Catalog added;
    added.discover(temp_dir);
    CHECK(containsLanguage(added.languages(), "xx", "Test language"));
    CHECK(added.languages().size() == 2); // xx + встроенный английский, без logs/*.json
    CHECK(added.select("xx", error));
    CHECK(std::strcmp(added.text("File"), "Datei") == 0);
    CHECK(std::strcmp(added.text("Log message"), "Log-Nachricht") == 0);
    CHECK(std::strcmp(added.text("Exit"), "Exit") == 0); // нет перевода — английский оригинал
    fs::remove_all(temp_dir, ec);

    if (failures == 0) {
        std::printf("Localization: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "Localization: FAILED (%d из %d)\n", failures, checks);
    return 1;
}
