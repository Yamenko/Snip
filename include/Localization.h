// snip — загрузка языковых файлов, строк интерфейса и каталога ошибок.

#pragma once

#include "ErrorCatalog.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace localization {

struct Language {
    std::string code;                 // имя файла без расширения: ru, en, ...
    std::string name;                 // самоназвание языка из поля "language"
    std::filesystem::path file;       // пусто для встроенного fallback-английского
};

// Набор языков из каталога. Ключи файла — английские исходные строки;
// отсутствующий перевод приводит к показу английской исходной строки.
class Catalog final {
public:
    // Сканирует <directory>/*.json. Всегда оставляет доступным английский fallback.
    void discover(const std::filesystem::path& directory);
    // Загружает перевод и его errors[]. При ошибке текущий язык не меняется.
    bool select(const std::string& language_code, std::string& error);

    const std::vector<Language>& languages() const noexcept { return languages_; }
    const std::string& code() const noexcept { return current_code_; }
    const char* text(const char* source) const noexcept;

    const errors::Catalog& errorCatalog() const noexcept { return errors_; }
    const errors::Entry* error(int code) const noexcept { return errors_.find(code); }
    const errors::Entry* error(const char* name) const noexcept;
    const char* errorText(const char* name) const noexcept;
    int errorCode(const char* name) const noexcept;

private:
    std::vector<Language> languages_;
    std::string current_code_ = "en";
    std::map<std::string, std::string, std::less<>> strings_;
    errors::Catalog errors_;
};

// Каталог langs рядом с исполняемым файлом.
std::filesystem::path defaultDirectory();

} // namespace localization
