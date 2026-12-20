// snip — привязка координат перетаскиваемого кирпича к клеточной сетке.

#include "Brick.h"

#include <algorithm>
#include <cmath>

namespace {

int clampCell(float local, float cell, int max_value) {
    const int snapped = static_cast<int>(std::lround(local / cell));
    return std::clamp(snapped, 0, std::max(0, max_value));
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
