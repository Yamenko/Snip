// snip — экспорт/импорт сниппетов в JSON (nlohmann/json + структуры).

#pragma once

#include "SnippetStore.h"

#include <cstdint>
#include <string>
#include <vector>

namespace transfer {

struct ExportResult {
    bool ok = false;
    int count = 0;      // сколько сниппетов записано
    std::string error;
};

struct ImportResult {
    bool ok = false;
    int added = 0;              // добавлено сниппетов
    int skipped = 0;            // пропущено (уже есть / некорректные)
    int bookmarks_created = 0;  // создано новых закладок
    std::string error;
};

// Закладка в формате обмена. Кирпичи представлены существующей моделью Brick.
struct BookmarkArchive {
    std::string name;
    std::uint32_t color = 0;
    std::vector<Brick> bricks;
};

// Корень формата v2.
struct Document {
    std::string format;
    std::int64_t version = 0;
    std::vector<BookmarkArchive> bookmarks;
};

// Формат v2: { "format": "snip-snippets", "version": 2,
//              "bookmarks": [{ name, color, bricks: [дерево Brick] }] }
ExportResult exportJson(SnippetStore& store, const std::string& path);

// Импорт: закладки и дерево кирпичей создаются при необходимости; дубликаты
// сниппетов (title+body) и одинаковые пустые кирпичи пропускаются. Изменения атомарны.
ImportResult importJson(SnippetStore& store, const std::string& path);

} // namespace transfer
