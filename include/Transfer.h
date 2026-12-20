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

// Формат: { "format": "snip-snippets", "version": 1, "bookmarks": [...],
//           "snippets": [{ title, body, tags, bookmarks, use_count, created_at, last_used }] }
ExportResult exportJson(SnippetStore& store, const std::string& path);

// Импорт: закладки создаются при необходимости, дубликаты (title+body) пропускаются,
// статистика и принадлежность закладкам восстанавливаются.
ImportResult importJson(SnippetStore& store, const std::string& path);

} // namespace transfer
