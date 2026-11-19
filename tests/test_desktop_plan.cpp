#include <doctest/doctest.h>

#include "restore/desktop_plan.h"

using namespace reopener;

namespace {

std::vector<DesktopRecord> Saved(std::initializer_list<const char*> ids) {
    std::vector<DesktopRecord> desktops;
    int index = 0;
    for (const char* id : ids) desktops.push_back(DesktopRecord{id, index++, ""});
    return desktops;
}

}  // namespace

TEST_CASE("desktops that still exist map to themselves") {
    const DesktopPlan plan = PlanDesktops(Saved({"{A}", "{B}"}), {"{A}", "{B}"}, {true, true});
    CHECK(plan.target == std::vector<int>{0, 1});
    CHECK(plan.toCreate == 0);
}

TEST_CASE("desktop IDs compare without regard to case") {
    const DesktopPlan plan = PlanDesktops(Saved({"{ab}", "{cd}"}), {"{CD}", "{AB}"}, {true, true});
    CHECK(plan.target == std::vector<int>{1, 0});
}

TEST_CASE("a reordered desktop is followed by its ID, not its position") {
    const DesktopPlan plan = PlanDesktops(Saved({"{A}", "{B}"}), {"{B}", "{A}"}, {true, true});
    CHECK(plan.target == std::vector<int>{1, 0});
    CHECK(plan.toCreate == 0);
}

TEST_CASE("replaced desktops map by position") {
    const DesktopPlan plan =
        PlanDesktops(Saved({"{A}", "{B}", "{C}"}), {"{X}", "{Y}", "{Z}"}, {true, false, true});
    CHECK(plan.target == std::vector<int>{0, 1, 2});
    CHECK(plan.toCreate == 0);
}

TEST_CASE("a surviving desktop keeps its windows and the other takes what is free") {
    // B survived and is now first; A is gone and takes the unclaimed desktop.
    const DesktopPlan plan = PlanDesktops(Saved({"{A}", "{B}"}), {"{B}", "{X}"}, {true, true});
    CHECK(plan.target == std::vector<int>{1, 0});
    CHECK(plan.toCreate == 0);
}

TEST_CASE("a missing desktop is added when a window needs it") {
    const DesktopPlan plan = PlanDesktops(Saved({"{A}", "{B}"}), {"{A}"}, {true, true});
    CHECK(plan.target == std::vector<int>{0, 1});
    CHECK(plan.toCreate == 1);
}

TEST_CASE("a missing desktop that nothing needs is not added") {
    const DesktopPlan plan = PlanDesktops(Saved({"{A}", "{B}", "{C}"}), {"{A}"}, {true, false, true});
    CHECK(plan.target == std::vector<int>{0, -1, 1});
    CHECK(plan.toCreate == 1);
    CHECK(plan.TargetFor(1) == -1);
}

TEST_CASE("several missing desktops are added in saved order") {
    const DesktopPlan plan =
        PlanDesktops(Saved({"{A}", "{B}", "{C}"}), {"{X}"}, {true, true, true});
    CHECK(plan.target == std::vector<int>{0, 1, 2});
    CHECK(plan.toCreate == 2);
}

TEST_CASE("unknown saved desktop numbers have no target") {
    const DesktopPlan plan = PlanDesktops(Saved({"{A}"}), {"{A}"}, {true});
    CHECK(plan.TargetFor(-1) == -1);
    CHECK(plan.TargetFor(5) == -1);
    CHECK(plan.TargetFor(0) == 0);
}

TEST_CASE("a snapshot with no desktop list plans nothing") {
    const DesktopPlan plan = PlanDesktops({}, {"{A}", "{B}"}, {});
    CHECK(plan.target.empty());
    CHECK(plan.toCreate == 0);
}
