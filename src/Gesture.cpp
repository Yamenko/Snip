// snip — распознавание короткого клика и длинного нажатия для кирпичей.

#include "Gesture.h"

#include <algorithm>
#include <cmath>

namespace {

float distanceSquared(float ax, float ay, float bx, float by) {
    const float dx = ax - bx;
    const float dy = ay - by;
    return dx * dx + dy * dy;
}

} // namespace

void PressGesture::setLongPressSeconds(float seconds) {
    if (std::isfinite(seconds)) {
        long_press_seconds_ = std::clamp(seconds, 0.05f, 5.0f);
    }
}

int reorderIndexAfterRemoval(int source_index, int insert_before_index) {
    if (source_index < 0) {
        return insert_before_index;
    }
    int target = insert_before_index;
    if (source_index < target) {
        --target;
    }
    return target;
}

void PressGesture::press(int source_id, float x, float y, double time) {
    phase_ = Phase::Pressed;
    source_id_ = source_id;
    start_x_ = x;
    start_y_ = y;
    started_at_ = time;
}

bool PressGesture::movedPastSlop(float x, float y) const noexcept {
    return distanceSquared(start_x_, start_y_, x, y) > kMoveSlop * kMoveSlop;
}

GestureEvent PressGesture::update(float x, float y, double time) {
    GestureEvent event;
    event.source_id = source_id_;
    event.x = x;
    event.y = y;
    if (phase_ == Phase::Pressed) {
        if (movedPastSlop(x, y)) {
            phase_ = Phase::Cancelled;
            event.action = GestureAction::Cancel;
        } else if (time - started_at_ >= long_press_seconds_) {
            phase_ = Phase::Dragging;
            event.action = GestureAction::DragStart;
        }
    } else if (phase_ == Phase::Dragging) {
        event.action = GestureAction::DragMove;
    }
    return event;
}

GestureEvent PressGesture::release(float x, float y, double time) {
    GestureEvent event;
    event.source_id = source_id_;
    event.x = x;
    event.y = y;
    if (phase_ == Phase::Dragging) {
        phase_ = Phase::Idle;
        event.action = GestureAction::DragEnd;
    } else if (phase_ == Phase::Pressed) {
        if (!movedPastSlop(x, y) && time - started_at_ < long_press_seconds_) {
            event.action = GestureAction::Click;
        } else {
            event.action = GestureAction::Cancel;
        }
        phase_ = Phase::Idle;
    } else if (phase_ == Phase::Cancelled) {
        phase_ = Phase::Idle;
    }
    return event;
}

GestureEvent PressGesture::cancel() {
    GestureEvent event;
    event.source_id = source_id_;
    if (phase_ == Phase::Pressed || phase_ == Phase::Dragging) {
        event.action = GestureAction::Cancel;
    }
    phase_ = Phase::Idle;
    return event;
}

void DragGesture::press(int source_id, float x, float y) {
    active_ = true;
    dragging_ = false;
    source_id_ = source_id;
    start_x_ = x;
    start_y_ = y;
}

GestureEvent DragGesture::update(float x, float y) {
    GestureEvent event;
    event.source_id = source_id_;
    event.x = x;
    event.y = y;
    if (!active_) {
        return event;
    }
    if (!dragging_) {
        const float dx = x - start_x_;
        const float dy = y - start_y_;
        if (dx * dx + dy * dy > kMoveSlop * kMoveSlop) {
            dragging_ = true;
            event.action = GestureAction::DragStart;
        }
    } else {
        event.action = GestureAction::DragMove;
    }
    return event;
}

GestureEvent DragGesture::release(float x, float y) {
    GestureEvent event;
    event.source_id = source_id_;
    event.x = x;
    event.y = y;
    if (active_) {
        event.action = dragging_ ? GestureAction::DragEnd : GestureAction::Click;
    }
    active_ = false;
    dragging_ = false;
    return event;
}

GestureEvent DragGesture::cancel() {
    GestureEvent event;
    event.source_id = source_id_;
    if (active_ || dragging_) {
        event.action = GestureAction::Cancel;
    }
    active_ = false;
    dragging_ = false;
    return event;
}
