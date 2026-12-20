// snip — менеджер сниппетов.
// SnippetStore — обёртка над SQLite3: схема, CRUD, теги, статистика использования.
// Не зависит от UI: хранилище можно использовать и тестировать отдельно.

#pragma once

#include "Snippet.h"

#include <functional>
#include <string>
#include <vector>

struct sqlite3; // sqlite3.h подключается только в .cpp

class SnippetStore {
public:
    SnippetStore() = default;
    ~SnippetStore();
    SnippetStore(const SnippetStore&) = delete;
    SnippetStore& operator=(const SnippetStore&) = delete;

    bool init(const std::string& db_path);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    // Выполняет work как одну транзакцию. Вызовы методов записи внутри work
    // участвуют в ней; false или исключение откатывает все изменения.
    bool runInTransaction(const std::function<bool()>& work);

    // CRUD. add() возвращает id или -1; остальные — true/false.
    // bookmark_id > 0 — сразу привязать новый сниппет к закладке (в той же транзакции).
    int add(const std::string& title, const std::string& body,
            const std::vector<std::string>& tags, int bookmark_id = 0);
    bool update(int id, const std::string& title, const std::string& body, const std::vector<std::string>& tags);
    bool remove(int id);
    bool incrementUse(int id);
    // Ручной порядок сниппетов в закладке: ids задают порядок сверху вниз.
    bool reorderBookmark(int bookmark_id, const std::vector<int>& snippet_ids);
    // Привязать существующий сниппет к закладке (используется импортом).
    bool linkBookmark(int bookmark_id, int snippet_id);
    // Восстановить статистику сниппета (используется импортом).
    bool setSnippetStats(int snippet_id, int use_count, std::int64_t created_at, std::int64_t last_used);

    // Закладки (именованные коллекции). Последнюю закладку удалить нельзя;
    // при удалении закладки её сниппеты переносятся в другую закладку.
    std::vector<Bookmark> getBookmarks();
    int addBookmark(const std::string& name);
    bool renameBookmark(int id, const std::string& name);
    bool removeBookmark(int id);
    // Сниппеты закладки (с необязательным фильтром по названию/телу).
    std::vector<Snippet> getBookmarkSnippets(int bookmark_id, const std::string& filter = {});

    // Журнал событий (таблица logs): время (мс), уровень, действие, сообщение, ошибка.
    bool addLog(const std::string& action, const std::string& message, bool is_error = false);
    int countLogs(bool errors_only = false);
    // Страница логов, новые сверху (ORDER BY id DESC).
    std::vector<LogEntry> getLogs(int offset, int limit, bool errors_only = false);

    // Настройки key-value в таблице settings (параметры окна и т.п.).
    bool setSetting(const std::string& key, const std::string& value);
    // Возвращает значение или fallback, если ключ не найден / произошла ошибка.
    std::string getSetting(const std::string& key, const std::string& fallback = {});

    // Все сниппеты с тегами: по ручному порядку добавления, при равенстве —
    // по частоте (use_count DESC), затем новые выше.
    std::vector<Snippet> getAll();
    // Регистронезависимый поиск подстроки по названию и телу (ASCII + русская кириллица).
    std::vector<Snippet> search(const std::string& query);

    const std::string& lastError() const { return last_error_; }

private:
    bool ensureOpen();
    bool beginWrite();
    bool commitWrite();
    bool exec(const char* sql);
    bool sqlError(const char* what);
    bool saveTags(int snippet_id, const std::vector<std::string>& tags);
    std::vector<Snippet> query(const std::string& filter, int bookmark_id = 0);
    void rollbackQuietly();

    sqlite3* db_ = nullptr;
    int transaction_depth_ = 0;
    bool transaction_aborted_ = false;
    std::string last_error_;
};
