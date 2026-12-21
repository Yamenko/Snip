// snip — привязка координат перетаскиваемого кирпича к клеточной сетке.

#include "Brick.h"

#include <algorithm>
#include <cmath>

namespace {

int clampCell(float local, float cell, int max_value) {
    const int snapped = static_cast<int>(std::lround(local / cell));
    return std::clamp(snapped, 0, std::max(0, max_value));
}

bool overlaps(const BrickGeometry& a, const BrickGeometry& b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

} // namespace

BrickGeometry snapBrickAt(float local_x, float local_y, float cell,
                          int width, int height) {
    const float safe_cell = cell > 0.0f ? cell : static_cast<float>(kBrickCell);
    const int safe_w = std::clamp(width, kBrickMinWidth, kBrickMaxSize);
    const int safe_h = std::clamp(height, kBrickMinHeight, kBrickMaxSize);
    return {clampCell(local_x, safe_cell, kBrickMaxCoordinate - safe_w),
            clampCell(local_y, safe_cell, kBrickMaxCoordinate - safe_h),
            safe_w, safe_h};
}

BrickGeometry snapBrickInside(float local_x, float local_y, float cell,
                              int inner_width, int inner_height, int width, int height) {
    const int safe_w = std::clamp(width, kBrickMinWidth, kBrickMaxSize);
    const int safe_h = std::clamp(height, kBrickMinHeight, kBrickMaxSize);
    BrickGeometry result = snapBrickAt(local_x, local_y, cell, safe_w, safe_h);
    const int safe_inner_w = std::clamp(inner_width, 0, kBrickMaxCoordinate);
    const int safe_inner_h = std::clamp(inner_height, 0, kBrickMaxCoordinate);
    result.x = std::min(result.x, std::max(0, safe_inner_w - safe_w));
    result.y = std::min(result.y, std::max(0, safe_inner_h - safe_h));
    return result;
}

int findDropParent(const std::vector<Brick>& roots, int dragged_id, int cell_x, int cell_y) {
    auto visit = [&](auto&& self, const Brick& brick, int origin_x, int origin_y) -> int {
        if (brick.id == dragged_id) {
            return 0;
        }
        const int x = origin_x + brick.geometry.x;
        const int y = origin_y + brick.geometry.y;
        const bool inside = cell_x >= x && cell_y >= y &&
                            cell_x < x + brick.geometry.width &&
                            cell_y < y + brick.geometry.height;
        const int inner_x = x + kBrickPadding;
        const int inner_y = y + kBrickPadding;
        for (const Brick& child : brick.children) {
            if (const int found = self(self, child, inner_x, inner_y); found != 0) {
                return found;
            }
        }
        return inside ? brick.id : 0;
    };
    for (const Brick& root : roots) {
        if (const int found = visit(visit, root, 0, 0); found != 0) {
            return found;
        }
    }
    return 0;
}

namespace {

const Brick* findBrick(const std::vector<Brick>& roots, int id) {
    for (const Brick& brick : roots) {
        if (brick.id == id) {
            return &brick;
        }
        if (const Brick* found = findBrick(brick.children, id); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

bool findInnerOrigin(const std::vector<Brick>& roots, int id, int origin_x, int origin_y,
                     int& out_x, int& out_y) {
    for (const Brick& brick : roots) {
        const int x = origin_x + brick.geometry.x;
        const int y = origin_y + brick.geometry.y;
        if (brick.id == id) {
            out_x = x + kBrickPadding;
            out_y = y + kBrickPadding;
            return true;
        }
        if (findInnerOrigin(brick.children, id, x + kBrickPadding, y + kBrickPadding, out_x, out_y)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool brickInnerOrigin(const std::vector<Brick>& roots, int brick_id,
                      int& out_x, int& out_y) {
    return findInnerOrigin(roots, brick_id, 0, 0, out_x, out_y);
}

BrickDropPlan planBrickDrop(const std::vector<Brick>& roots, int dragged_id,
                            int pointer_cell_x, int pointer_cell_y) {
    BrickDropPlan plan;
    const Brick* dragged = findBrick(roots, dragged_id);
    if (dragged == nullptr) {
        return plan;
    }
    plan.parent_id = findDropParent(roots, dragged_id, pointer_cell_x, pointer_cell_y);
    plan.geometry.width = dragged->geometry.width;
    plan.geometry.height = dragged->geometry.height;
    if (plan.parent_id == 0) {
        plan.geometry.x = std::max(0, pointer_cell_x);
        plan.geometry.y = std::max(0, pointer_cell_y);
        plan.valid = true;
        return plan;
    }
    const Brick* parent = findBrick(roots, plan.parent_id);
    int origin_x = 0;
    int origin_y = 0;
    if (parent == nullptr || !findInnerOrigin(roots, plan.parent_id, 0, 0, origin_x, origin_y)) {
        return plan;
    }
    const int inner_w = parent->geometry.width - 2 * kBrickPadding;
    const int inner_h = parent->geometry.height - 2 * kBrickPadding;
    if (dragged->geometry.width > inner_w || dragged->geometry.height > inner_h) {
        // Родитель ещё можно вырастить: сохраняем желаемую позицию для плана роста.
        plan.geometry.x = std::max(0, pointer_cell_x - origin_x);
        plan.geometry.y = std::max(0, pointer_cell_y - origin_y);
        return plan;
    }
    plan.geometry.x = std::clamp(pointer_cell_x - origin_x, 0, inner_w - plan.geometry.width);
    plan.geometry.y = std::clamp(pointer_cell_y - origin_y, 0, inner_h - plan.geometry.height);
    plan.valid = true;
    return plan;
}

std::optional<BrickGeometry> nearestFreeGeometry(const std::vector<BrickGeometry>& occupied,
                                                  const BrickGeometry& desired,
                                                  int bounds_width, int bounds_height) {
    if (bounds_width <= 0 || bounds_height <= 0 ||
        desired.width < kBrickMinWidth || desired.height < kBrickMinHeight ||
        desired.width > bounds_width || desired.height > bounds_height) {
        return std::nullopt;
    }
    const int max_x = bounds_width - desired.width;
    const int max_y = bounds_height - desired.height;

    // Для нижнего левого угла движущегося прямоугольника каждое препятствие
    // запрещает целочисленный прямоугольник [x_lo;x_hi] × [y_lo;y_hi].
    // Вне этих прямоугольников кирпич гарантированно не пересекается.
    struct Forbidden {
        int x_lo;
        int x_hi;
        int y_lo;
        int y_hi;
    };
    std::vector<Forbidden> forbidden;
    std::vector<int> x_edges{0, max_x + 1};
    forbidden.reserve(occupied.size());
    x_edges.reserve(occupied.size() * 2 + 2);
    for (const BrickGeometry& other : occupied) {
        if (other.width <= 0 || other.height <= 0) {
            continue;
        }
        const int x_lo = static_cast<int>(std::max<long long>(
            0, static_cast<long long>(other.x) - desired.width + 1));
        const int x_hi = static_cast<int>(std::min<long long>(
            max_x, static_cast<long long>(other.x) + other.width - 1));
        const int y_lo = static_cast<int>(std::max<long long>(
            0, static_cast<long long>(other.y) - desired.height + 1));
        const int y_hi = static_cast<int>(std::min<long long>(
            max_y, static_cast<long long>(other.y) + other.height - 1));
        if (x_lo > x_hi || y_lo > y_hi) {
            continue;
        }
        forbidden.push_back({x_lo, x_hi, y_lo, y_hi});
        x_edges.push_back(x_lo);
        x_edges.push_back(x_hi + 1);
    }
    std::sort(x_edges.begin(), x_edges.end());
    x_edges.erase(std::unique(x_edges.begin(), x_edges.end()), x_edges.end());

    std::optional<BrickGeometry> best;
    long long best_distance = 0;
    auto consider = [&](int x, int y) {
        const long long dx = static_cast<long long>(x) - desired.x;
        const long long dy = static_cast<long long>(y) - desired.y;
        const long long distance = dx * dx + dy * dy;
        if (!best.has_value() || distance < best_distance ||
            (distance == best_distance &&
             (y < best->y || (y == best->y && x < best->x)))) {
            best = desired;
            best->x = x;
            best->y = y;
            best_distance = distance;
        }
    };

    // Между соседними x_edges набор активных препятствий постоянен. Значит,
    // оптимальный x в этом отрезке — ближайший к desired.x, а оптимальный y
    // ищется среди свободных интервалов по y. Площадь bounds больше не
    // перебирается: число итераций зависит только от числа препятствий.
    for (std::size_t i = 0; i + 1 < x_edges.size(); ++i) {
        const int segment_lo = x_edges[i];
        const int segment_hi = x_edges[i + 1] - 1;
        if (segment_lo > segment_hi) {
            continue;
        }
        const int x = std::clamp(desired.x, segment_lo, segment_hi);

        std::vector<std::pair<int, int>> intervals;
        for (const Forbidden& item : forbidden) {
            if (item.x_lo <= x && x <= item.x_hi) {
                intervals.emplace_back(item.y_lo, item.y_hi);
            }
        }
        std::sort(intervals.begin(), intervals.end());
        int free_from = 0;
        for (const auto& [busy_lo, busy_hi] : intervals) {
            if (free_from < busy_lo) {
                consider(x, std::clamp(desired.y, free_from, busy_lo - 1));
            }
            free_from = std::max(free_from, busy_hi + 1);
            if (free_from > max_y) {
                break;
            }
        }
        if (free_from <= max_y) {
            consider(x, std::clamp(desired.y, free_from, max_y));
        }
    }
    return best;
}

std::unordered_set<int> visibleBrickIds(
    const std::vector<Brick>& roots,
    const std::unordered_set<int>& matching_snippet_ids) {
    std::unordered_set<int> visible;
    auto visit = [&](auto&& self, const Brick& brick) -> bool {
        bool show = brick.snippet_id > 0 &&
                    matching_snippet_ids.count(brick.snippet_id) != 0;
        for (const Brick& child : brick.children) {
            if (self(self, child)) {
                show = true;
            }
        }
        if (show) {
            visible.insert(brick.id);
        }
        return show;
    };
    for (const Brick& root : roots) {
        visit(visit, root);
    }
    return visible;
}

std::optional<BrickGeometry> fitDropGeometry(const std::vector<Brick>& roots,
                                             int dragged_id, const BrickDropPlan& plan) {
    if (!plan.valid) {
        return std::nullopt;
    }
    const Brick* dragged = findBrick(roots, dragged_id);
    if (dragged == nullptr) {
        return std::nullopt;
    }
    std::vector<const Brick*> siblings;
    int bounds_width = 0;
    int bounds_height = 0;
    if (plan.parent_id == 0) {
        for (const Brick& root : roots) {
            if (root.id != dragged_id) {
                siblings.push_back(&root);
            }
        }
        bounds_width = plan.geometry.x + plan.geometry.width;
        bounds_height = plan.geometry.y + plan.geometry.height;
        for (const Brick* sibling : siblings) {
            bounds_width = std::max(bounds_width,
                                    sibling->geometry.x + sibling->geometry.width + plan.geometry.width);
            bounds_height = std::max(bounds_height,
                                     sibling->geometry.y + sibling->geometry.height + plan.geometry.height);
        }
    } else {
        const Brick* parent = findBrick(roots, plan.parent_id);
        if (parent == nullptr) {
            return std::nullopt;
        }
        for (const Brick& child : parent->children) {
            if (child.id != dragged_id) {
                siblings.push_back(&child);
            }
        }
        bounds_width = parent->geometry.width - 2 * kBrickPadding;
        bounds_height = parent->geometry.height - 2 * kBrickPadding;
    }
    std::vector<BrickGeometry> occupied;
    occupied.reserve(siblings.size());
    for (const Brick* sibling : siblings) {
        occupied.push_back(sibling->geometry);
    }
    return nearestFreeGeometry(occupied, plan.geometry, bounds_width, bounds_height);
}

bool pushOverlaps(std::vector<BrickGeometry>& siblings,
                  const std::vector<BrickGeometry>& moving,
                  int bounds_width, int bounds_height) {
    std::vector<BrickGeometry> result = siblings;
    for (std::size_t i = 0; i < result.size(); ++i) {
        bool collides = false;
        for (const BrickGeometry& box : moving) {
            if (overlaps(result[i], box)) {
                collides = true;
                break;
            }
        }
        if (!collides) {
            continue;
        }
        std::vector<BrickGeometry> occupied;
        occupied.reserve(result.size() + moving.size());
        occupied.insert(occupied.end(), moving.begin(), moving.end());
        for (std::size_t k = 0; k < result.size(); ++k) {
            if (k != i) {
                occupied.push_back(result[k]);
            }
        }
        const auto placed = nearestFreeGeometry(occupied, result[i], bounds_width, bounds_height);
        if (!placed.has_value()) {
            return false;
        }
        result[i] = *placed;
    }
    siblings = std::move(result);
    return true;
}

bool pushOverlaps(std::vector<BrickGeometry>& siblings, const BrickGeometry& moving,
                  int bounds_width, int bounds_height) {
    return pushOverlaps(siblings, std::vector<BrickGeometry>{moving},
                        bounds_width, bounds_height);
}

std::optional<BrickDropLayout> planDropWithPush(const std::vector<Brick>& roots,
                                                int dragged_id, const BrickDropPlan& plan) {
    if (!plan.valid) {
        return std::nullopt;
    }
    std::vector<const Brick*> siblings;
    std::vector<int> ids;
    int bounds_width = 0;
    int bounds_height = 0;
    if (plan.parent_id == 0) {
        for (const Brick& root : roots) {
            if (root.id != dragged_id) {
                siblings.push_back(&root);
                ids.push_back(root.id);
            }
        }
        bounds_width = plan.geometry.x + plan.geometry.width;
        bounds_height = plan.geometry.y + plan.geometry.height;
        for (const Brick* sibling : siblings) {
            bounds_width = std::max(bounds_width,
                                    sibling->geometry.x + sibling->geometry.width + plan.geometry.width);
            bounds_height = std::max(bounds_height,
                                     sibling->geometry.y + sibling->geometry.height + plan.geometry.height);
        }
    } else {
        const Brick* parent = findBrick(roots, plan.parent_id);
        if (parent == nullptr) {
            return std::nullopt;
        }
        for (const Brick& child : parent->children) {
            if (child.id != dragged_id) {
                siblings.push_back(&child);
                ids.push_back(child.id);
            }
        }
        bounds_width = parent->geometry.width - 2 * kBrickPadding;
        bounds_height = parent->geometry.height - 2 * kBrickPadding;
    }
    std::vector<BrickGeometry> geometries;
    geometries.reserve(siblings.size());
    for (const Brick* sibling : siblings) {
        geometries.push_back(sibling->geometry);
    }
    if (!pushOverlaps(geometries, plan.geometry, bounds_width, bounds_height)) {
        return std::nullopt;
    }
    BrickDropLayout layout;
    layout.parent_id = plan.parent_id;
    layout.moving = plan.geometry;
    for (std::size_t i = 0; i < geometries.size(); ++i) {
        const BrickGeometry& before = siblings[i]->geometry;
        if (geometries[i].x != before.x || geometries[i].y != before.y) {
            layout.sibling_updates.push_back({ids[i], geometries[i]});
        }
    }
    return layout;
}

namespace {

bool selectionContains(const std::vector<int>& ids, int id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool validGroupSelection(const std::vector<Brick>& roots,
                         const std::vector<int>& selected_ids, int lead_id,
                         const Brick*& out_lead) {
    out_lead = nullptr;
    if (selected_ids.size() < 2 || !selectionContains(selected_ids, lead_id)) {
        return false;
    }
    int common_parent = -1;
    for (std::size_t i = 0; i < selected_ids.size(); ++i) {
        if (std::find(selected_ids.begin() + static_cast<std::ptrdiff_t>(i + 1),
                      selected_ids.end(), selected_ids[i]) != selected_ids.end()) {
            return false;
        }
        const Brick* brick = findBrick(roots, selected_ids[i]);
        if (brick == nullptr) {
            return false;
        }
        if (common_parent < 0) {
            common_parent = brick->parent_id;
        } else if (common_parent != brick->parent_id) {
            return false;
        }
        if (brick->id == lead_id) {
            out_lead = brick;
        }
    }
    return out_lead != nullptr;
}

} // namespace

BrickGroupDropPlan planBrickGroupDrop(const std::vector<Brick>& roots,
                                      const std::vector<int>& selected_ids,
                                      int lead_id, int pointer_cell_x, int pointer_cell_y) {
    BrickGroupDropPlan plan;
    const Brick* lead = nullptr;
    if (!validGroupSelection(roots, selected_ids, lead_id, lead)) {
        return plan;
    }
    plan.parent_id = lead->parent_id;
    int parent_inner_x = 0;
    int parent_inner_y = 0;
    if (plan.parent_id > 0) {
        const Brick* parent = findBrick(roots, plan.parent_id);
        if (parent == nullptr ||
            !findInnerOrigin(roots, plan.parent_id, 0, 0, parent_inner_x, parent_inner_y)) {
            return plan;
        }
        const int abs_x = parent_inner_x - kBrickPadding;
        const int abs_y = parent_inner_y - kBrickPadding;
        const bool inside = pointer_cell_x >= abs_x && pointer_cell_y >= abs_y &&
                            pointer_cell_x < abs_x + parent->geometry.width &&
                            pointer_cell_y < abs_y + parent->geometry.height;
        if (!inside) {
            return plan;
        }
    }
    int min_x = 0;
    int min_y = 0;
    int max_x = 0;
    int max_y = 0;
    bool first = true;
    for (int id : selected_ids) {
        const Brick* brick = findBrick(roots, id);
        if (brick == nullptr) {
            return plan;
        }
        if (first) {
            min_x = brick->geometry.x;
            min_y = brick->geometry.y;
            max_x = brick->geometry.x + brick->geometry.width;
            max_y = brick->geometry.y + brick->geometry.height;
            first = false;
        } else {
            min_x = std::min(min_x, brick->geometry.x);
            min_y = std::min(min_y, brick->geometry.y);
            max_x = std::max(max_x, brick->geometry.x + brick->geometry.width);
            max_y = std::max(max_y, brick->geometry.y + brick->geometry.height);
        }
    }
    const int lead_offset_x = lead->geometry.x - min_x;
    const int lead_offset_y = lead->geometry.y - min_y;
    const int group_x = std::max(0, pointer_cell_x - parent_inner_x - lead_offset_x);
    const int group_y = std::max(0, pointer_cell_y - parent_inner_y - lead_offset_y);
    plan.moving.reserve(selected_ids.size());
    for (int id : selected_ids) {
        const Brick* brick = findBrick(roots, id);
        BrickGeometry geometry = brick->geometry;
        geometry.x = group_x + brick->geometry.x - min_x;
        geometry.y = group_y + brick->geometry.y - min_y;
        plan.moving.push_back({id, geometry});
    }
    plan.valid = true;
    return plan;
}

std::optional<BrickGroupDropLayout> planGroupDropWithPush(
    const std::vector<Brick>& roots, const BrickGroupDropPlan& plan) {
    if (!plan.valid) {
        return std::nullopt;
    }
    std::vector<int> moving_ids;
    moving_ids.reserve(plan.moving.size());
    int max_moving_width = 0;
    int max_moving_height = 0;
    std::vector<BrickGeometry> moving_geometries;
    moving_geometries.reserve(plan.moving.size());
    for (const BrickGeometryUpdate& update : plan.moving) {
        moving_ids.push_back(update.id);
        moving_geometries.push_back(update.geometry);
        max_moving_width = std::max(max_moving_width, update.geometry.width);
        max_moving_height = std::max(max_moving_height, update.geometry.height);
    }
    std::vector<const Brick*> siblings;
    std::vector<int> sibling_ids;
    int bounds_width = 0;
    int bounds_height = 0;
    if (plan.parent_id == 0) {
        for (const Brick& root : roots) {
            if (selectionContains(moving_ids, root.id)) {
                continue;
            }
            siblings.push_back(&root);
            sibling_ids.push_back(root.id);
            bounds_width = std::max(bounds_width,
                                    root.geometry.x + root.geometry.width + max_moving_width);
            bounds_height = std::max(bounds_height,
                                     root.geometry.y + root.geometry.height + max_moving_height);
        }
        for (const BrickGeometry& geometry : moving_geometries) {
            bounds_width = std::max(bounds_width, geometry.x + geometry.width);
            bounds_height = std::max(bounds_height, geometry.y + geometry.height);
        }
    } else {
        const Brick* parent = findBrick(roots, plan.parent_id);
        if (parent == nullptr) {
            return std::nullopt;
        }
        for (const Brick& child : parent->children) {
            if (selectionContains(moving_ids, child.id)) {
                continue;
            }
            siblings.push_back(&child);
            sibling_ids.push_back(child.id);
        }
        bounds_width = parent->geometry.width - 2 * kBrickPadding;
        bounds_height = parent->geometry.height - 2 * kBrickPadding;
    }
    for (const BrickGeometry& geometry : moving_geometries) {
        if (geometry.x < 0 || geometry.y < 0 ||
            geometry.x + geometry.width > bounds_width ||
            geometry.y + geometry.height > bounds_height) {
            return std::nullopt;
        }
    }
    std::vector<BrickGeometry> geometries;
    geometries.reserve(siblings.size());
    for (const Brick* sibling : siblings) {
        geometries.push_back(sibling->geometry);
    }
    if (!pushOverlaps(geometries, moving_geometries, bounds_width, bounds_height)) {
        return std::nullopt;
    }
    BrickGroupDropLayout layout;
    layout.parent_id = plan.parent_id;
    layout.moving = plan.moving;
    for (std::size_t i = 0; i < geometries.size(); ++i) {
        const BrickGeometry& before = siblings[i]->geometry;
        if (geometries[i].x != before.x || geometries[i].y != before.y) {
            layout.sibling_updates.push_back({sibling_ids[i], geometries[i]});
        }
    }
    return layout;
}

namespace {

bool containsId(const std::vector<int>& ids, int id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// Возвращает требуемую геометрию узла, если цель находится в его поддереве.
std::optional<BrickGeometry> growForIncoming(
    const Brick& node, int target_id, const std::vector<int>& replaced_ids,
    const std::vector<BrickGeometry>& incoming, bool& found,
    std::vector<BrickGeometryUpdate>& updates) {
    if (node.id == target_id) {
        found = true;
        std::vector<BrickGeometry> children;
        for (const Brick& child : node.children) {
            if (!containsId(replaced_ids, child.id)) {
                children.push_back(child.geometry);
            }
        }
        children.insert(children.end(), incoming.begin(), incoming.end());
        const BrickGeometry required = requiredParentGeometry(node.geometry, children);
        if (required.width != node.geometry.width || required.height != node.geometry.height) {
            updates.push_back({node.id, required});
        }
        return required;
    }
    for (const Brick& child : node.children) {
        const std::optional<BrickGeometry> grown_child =
            growForIncoming(child, target_id, replaced_ids, incoming, found, updates);
        if (!found) {
            continue;
        }
        if (!grown_child.has_value()) {
            return std::nullopt;
        }
        std::vector<BrickGeometry> children;
        children.reserve(node.children.size());
        for (const Brick& sibling : node.children) {
            children.push_back(sibling.id == child.id ? *grown_child : sibling.geometry);
        }
        const BrickGeometry required = requiredParentGeometry(node.geometry, children);
        if (required.width != node.geometry.width || required.height != node.geometry.height) {
            updates.push_back({node.id, required});
        }
        return required;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<BrickGeometryUpdate>> planParentGrowth(
    const std::vector<Brick>& roots, int parent_id,
    const std::vector<int>& replaced_child_ids,
    const std::vector<BrickGeometry>& incoming_children) {
    if (parent_id <= 0) {
        return std::nullopt;
    }
    bool found = false;
    std::vector<BrickGeometryUpdate> updates;
    for (const Brick& root : roots) {
        growForIncoming(root, parent_id, replaced_child_ids, incoming_children, found, updates);
        if (found) {
            break;
        }
    }
    if (!found) {
        return std::nullopt;
    }
    std::reverse(updates.begin(), updates.end());
    return updates;
}

BrickGeometry resizeBottomRight(const BrickGeometry& start, float dx, float dy, float cell,
                                int bounds_width, int bounds_height) {
    const float safe_cell = cell > 0.0f ? cell : static_cast<float>(kBrickCell);
    BrickGeometry result = start;
    const int delta_w = static_cast<int>(std::lround(
        std::clamp(dx / safe_cell, -1000000.0f, 1000000.0f)));
    const int delta_h = static_cast<int>(std::lround(
        std::clamp(dy / safe_cell, -1000000.0f, 1000000.0f)));
    const int max_width = std::max(
        kBrickMinWidth,
        std::min(kBrickMaxSize,
                 std::min(bounds_width - start.x, kBrickMaxCoordinate - start.x)));
    const int max_height = std::max(
        kBrickMinHeight,
        std::min(kBrickMaxSize,
                 std::min(bounds_height - start.y, kBrickMaxCoordinate - start.y)));
    result.width = std::clamp(start.width + delta_w, kBrickMinWidth, max_width);
    result.height = std::clamp(start.height + delta_h, kBrickMinHeight, max_height);
    return result;
}

BrickGeometry alignBrickGeometry(const BrickGeometry& brick, const BrickGeometry& container,
                                 BrickAlignment alignment) {
    BrickGeometry result = brick;
    switch (alignment) {
        case BrickAlignment::Left:
            result.x = container.x;
            break;
        case BrickAlignment::HCenter:
            result.x = container.x + (container.width - brick.width) / 2;
            break;
        case BrickAlignment::Right:
            result.x = container.x + container.width - brick.width;
            break;
        case BrickAlignment::Top:
            result.y = container.y;
            break;
        case BrickAlignment::VCenter:
            result.y = container.y + (container.height - brick.height) / 2;
            break;
        case BrickAlignment::Bottom:
            result.y = container.y + container.height - brick.height;
            break;
    }
    return result;
}

BrickGeometry requiredParentGeometry(const BrickGeometry& parent,
                                     const std::vector<BrickGeometry>& children) {
    BrickGeometry result = parent;
    result.width = std::max(result.width, kBrickMinWidth);
    result.height = std::max(result.height, kBrickMinHeight);
    for (const BrickGeometry& child : children) {
        result.width = std::max(result.width, child.x + child.width + 2 * kBrickPadding);
        result.height = std::max(result.height, child.y + child.height + 2 * kBrickPadding);
    }
    return result;
}
