// snip — тесты распознавателя жестов без UI.

#include "Gesture.h"
#include "Brick.h"

#include <cstdio>

namespace {

int checks = 0;
int failures = 0;

#define CHECK(condition)                                                           \
    do {                                                                           \
        ++checks;                                                                  \
        if (!(condition)) {                                                        \
            ++failures;                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                          \
    } while (false)

} // namespace

int main() {
    PressGesture gesture;

    gesture.press(7, 10.0f, 10.0f, 1.0);
    CHECK(gesture.active() && !gesture.dragging() && gesture.sourceId() == 7);
    GestureEvent event = gesture.release(12.0f, 12.0f, 1.2);
    CHECK(event.action == GestureAction::Click && event.source_id == 7);
    CHECK(!gesture.active());

    gesture.press(8, 0.0f, 0.0f, 2.0);
    event = gesture.update(20.0f, 0.0f, 2.1);
    CHECK(event.action == GestureAction::Cancel);
    CHECK(gesture.release(20.0f, 0.0f, 2.2).action == GestureAction::None);

    gesture.press(9, 0.0f, 0.0f, 3.0);
    event = gesture.update(1.0f, 1.0f, 3.44);
    CHECK(event.action == GestureAction::None);
    event = gesture.update(1.0f, 1.0f, 3.45);
    CHECK(event.action == GestureAction::DragStart && gesture.dragging());
    CHECK(gesture.update(30.0f, 15.0f, 3.5).action == GestureAction::DragMove);
    event = gesture.release(30.0f, 15.0f, 3.6);
    CHECK(event.action == GestureAction::DragEnd && !gesture.active());

    // Отпускание после порога без промежуточного update — не клик.
    gesture.press(10, 0.0f, 0.0f, 4.0);
    CHECK(gesture.release(0.0f, 0.0f, 4.5).action == GestureAction::Cancel);

    gesture.press(11, 0.0f, 0.0f, 5.0);
    CHECK(gesture.cancel().action == GestureAction::Cancel);
    CHECK(!gesture.active());
    CHECK(gesture.cancel().action == GestureAction::None);

    BrickGeometry g = snapBrickAt(126.0f, 74.0f, 10.0f, 12, 6);
    CHECK(g.x == 13 && g.y == 7 && g.width == 12 && g.height == 6);
    g = snapBrickInside(200.0f, 200.0f, 10.0f, 18, 10, 8, 4);
    CHECK(g.x == 10 && g.y == 6);
    g = snapBrickInside(-30.0f, -20.0f, 10.0f, 18, 10, 8, 4);
    CHECK(g.x == 0 && g.y == 0);

    if (failures == 0) {
        std::printf("Gesture: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "Gesture: FAILED (%d из %d)\n", failures, checks);
    return 1;
}
