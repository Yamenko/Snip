// snip — окно журнала событий (таблица logs).

#pragma once

#include "SnippetStore.h"

#include <string>
#include <vector>

namespace localization {
class Catalog;
}

// Перемещаемое окно «Логи»: таблица, фильтр «Только ошибки», страницы по 25 записей.
// Владеет фильтром, страницей и загруженной страницей между кадрами.
class LogsWindow final {
public:
    // open сбрасывается крестиком, Esc или кнопкой «Закрыть».
    void draw(SnippetStore& store, bool& open, const localization::Catalog& loc);

private:
    bool was_open_ = false;
    bool dirty_ = true;
    bool errors_only_ = false;
    int page_ = 0;
    int total_ = 0;
    std::string error_;
    std::vector<LogEntry> rows_;
};
