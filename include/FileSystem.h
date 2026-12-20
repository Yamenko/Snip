// snip — файловые утилиты: UTF-8 пути данных и атомарная замена файла.

#pragma once

#include <string>

namespace file {

// Путь к пользовательской БД: XDG_DATA_HOME/~/.local/share на Unix,
// %LOCALAPPDATA%/%APPDATA% на Windows. Результат всегда в UTF-8.
std::string defaultDatabasePath();

// Атомарно заменяет target файлом source. Пути задаются в UTF-8.
// При ошибке возвращает false и заполняет error.
bool replaceAtomically(const std::string& source, const std::string& target, std::string& error);

} // namespace file
