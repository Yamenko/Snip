// snip — UI: меню, вкладки-закладки, список, поиск, блоки сниппетов.

#pragma once

#include "SnippetStore.h"

// Рисует интерфейс приложения в текущем кадре ImGui.
// quit выставляется в true при выборе «Файл → Выход».
void drawUI(SnippetStore& store, bool& quit);
