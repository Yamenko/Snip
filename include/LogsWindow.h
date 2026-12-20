// snip — окно журнала событий (таблица logs).

#pragma once

#include "SnippetStore.h"

// Перемещаемое окно «Логи»: таблица, фильтр «Только ошибки», страницы по 25 записей.
// open — видимость окна (сбрасывается крестиком, Esc или кнопкой «Закрыть»).
void drawLogsWindow(SnippetStore& store, bool& open);
