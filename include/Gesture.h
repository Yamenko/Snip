// snip — распознавание короткого клика и длинного нажатия для кирпичей.

#pragma once

enum class GestureAction {
    None,
    Click,
    DragStart,
    DragMove,
    DragEnd,
    Cancel,
};

struct GestureEvent {
    GestureAction action = GestureAction::None;
    int source_id = 0;
    float x = 0.0f;
    float y = 0.0f;
};

// Индекс перемещаемого элемента после извлечения из списка. insert_before_index —
// позиция вставки в исходном списке (0..size), source_index — индекс до извлечения.
int reorderIndexAfterRemoval(int source_index, int insert_before_index);

// Чистая state machine без зависимости от ImGui: время и координаты передаёт UI.
class PressGesture final {
public:
    static constexpr float kDefaultLongPressSeconds = 0.25f;
    static constexpr float kMoveSlop = 5.0f;

    void setLongPressSeconds(float seconds);
    void press(int source_id, float x, float y, double time);
    GestureEvent update(float x, float y, double time);
    GestureEvent release(float x, float y, double time);
    GestureEvent cancel();

    int sourceId() const noexcept { return source_id_; }
    bool dragging() const noexcept { return phase_ == Phase::Dragging; }
    bool active() const noexcept { return phase_ == Phase::Pressed || phase_ == Phase::Dragging; }

private:
    enum class Phase { Idle, Pressed, Dragging, Cancelled };

    bool movedPastSlop(float x, float y) const noexcept;
    Phase phase_ = Phase::Idle;
    int source_id_ = 0;
    float start_x_ = 0.0f;
    float start_y_ = 0.0f;
    double started_at_ = 0.0;
    float long_press_seconds_ = kDefaultLongPressSeconds;
};

// Второй режим: клик выделяет, перемещение начинается сразу после порога.
class DragGesture final {
public:
    static constexpr float kMoveSlop = 5.0f;

    void press(int source_id, float x, float y);
    GestureEvent update(float x, float y);
    GestureEvent release(float x, float y);
    GestureEvent cancel();

    int sourceId() const noexcept { return source_id_; }
    bool dragging() const noexcept { return dragging_; }
    bool active() const noexcept { return active_; }

private:
    bool active_ = false;
    bool dragging_ = false;
    int source_id_ = 0;
    float start_x_ = 0.0f;
    float start_y_ = 0.0f;
};
