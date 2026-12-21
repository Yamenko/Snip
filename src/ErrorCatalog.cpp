// snip — загрузка и проверка каталога ошибок.

#include "ErrorCatalog.h"

#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace errors {
namespace {

int readIntField(const nlohmann::json& json, const char* key) {
    const auto& value = json.at(key);
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
            throw std::out_of_range(std::string("поле ") + key + " вне диапазона int");
        }
        return static_cast<int>(number);
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number < std::numeric_limits<int>::min() ||
            number > std::numeric_limits<int>::max()) {
            throw std::out_of_range(std::string("поле ") + key + " вне диапазона int");
        }
        return static_cast<int>(number);
    }
    throw std::runtime_error(std::string("поле ") + key + " должно быть целым числом");
}

} // namespace

void to_json(nlohmann::json& json, const Entry& entry) {
    json = nlohmann::json{{"id", entry.id},
                          {"code", entry.code},
                          {"name", entry.name},
                          {"msg", entry.msg}};
}

void from_json(const nlohmann::json& json, Entry& entry) {
    entry.id = readIntField(json, "id");
    entry.code = readIntField(json, "code");
    entry.name = json.at("name").get<std::string>();
    entry.msg = json.at("msg").get<std::string>();
}

void Catalog::clear() {
    entries_.clear();
    by_code_.clear();
    by_name_.clear();
}

bool Catalog::add(Entry entry, std::string& error) {
    const std::size_t index = entries_.size();
    if (entry.id != static_cast<int>(index) + 1) {
        error = "id ошибок должны идти подряд с 1 (позиция " +
                std::to_string(index + 1) + ")";
        return false;
    }
    if (entry.code < 1000 || entry.code > 9999) {
        error = "код ошибки должен быть четырёхзначным: " + entry.name;
        return false;
    }
    if (entry.name.empty()) {
        error = "пустое имя ошибки с кодом " + std::to_string(entry.code);
        return false;
    }
    if (entry.msg.empty()) {
        error = "пустое сообщение ошибки " + entry.name;
        return false;
    }
    if (by_code_.count(entry.code) != 0) {
        error = "повторяющийся код ошибки " + std::to_string(entry.code);
        return false;
    }
    if (by_name_.count(entry.name) != 0) {
        error = "повторяющееся имя ошибки " + entry.name;
        return false;
    }
    by_code_.emplace(entry.code, index);
    by_name_.emplace(entry.name, index);
    entries_.push_back(std::move(entry));
    return true;
}

const Entry* Catalog::find(int code) const noexcept {
    const auto found = by_code_.find(code);
    return found == by_code_.end() ? nullptr : &entries_[found->second];
}

const Entry* Catalog::find(std::string_view name) const noexcept {
    const auto found = by_name_.find(std::string(name));
    return found == by_name_.end() ? nullptr : &entries_[found->second];
}

const char* Catalog::message(std::string_view name) const noexcept {
    const Entry* entry = find(name);
    return entry != nullptr ? entry->msg.c_str() : nullptr;
}

int Catalog::code(std::string_view name) const noexcept {
    const Entry* entry = find(name);
    return entry != nullptr ? entry->code : 0;
}

} // namespace errors