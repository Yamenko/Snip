// snip — сборка итоговой команды из корневого кирпича и его потомков.

#pragma once

#include "Brick.h"

#include <string>
#include <vector>

// Одиночный лист копируется дословно. Для группы команды идут в pre-order
// порядке и разделяются command_separator корневого кирпича; переводы строк
// внутри каждой команды заменяются пробелами.
std::string composeBrickCommand(const Brick& root, std::vector<int>& used_snippet_ids);
