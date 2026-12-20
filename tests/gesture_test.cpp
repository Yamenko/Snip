// snip — тесты распознавателя жестов без UI.

#include "Gesture.h"
#include "Brick.h"
#include "BrickCommand.h"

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
    event = gesture.update(1.0f, 1.0f, 3.24);
    CHECK(event.action == GestureAction::None);
    event = gesture.update(1.0f, 1.0f, 3.25);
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

    // Настраиваемая задержка: порог можно увеличить без изменения state machine.
    gesture.setLongPressSeconds(0.4f);
    gesture.press(12, 0.0f, 0.0f, 6.0);
    CHECK(gesture.update(0.0f, 0.0f, 6.39).action == GestureAction::None);
    CHECK(gesture.update(0.0f, 0.0f, 6.41).action == GestureAction::DragStart);
    CHECK(gesture.cancel().action == GestureAction::Cancel);

    BrickGeometry g = snapBrickAt(126.0f, 74.0f, 10.0f, 12, 6);
    CHECK(g.x == 13 && g.y == 7 && g.width == 12 && g.height == 6);
    g = snapBrickInside(200.0f, 200.0f, 10.0f, 18, 10, 8, 4);
    CHECK(g.x == 10 && g.y == 6);
    g = snapBrickInside(-30.0f, -20.0f, 10.0f, 18, 10, 8, 4);
    CHECK(g.x == 0 && g.y == 0);

    Brick child;
    child.id = 2;
    child.parent_id = 1;
    child.geometry = {1, 1, 8, 4};
    Brick parent;
    parent.id = 1;
    parent.geometry = {2, 0, 16, 10};
    parent.children.push_back(child);
    Brick sibling;
    sibling.id = 3;
    sibling.geometry = {25, 0, 8, 4};
    const std::vector<Brick> roots{parent, sibling};
    CHECK(findDropParent(roots, 3, 10, 3) == 2); // глубже родителя — дочерний
    CHECK(findDropParent(roots, 3, 2, 0) == 1);  // край родителя вне ребёнка
    CHECK(findDropParent(roots, 99, 30, 2) == 3); // сосед находится под курсором
    CHECK(findDropParent(roots, 3, 30, 2) == 0);  // себя целью не считаем
    CHECK(findDropParent(roots, 3, 60, 60) == 0); // пустой холст
    CHECK(findDropParent(roots, 1, 10, 3) == 0); // нельзя вложить в своё поддерево

    Brick target;
    target.id = 10;
    target.geometry = {10, 10, 20, 12};
    Brick moving;
    moving.id = 20;
    moving.geometry = {0, 0, 8, 4};
    const std::vector<Brick> plan_roots{target, moving};
    BrickDropPlan plan = planBrickDrop(plan_roots, 20, 14, 13);
    CHECK(plan.valid && plan.parent_id == 10);
    CHECK(plan.geometry.x == 3 && plan.geometry.y == 2);
    CHECK(plan.geometry.width == 8 && plan.geometry.height == 4);
    plan = planBrickDrop(plan_roots, 20, 25, 20);
    CHECK(plan.valid && plan.geometry.x == 10 && plan.geometry.y == 6);
    plan = planBrickDrop(plan_roots, 20, 1, 2);
    CHECK(plan.valid && plan.parent_id == 0 && plan.geometry.x == 1 && plan.geometry.y == 2);
    CHECK(!planBrickDrop(plan_roots, 999, 1, 2).valid);

    const std::vector<BrickGeometry> occupied{{0, 0, 8, 4}, {8, 0, 8, 4}};
    const auto free = nearestFreeGeometry(occupied, {0, 0, 8, 4}, 24, 12);
    CHECK(!free.has_value() || (free->x == 0 && free->y == 4));
    CHECK(!nearestFreeGeometry(occupied, {0, 0, 8, 4}, 16, 4).has_value());
    CHECK(!nearestFreeGeometry(occupied, {0, 0, 8, 4}, 7, 12).has_value());

    Brick blocker;
    blocker.id = 30;
    blocker.geometry = {2, 2, 8, 4};
    Brick movable;
    movable.id = 31;
    movable.geometry = {0, 0, 8, 4};
    const std::vector<Brick> fit_roots{blocker, movable};
    const BrickDropPlan overlap{0, {2, 2, 8, 4}, true};
    auto fitted = fitDropGeometry(fit_roots, 31, overlap);
    CHECK(fitted.has_value() && (fitted->x != 2 || fitted->y != 2));
    Brick box;
    box.id = 40;
    box.geometry = {0, 0, 12, 12};
    Brick inside;
    inside.id = 41;
    inside.parent_id = 40;
    inside.geometry = {0, 0, 8, 4};
    box.children.push_back(inside);
    Brick wanted;
    wanted.id = 42;
    wanted.geometry = {0, 0, 8, 4};
    const std::vector<Brick> nested_roots{box, wanted};
    BrickDropPlan inside_plan = planBrickDrop(nested_roots, 42, 11, 1);
    fitted = fitDropGeometry(nested_roots, 42, inside_plan);
    CHECK(inside_plan.valid && inside_plan.parent_id == 40);
    CHECK(fitted.has_value() && fitted->x == 2 && fitted->y == 4);

    std::vector<BrickGeometry> siblings{{2, 2, 8, 4}, {11, 2, 8, 4}};
    CHECK(pushOverlaps(siblings, {2, 2, 8, 4}, 20, 10));
    CHECK(siblings[0].x != 2 || siblings[0].y != 2);
    CHECK(!(siblings[0].x < 10 && 2 < siblings[0].x + siblings[0].width &&
            2 < siblings[0].y + siblings[0].height && siblings[0].y < 6));
    CHECK(siblings[1].x == 11 && siblings[1].y == 2);
    std::vector<BrickGeometry> no_space{{0, 0, 8, 4}, {8, 0, 8, 4}};
    CHECK(!pushOverlaps(no_space, {0, 0, 8, 4}, 16, 4));
    CHECK(no_space[0].x == 0 && no_space[0].y == 0);
    const BrickDropPlan push_plan{0, {2, 2, 8, 4}, true};
    const auto layout = planDropWithPush(fit_roots, 31, push_plan);
    CHECK(layout.has_value() && layout->parent_id == 0);
    CHECK(layout.has_value() && layout->sibling_updates.size() == 1);
    CHECK(layout.has_value() && layout->sibling_updates[0].id == 30 &&
          layout->sibling_updates[0].geometry.y == 6);
    BrickGeometry resized = resizeBottomRight({2, 3, 8, 4}, 33.0f, 21.0f, 10.0f, 20, 15);
    CHECK(resized.x == 2 && resized.y == 3 && resized.width == 11 && resized.height == 6);
    resized = resizeBottomRight({2, 3, 8, 4}, -100.0f, -100.0f, 10.0f, 20, 15);
    CHECK(resized.width == kBrickMinWidth && resized.height == kBrickMinHeight);
    resized = resizeBottomRight({2, 3, 8, 4}, 1000.0f, 1000.0f, 10.0f, 20, 15);
    CHECK(resized.width == 18 && resized.height == 12);
    const BrickGeometry container{2, 4, 30, 20};
    BrickGeometry aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::Left);
    CHECK(aligned.x == 2 && aligned.y == 0);
    aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::Right);
    CHECK(aligned.x == 22);
    aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::HCenter);
    CHECK(aligned.x == 12);
    aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::Top);
    CHECK(aligned.y == 4);
    aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::Bottom);
    CHECK(aligned.y == 18);
    aligned = alignBrickGeometry({0, 0, 10, 6}, container, BrickAlignment::VCenter);
    CHECK(aligned.y == 11);

    DragGesture drag;
    drag.press(50, 10.0f, 10.0f);
    CHECK(drag.active() && !drag.dragging());
    CHECK(drag.update(14.0f, 12.0f).action == GestureAction::None);
    CHECK(drag.release(14.0f, 12.0f).action == GestureAction::Click);
    drag.press(51, 10.0f, 10.0f);
    CHECK(drag.update(20.0f, 10.0f).action == GestureAction::DragStart);
    CHECK(drag.update(25.0f, 10.0f).action == GestureAction::DragMove);
    CHECK(drag.release(25.0f, 10.0f).action == GestureAction::DragEnd);
    drag.press(52, 1.0f, 1.0f);
    CHECK(drag.cancel().action == GestureAction::Cancel);

    CHECK(reorderIndexAfterRemoval(0, 3) == 2);
    CHECK(reorderIndexAfterRemoval(2, 0) == 0);
    CHECK(reorderIndexAfterRemoval(1, 1) == 1);
    CHECK(reorderIndexAfterRemoval(1, 2) == 1);
    CHECK(reorderIndexAfterRemoval(3, 4) == 3);

    BrickGeometry parent_box{4, 5, 8, 4};
    parent_box = requiredParentGeometry(parent_box, {{1, 1, 8, 4}, {6, 5, 8, 4}});
    CHECK(parent_box.width == 16 && parent_box.height == 11);
    CHECK(parent_box.x == 4 && parent_box.y == 5);
    parent_box = requiredParentGeometry(parent_box, {});
    CHECK(parent_box.width == 16 && parent_box.height == 11);

    Brick outer;
    outer.id = 60;
    outer.geometry = {0, 0, 20, 12};
    Brick inner;
    inner.id = 61;
    inner.parent_id = 60;
    inner.geometry = {6, 1, 10, 8};
    outer.children.push_back(inner);
    Brick grown_target;
    grown_target.id = 62;
    grown_target.geometry = {0, 0, 12, 6};
    const std::vector<Brick> growth_roots{outer, grown_target};
    auto growth = planParentGrowth(growth_roots, 61, {}, {{0, 0, 12, 6}});
    CHECK(growth.has_value() && growth->size() == 2);
    if (growth.has_value() && growth->size() == 2) {
        CHECK((*growth)[0].id == 60 && (*growth)[0].geometry.width == 22 &&
              (*growth)[0].geometry.height == 12);
        CHECK((*growth)[1].id == 61 && (*growth)[1].geometry.width == 14 &&
              (*growth)[1].geometry.height == 8);
    }
    growth = planParentGrowth(growth_roots, 61, {}, {{0, 0, 8, 4}});
    CHECK(growth.has_value() && growth->empty());
    CHECK(!planParentGrowth(growth_roots, 999, {}, {{0, 0, 8, 4}}).has_value());
    CHECK(!planParentGrowth(growth_roots, 0, {}, {{0, 0, 8, 4}}).has_value());

    Brick group_parent;
    group_parent.id = 70;
    group_parent.geometry = {0, 0, 30, 20};
    Brick group_a;
    group_a.id = 71;
    group_a.parent_id = 70;
    group_a.geometry = {1, 1, 8, 4};
    Brick group_b;
    group_b.id = 72;
    group_b.parent_id = 70;
    group_b.geometry = {12, 5, 8, 4};
    Brick group_c;
    group_c.id = 73;
    group_c.parent_id = 70;
    group_c.geometry = {2, 10, 8, 4};
    group_parent.children = {group_a, group_b, group_c};
    Brick outside;
    outside.id = 74;
    outside.geometry = {40, 0, 8, 4};
    const std::vector<Brick> group_roots{group_parent, outside};
    BrickGroupDropPlan group_plan =
        planBrickGroupDrop(group_roots, {71, 72}, 71, 11, 6);
    CHECK(group_plan.valid && group_plan.parent_id == 70 && group_plan.moving.size() == 2);
    if (group_plan.valid && group_plan.moving.size() == 2) {
        CHECK(group_plan.moving[0].id == 71 && group_plan.moving[0].geometry.x == 10 &&
              group_plan.moving[0].geometry.y == 5);
        CHECK(group_plan.moving[1].id == 72 && group_plan.moving[1].geometry.x == 21 &&
              group_plan.moving[1].geometry.y == 9);
    }
    CHECK(!planBrickGroupDrop(group_roots, {71}, 71, 11, 6).valid);
    CHECK(!planBrickGroupDrop(group_roots, {71, 74}, 71, 11, 6).valid);
    CHECK(!planBrickGroupDrop(group_roots, {71, 73}, 72, 11, 6).valid);
    CHECK(!planBrickGroupDrop(group_roots, {71, 72}, 71, 40, 30).valid);

    const std::vector<BrickGeometry> group_targets{
        group_plan.moving[0].geometry, group_plan.moving[1].geometry};
    const auto group_growth = planParentGrowth(group_roots, 70, {71, 72}, group_targets);
    CHECK(group_growth.has_value() && group_growth->size() == 1);
    if (group_growth.has_value() && group_growth->size() == 1) {
        CHECK((*group_growth)[0].id == 70 && (*group_growth)[0].geometry.width == 31 &&
              (*group_growth)[0].geometry.height == 20);
    }
    CHECK(!planGroupDropWithPush(group_roots, group_plan).has_value()); // ширина 30 ещё мала
    std::vector<Brick> grown_group_roots = group_roots;
    grown_group_roots[0].geometry.width = 31;
    auto group_layout = planGroupDropWithPush(grown_group_roots, group_plan);
    CHECK(group_layout.has_value() && group_layout->moving.size() == 2 &&
          group_layout->sibling_updates.empty());
    const BrickGroupDropPlan pushing_plan =
        planBrickGroupDrop(grown_group_roots, {71, 72}, 71, 3, 8);
    group_layout = planGroupDropWithPush(grown_group_roots, pushing_plan);
    CHECK(group_layout.has_value() && group_layout->sibling_updates.size() == 1);
    if (group_layout.has_value() && group_layout->sibling_updates.size() == 1) {
        CHECK(group_layout->sibling_updates[0].id == 73 &&
              group_layout->sibling_updates[0].geometry.x == 2 &&
              group_layout->sibling_updates[0].geometry.y == 11);
    }

    Snippet first;
    first.id = 81;
    first.body = "echo one\nnext";
    Snippet second;
    second.id = 82;
    second.body = "echo two";
    Snippet third;
    third.id = 83;
    third.body = "echo three\r\nlast";
    Brick command_group;
    command_group.snippet = first;
    command_group.command_separator = "&&";
    Brick command_child;
    command_child.snippet = second;
    Brick command_grandchild;
    command_grandchild.snippet = third;
    command_child.children.push_back(command_grandchild);
    command_group.children.push_back(command_child);
    std::vector<int> command_ids;
    CHECK(composeBrickCommand(command_group, command_ids) ==
          "echo one next&&echo two&&echo three last");
    CHECK((command_ids == std::vector<int>{81, 82, 83}));
    command_group.command_separator = "|";
    command_ids.clear();
    CHECK(composeBrickCommand(command_group, command_ids) ==
          "echo one next|echo two|echo three last");
    command_group.command_separator = " ";
    command_ids.clear();
    CHECK(composeBrickCommand(command_group, command_ids) ==
          "echo one next echo two echo three last");

    Brick leaf_command;
    leaf_command.command_separator = "&&";
    leaf_command.snippet = first;
    command_ids.clear();
    CHECK(composeBrickCommand(leaf_command, command_ids) == "echo one\nnext");
    CHECK((command_ids == std::vector<int>{81}));
    Brick empty_command;
    command_ids.clear();
    CHECK(composeBrickCommand(empty_command, command_ids).empty());
    CHECK(command_ids.empty());

    if (failures == 0) {
        std::printf("Gesture: OK (%d проверок)\n", checks);
        return 0;
    }
    std::fprintf(stderr, "Gesture: FAILED (%d из %d)\n", failures, checks);
    return 1;
}
