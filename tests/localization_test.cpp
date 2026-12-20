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

    std::string error;
    CHECK(catalog.select("en", error));
    CHECK(catalog.code() == "en");
    CHECK(std::strcmp(catalog.text("Файл"), "File") == 0);
    CHECK(std::strcmp(catalog.text("Свойства…"), "Properties…") == 0);
    CHECK(std::string_view(catalog.text("Удалить закладку «%s»?\nЗакладка и её кирпичи будут помещены в «Удалённые»."))
              .find('\n') != std::string_view::npos);
    CHECK(std::strcmp(catalog.text("Неизвестная строка"), "Неизвестная строка") == 0);

    // Ошибка выбора не должна сбрасывать уже загруженный язык.
    CHECK(!catalog.select("missing", error));
    CHECK(!error.empty());
    CHECK(catalog.code() == "en");
    CHECK(std::strcmp(catalog.text("Настройки"), "Settings") == 0);

    // Новый язык добавляется отдельным файлом и находится без пересборки.
    const fs::path temp_dir = fs::temp_directory_path() / "snip_localization_test";
    std::error_code ec;
    fs::remove_all(temp_dir, ec);
    fs::create_directories(temp_dir, ec);
    {
        std::ofstream file(temp_dir / "xx.json", std::ios::binary | std::ios::trunc);
        file << "\xEF\xBB\xBF" << R"({"language":"Test language","strings":{"Файл":"Datei","Настройки":"Einstellungen"}})";
    }
    localization::Catalog added;
    added.discover(temp_dir);
    CHECK(containsLanguage(added.languages(), "xx", "Test language"));
    CHECK(added.select("xx", error));
    CHECK(std::strcmp(added.text("Файл"), "Datei") == 0);
    CHECK(std::strcmp(added.text("Выход"), "Выход") == 0); // нет перевода — исходная строка
    fs::remove_all(temp_dir, ec);

    if (failures == 0) {
        std::printf("Localization: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "Localization: FAILED (%d из %d)\n", failures, checks);
    return 1;
}
