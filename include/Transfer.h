// snip — экспорт/импорт сниппетов в JSON (без внешних библиотек).

#pragma once

#include "SnippetStore.h"

#include <string>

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

// Формат v2: { "format": "snip-snippets", "version": 2,
//              "bookmarks": [{ name, color, bricks: [дерево кирпичей с необязательным snippet }] } }
ExportResult exportJson(SnippetStore& store, const std::string& path);

// Импорт: закладки и дерево кирпичей создаются при необходимости; дубликаты
// сниппетов (title+body) и одинаковые пустые кирпичи пропускаются. Изменения атомарны.
ImportResult importJson(SnippetStore& store, const std::string& path);

} // namespace transfer
