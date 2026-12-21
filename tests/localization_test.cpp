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

    // Каталог ошибок загружается из того же языкового файла.
    CHECK(catalog.errorCode("unknown_error") == 1000);
    CHECK(catalog.errorCode("setting_save_failed") == 1100);
    CHECK(catalog.error(1100) != nullptr);
    CHECK(catalog.error(1100)->name == "setting_save_failed");
    CHECK(std::strcmp(catalog.errorText("setting_save_failed"),
                      "Failed to save setting %s: %s") == 0);
    CHECK(std::strcmp(catalog.errorText("missing_error"), "missing_error") == 0);
    CHECK(catalog.error(2200) != nullptr);
    CHECK(catalog.error(2200)->severity() == 2);
    CHECK(catalog.error(2200)->block() == 2);
    CHECK(catalog.error(2200)->number() == 0);

    CHECK(catalog.select("ru", error));
    CHECK(std::strcmp(catalog.errorText("setting_save_failed"),
                      "Не удалось сохранить настройку %s: %s") == 0);

    // Структура каталога ошибок en/ru должна совпадать: id, code и name.
    localization::Catalog en;
    localization::Catalog ru;
    en.discover(languages_dir);
    ru.discover(languages_dir);
    CHECK(en.select("en", error));
    CHECK(ru.select("ru", error));
    const auto& en_errors = en.errorCatalog().entries();
    const auto& ru_errors = ru.errorCatalog().entries();
    CHECK(!en_errors.empty());
    CHECK(en_errors.size() == ru_errors.size());
    for (std::size_t i = 0; i < en_errors.size() && i < ru_errors.size(); ++i) {
        CHECK(en_errors[i].id == ru_errors[i].id);
        CHECK(en_errors[i].code == ru_errors[i].code);
        CHECK(en_errors[i].name == ru_errors[i].name);
        CHECK(!en_errors[i].msg.empty() && !ru_errors[i].msg.empty());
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
    localization::Catalog added;
    added.discover(temp_dir);
    CHECK(containsLanguage(added.languages(), "xx", "Test language"));
    CHECK(added.languages().size() == 2); // xx + встроенный английский
    CHECK(added.select("xx", error));
    CHECK(std::strcmp(added.text("File"), "Datei") == 0);
    CHECK(std::strcmp(added.text("Exit"), "Exit") == 0); // нет перевода — английский оригинал
    CHECK(std::strcmp(added.errorText("missing_error"), "missing_error") == 0);
    fs::remove_all(temp_dir, ec);

    if (failures == 0) {
        std::printf("Localization: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "Localization: FAILED (%d из %d)\n", failures, checks);
    return 1;
}
