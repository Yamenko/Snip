// snip — кирпич: контейнер и геометрия, необязательно связанный со сниппетом.

#pragma once

#include "Snippet.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

inline constexpr int kBrickCell = 10;
inline constexpr int kBrickMinWidth = 8;
inline constexpr int kBrickMinHeight = 4;
inline constexpr int kBrickPadding = 1;
inline constexpr int kBrickMaxRadius = 64;
// Верхние границы защищают поиск раскладки и геометрические расчёты от
// переполнения и практически бесконечного перебора на повреждённых данных.
inline constexpr int kBrickMaxCoordinate = 1000000;
inline constexpr int kBrickMaxSize = 1000000;

struct BrickGeometry {
    int x = 0;
    int y = 0;
    int width = kBrickMinWidth;
    int height = kBrickMinHeight;
};

struct BrickStyle {
    std::uint32_t color = 0; // 0 — цвет темы
    int corner_radius = 8;
    std::string comment;
};

struct Brick {
    int id = 0;
    int bookmark_id = 0;
    int snippet_id = 0; // 0 — пустой или групповой кирпич
    int parent_id = 0;  // 0 — корневой
    int position = 0;
    BrickGeometry geometry;
    BrickStyle style;
    std::string command_separator = " "; // разделитель команд группы
    std::int64_t deleted_at = 0;
    std::optional<Snippet> snippet;
    std::vector<Brick> children;
};

// Данные для атомарного создания кирпича; пустые title/body — пустой кирпич.
struct BrickDraft {
    int bookmark_id = 0;
    int parent_id = 0;
    BrickGeometry geometry;
    BrickStyle style;
    std::string command_separator = " ";
    std::string title;
    std::string body;
    std::vector<std::string> tags;
    int use_count = 0;
    std::int64_t created_at = 0;
    std::int64_t last_used = 0;
};

struct BrickGeometryUpdate {
    int id = 0;
    BrickGeometry geometry;
};

// Превращает пиксельную позицию курсора в целочисленные клетки.
BrickGeometry snapBrickAt(float local_x, float local_y, float cell,
                          int width, int height);
// То же для вложения: координаты ограничиваются внутренней областью родителя.
BrickGeometry snapBrickInside(float local_x, float local_y, float cell,
                              int inner_width, int inner_height, int width, int height);
// Самый глубокий кирпич под точкой (в клетках) или 0 для корня холста.
// Перетаскиваемый кирпич и его потомки целью не считаются.
int findDropParent(const std::vector<Brick>& roots, int dragged_id, int cell_x, int cell_y);
// Внутренняя область кирпича в абсолютных клетках холста (без отступа потомков).
bool brickInnerOrigin(const std::vector<Brick>& roots, int brick_id,
                      int& out_x, int& out_y);

struct BrickDropPlan {
    int parent_id = 0;
    BrickGeometry geometry;
    bool valid = false;
};

// План drop: куда вложить и с какими клеточными координатами (левый верхний угол
// кирпича ставится в точку курсора).
BrickDropPlan planBrickDrop(const std::vector<Brick>& roots, int dragged_id,
                            int pointer_cell_x, int pointer_cell_y);
// Ближайшая свободная позиция для desired внутри bounds; пусто, если места нет.
std::optional<BrickGeometry> nearestFreeGeometry(const std::vector<BrickGeometry>& occupied,
                                                 const BrickGeometry& desired,
                                                 int bounds_width, int bounds_height);
// Однопроходная фильтрация дерева для поиска: видимы совпавшие кирпичи и их
// предки. Потомки совпавшего кирпича сами по себе видимыми не становятся.
std::unordered_set<int> visibleBrickIds(
    const std::vector<Brick>& roots,
    const std::unordered_set<int>& matching_snippet_ids);

// Уточняет план drop: если желаемая клетка занята, ищет ближайшую свободную
// у того же родителя; на корневом холсте при необходимости расширяет область.
std::optional<BrickGeometry> fitDropGeometry(const std::vector<Brick>& roots,
                                             int dragged_id, const BrickDropPlan& plan);
// Оставляет moving в desired, сдвигая пересекающихся соседей в ближайшие
// свободные клетки. При нехватке места возвращает false и не меняет siblings.
bool pushOverlaps(std::vector<BrickGeometry>& siblings, const BrickGeometry& moving,
                  int bounds_width, int bounds_height);
// То же для группы движущихся кирпичей: они не пересекаются друг с другом,
// а каждый задетый сосед ищет ближайшее свободное место.
bool pushOverlaps(std::vector<BrickGeometry>& siblings,
                  const std::vector<BrickGeometry>& moving,
                  int bounds_width, int bounds_height);

struct BrickDropLayout {
    int parent_id = 0;
    BrickGeometry moving;
    std::vector<BrickGeometryUpdate> sibling_updates;
};
// Сдвигает пересекающихся соседей и возвращает изменения для атомарного сохранения.
std::optional<BrickDropLayout> planDropWithPush(const std::vector<Brick>& roots,
                                                int dragged_id, const BrickDropPlan& plan);
// План перемещения группы выделенных соседей. Группа остаётся у общего
// родителя, сохраняет взаимные смещения и растёт вместе с ним при необходимости.
struct BrickGroupDropPlan {
    int parent_id = 0;
    std::vector<BrickGeometryUpdate> moving;
    bool valid = false;
};
BrickGroupDropPlan planBrickGroupDrop(const std::vector<Brick>& roots,
                                      const std::vector<int>& selected_ids,
                                      int lead_id, int pointer_cell_x, int pointer_cell_y);
struct BrickGroupDropLayout {
    int parent_id = 0;
    std::vector<BrickGeometryUpdate> moving;
    std::vector<BrickGeometryUpdate> sibling_updates;
};
std::optional<BrickGroupDropLayout> planGroupDropWithPush(
    const std::vector<Brick>& roots, const BrickGroupDropPlan& plan);
// Минимальный рост родителя и его предков для новых геометрий детей.
// replaced_child_ids исключаются из текущих детей (например, при перемещении
// внутри того же родителя), incoming_children добавляются к оставшимся.
// Обновления возвращаются сверху вниз — в порядке, пригодном для применения.
std::optional<std::vector<BrickGeometryUpdate>> planParentGrowth(
    const std::vector<Brick>& roots, int parent_id,
    const std::vector<int>& replaced_child_ids,
    const std::vector<BrickGeometry>& incoming_children);
// Размер за нижний правый угол: шаг клетки, минимум и границы родителя.
BrickGeometry resizeBottomRight(const BrickGeometry& start, float dx, float dy, float cell,
                                int bounds_width, int bounds_height);

enum class BrickAlignment { Left, HCenter, Right, Top, VCenter, Bottom };
// Выравнивает кирпич по одной оси внутри контейнера (обычно — области родителя).
BrickGeometry alignBrickGeometry(const BrickGeometry& brick, const BrickGeometry& container,
                                 BrickAlignment alignment);
// Минимальный размер родителя, вмещающий всех детей с внутренним отступом.
BrickGeometry requiredParentGeometry(const BrickGeometry& parent,
                                     const std::vector<BrickGeometry>& children);
