// snip — загрузка языковых файлов и перевод строк интерфейса.

#pragma once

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
    // Загружает перевод. При ошибке текущий язык и его строки не меняются.
    bool select(const std::string& language_code, std::string& error);

    const std::vector<Language>& languages() const noexcept { return languages_; }
    const std::string& code() const noexcept { return current_code_; }
    const char* text(const char* source) const noexcept;

private:
    std::vector<Language> languages_;
    std::string current_code_ = "en";
    std::filesystem::path directory_;
    std::map<std::string, std::string, std::less<>> strings_;
};

// Каталог langs рядом с исполняемым файлом.
std::filesystem::path defaultDirectory();

} // namespace localization
