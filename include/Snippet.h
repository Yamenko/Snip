// snip — менеджер сниппетов.
// Модель данных: один сниппет (команда) с тегами и статистикой использования.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct Snippet {
    int id = 0;                            // Первичный ключ в таблице snippets (0 — ещё не сохранён)
    std::string title;                     // Название сниппета
    std::string body;                      // Тело команды (то, что копируется в буфер обмена)
    std::vector<std::string> tags;         // Теги сниппета (без пустых и дубликатов)
    int use_count = 0;                     // Сколько раз сниппет копировали
    std::int64_t created_at = 0;           // Unix-время создания (секунды)
    std::int64_t last_used = 0;            // Unix-время последнего использования (0 — ещё не использовался)
};

// Закладка — именованная коллекция сниппетов (вкладка сверху, как в VS Code).
struct Bookmark {
    int id = 0;
    std::string name;
    std::uint32_t color = 0;     // 0 — цвет темы
    std::int64_t deleted_at = 0; // 0 — активна, иначе время мягкого удаления
};

// Запись журнала (таблица logs) для страницы «О программе → Логи».
struct LogEntry {
    int id = 0;
    std::int64_t created_at = 0; // Unix-время события в миллисекундах
    std::string level;           // "INFO" или "ERROR"
    std::string action;          // код операции: copy, add, update, delete, bookmark, settings, app...
    std::string message;         // текст события (для ошибок — с описанием ошибки)
    bool is_error = false;       // удобный флаг для фильтрации
};
