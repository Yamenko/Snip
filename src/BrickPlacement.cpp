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
    return {clampCell(local_x, safe_cell, 1000000), clampCell(local_y, safe_cell, 1000000),
            std::max(kBrickMinWidth, width), std::max(kBrickMinHeight, height)};
}

BrickGeometry snapBrickInside(float local_x, float local_y, float cell,
                              int inner_width, int inner_height, int width, int height) {
    const int safe_w = std::max(kBrickMinWidth, width);
    const int safe_h = std::max(kBrickMinHeight, height);
    BrickGeometry result = snapBrickAt(local_x, local_y, cell, safe_w, safe_h);
    result.x = std::min(result.x, std::max(0, inner_width - safe_w));
    result.y = std::min(result.y, std::max(0, inner_height - safe_h));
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
    if (desired.width < kBrickMinWidth || desired.height < kBrickMinHeight ||
        desired.width > bounds_width || desired.height > bounds_height) {
        return std::nullopt;
    }
    std::optional<BrickGeometry> best;
    long long best_distance = 0;
    const int max_x = bounds_width - desired.width;
    const int max_y = bounds_height - desired.height;
    for (int y = 0; y <= max_y; ++y) {
        for (int x = 0; x <= max_x; ++x) {
            BrickGeometry candidate = desired;
            candidate.x = x;
            candidate.y = y;
            bool free = true;
            for (const BrickGeometry& other : occupied) {
                if (overlaps(candidate, other)) {
                    free = false;
                    break;
                }
            }
            if (!free) {
                continue;
            }
            const long long dx = x - desired.x;
            const long long dy = y - desired.y;
            const long long distance = dx * dx + dy * dy;
            if (!best.has_value() || distance < best_distance) {
                best = candidate;
                best_distance = distance;
            }
        }
    }
    return best;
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

bool pushOverlaps(std::vector<BrickGeometry>& siblings, const BrickGeometry& moving,
                  int bounds_width, int bounds_height) {
    std::vector<BrickGeometry> result = siblings;
    for (std::size_t i = 0; i < result.size(); ++i) {
        if (!overlaps(result[i], moving)) {
            continue;
        }
        std::vector<BrickGeometry> occupied;
        occupied.reserve(result.size());
        occupied.push_back(moving);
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
    const int delta_w = static_cast<int>(std::lround(dx / safe_cell));
    const int delta_h = static_cast<int>(std::lround(dy / safe_cell));
    result.width = std::clamp(start.width + delta_w, kBrickMinWidth,
                              std::max(kBrickMinWidth, bounds_width - start.x));
    result.height = std::clamp(start.height + delta_h, kBrickMinHeight,
                               std::max(kBrickMinHeight, bounds_height - start.y));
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
