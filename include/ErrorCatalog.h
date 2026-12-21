// snip — каталог ошибок: стабильные коды и локализованные сообщения.
//
// Формат кода: SCNN, где S — серьёзность, C — блок приложения, NN — номер
// ошибки внутри блока. Например, 1100: severity=1, block=1 (UI), number=0.

#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace errors {

// 1 — обычная ошибка операции, 2 — критическая ошибка запуска/подсистемы.
// Блоки: 0 — core, 1 — UI, 2 — storage, 3 — platform/API,
//       4 — import/export, 5 — localization.
struct Entry {
    int id = 0;
    int code = 0;
    std::string name;
    std::string msg;

    int severity() const noexcept { return code / 1000; }
    int block() const noexcept { return (code / 100) % 10; }
    int number() const noexcept { return code % 100; }
};

void to_json(nlohmann::json& json, const Entry& entry);
void from_json(const nlohmann::json& json, Entry& entry);

// Набор ошибок одного языка. Порядок entries() совпадает с порядком в JSON.
class Catalog {
public:
    void clear();
    bool add(Entry entry, std::string& error);

    const Entry* find(int code) const noexcept;
    const Entry* find(std::string_view name) const noexcept;
    const char* message(std::string_view name) const noexcept;
    int code(std::string_view name) const noexcept;

    const std::vector<Entry>& entries() const noexcept { return entries_; }

private:
    std::vector<Entry> entries_;
    std::map<int, std::size_t> by_code_;
    std::unordered_map<std::string, std::size_t> by_name_;
};

} // namespace errors