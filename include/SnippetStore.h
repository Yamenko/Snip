// snip — менеджер сниппетов.
// SnippetStore — обёртка над SQLite3: схема, CRUD, теги, статистика использования.
// Не зависит от UI: хранилище можно использовать и тестировать отдельно.

#pragma once

#include "Brick.h"

#include <functional>
#include <string>
#include <unordered_map>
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

    // --- Кирпичи -------------------------------------------------------------
    // Дерево активных кирпичей закладки; геометрия задана в клетках (10 px).
    std::vector<Brick> getBrickTree(int bookmark_id);
    // Верхние корни мягко удалённых кирпичей и удалённых закладок.
    std::vector<Brick> getTrashBricks();
    // Создаёт пустой корневой кирпич, проверяя сетку и отсутствие пересечений.
    int addEmptyBrick(int bookmark_id, BrickGeometry geometry, BrickStyle style = {});
    // Создаёт кирпич в указанном родителе; при непустых title/body — вместе со сниппетом.
    int addBrick(const BrickDraft& draft);
    bool setBrickGeometry(int brick_id, BrickGeometry geometry);
    // Атомарно применяет готовую раскладку соседей (например, после pushOverlaps).
    // ignore_ids — кирпичи, которые будут перемещены следующим вызовом в той же
    // транзакции; они не участвуют в проверке пересечений промежуточной раскладки.
    bool setBrickGeometryBatch(const std::vector<BrickGeometryUpdate>& updates,
                               const std::vector<int>& ignore_ids = {});
    // Применяет изменения по порядку (сверху вниз) с полной проверкой каждого
    // размещения. При ошибке откатывает уже применённые изменения.
    bool applyBrickGeometryPlan(const std::vector<BrickGeometryUpdate>& updates);
    // Увеличивает родителя до минимального размера, вмещающего его детей.
    bool growBrickToFitChildren(int brick_id);
    bool growBrickForChild(int brick_id, BrickGeometry child_geometry);
    bool setBrickStyle(int brick_id, BrickStyle style);
    // Одной операцией сохраняет стиль и разделитель команд группы.
    bool setBrickProperties(int brick_id, BrickStyle style, const std::string& command_separator);
    // Переносит кирпич с поддеревом к другому родителю (0 — корень холста).
    bool moveBrick(int brick_id, int new_parent_id, BrickGeometry geometry);
    // ids — полный список соседей (кирпичей с тем же bookmark_id и parent_id).
    bool reorderBricks(int bookmark_id, int parent_id, const std::vector<int>& brick_ids);
    // Мягкое удаление/восстановление; окончательно удаляет только purgeTrash().
    bool trashBrick(int brick_id);
    bool restoreBrick(int brick_id);
    // Восстанавливает кирпич из корзины; для кирпича удалённой закладки
    // сначала возвращает закладку.
    bool restoreFromTrash(int brick_id);
    bool restoreBookmark(int bookmark_id);
    bool purgeTrash();
    // Пакетно увеличивает use_count скопированных сниппетов.
    bool incrementUse(const std::vector<int>& ids);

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

    // Активные закладки. removeBookmark() мягко удаляет закладку в корзину.
    std::vector<Bookmark> getBookmarks();
    int addBookmark(const std::string& name);
    bool renameBookmark(int id, const std::string& name);
    bool setBookmarkColor(int id, std::uint32_t color);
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

    // Все активные сниппеты с тегами в порядке добавления (id).
    std::vector<Snippet> getAll();
    // Регистронезависимый поиск подстроки по названию и телу (ASCII + русская кириллица).
    std::vector<Snippet> search(const std::string& query);
    // Поиск только среди сниппетов, находящихся в корзине (включая потомков
    // удалённых кирпичей и содержимое удалённых закладок).
    std::vector<Snippet> searchTrash(const std::string& query);

    const std::string& lastError() const { return last_error_; }

private:
    bool ensureOpen();
    bool beginWrite();
    bool commitWrite();
    bool exec(const char* sql);
    bool sqlError(const char* what);
    bool saveTags(int snippet_id, const std::vector<std::string>& tags);
    int insertBrick(int bookmark_id, int snippet_id, int parent_id,
                    BrickGeometry geometry, BrickStyle style,
                    const std::string& command_separator = " ");
    bool checkBrickPlacement(int bookmark_id, int parent_id, int exclude_id,
                             const BrickGeometry& geometry,
                             const std::vector<int>& ignore_ids = {});
    bool parentIsDescendant(int brick_id, int possible_parent_id);
    bool nextRootGeometry(int bookmark_id, BrickGeometry& geometry);
    bool checkChildrenFit(int brick_id, const BrickGeometry& geometry,
                          const std::vector<int>& ignore_ids = {});
    bool loadTagsForSnippetIds(
        const std::vector<int>& snippet_ids,
        std::unordered_map<int, std::vector<std::string>>& tags);
    std::vector<Snippet> query(const std::string& filter, int bookmark_id = 0, bool trashed = false);
    void rollbackQuietly();
    bool pruneLogs();

    sqlite3* db_ = nullptr;
    int transaction_depth_ = 0;
    bool transaction_aborted_ = false;
    int log_writes_since_prune_ = 0;
    std::string last_error_;
};
