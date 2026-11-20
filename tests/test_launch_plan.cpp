#include <doctest/doctest.h>

#include "restore/launch_plan.h"

using namespace reopener;

namespace {

Snapshot Saved(std::vector<int> windowsPerApp) {
    Snapshot s;
    for (int count : windowsPerApp) {
        AppRecord app;
        app.windows.resize(static_cast<size_t>(count));
        s.apps.push_back(std::move(app));
    }
    return s;
}

WindowMatch Open(size_t app, size_t window) {
    WindowMatch m;
    m.savedApp = app;
    m.savedWindow = window;
    return m;
}

const auto kAll = [](size_t, size_t) { return true; };

using Indexes = std::vector<size_t>;

LaunchStep Step(std::string exe, Indexes windows = {}) {
    LaunchStep step;
    step.exe = std::move(exe);
    step.windows = std::move(windows);
    return step;
}

}  // namespace

TEST_CASE("an app with no window open has all of them missing") {
    const std::vector<AppNeed> needs = FindNeeds(Saved({2}), {}, kAll);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].app == 0);
    CHECK(needs[0].request.missing == Indexes{0, 1});
    CHECK(needs[0].request.open.empty());
}

TEST_CASE("an app with every window open needs nothing") {
    CHECK(FindNeeds(Saved({2}), {Open(0, 0), Open(0, 1)}, kAll).empty());
    CHECK(FindNeeds(Saved({}), {}, kAll).empty());
}

TEST_CASE("an app with some windows open reports both kinds") {
    const std::vector<AppNeed> needs = FindNeeds(Saved({3}), {Open(0, 1)}, kAll);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].request.missing == Indexes{0, 2});
    CHECK(needs[0].request.open == Indexes{1});
}

TEST_CASE("each saved app is looked at separately") {
    // Two editors saved as two processes: one is open, the other is not.
    const std::vector<AppNeed> needs = FindNeeds(Saved({1, 1, 2}), {Open(0, 0)}, kAll);
    REQUIRE(needs.size() == 2);
    CHECK(needs[0].app == 1);
    CHECK(needs[0].request.open.empty());
    CHECK(needs[1].app == 2);
    CHECK(needs[1].request.missing.size() == 2);
}

TEST_CASE("windows outside the filter are not asked for but still count as open") {
    const auto onlyFirst = [](size_t, size_t window) { return window == 0; };

    // The wanted window is missing and nothing is open.
    std::vector<AppNeed> needs = FindNeeds(Saved({2}), {}, onlyFirst);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].request.missing == Indexes{0});
    CHECK(needs[0].request.open.empty());

    // The wanted window is missing but an unwanted one is open: the adapter is told.
    needs = FindNeeds(Saved({2}), {Open(0, 1)}, onlyFirst);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].request.open == Indexes{1});

    // Only the unwanted window is missing: nothing to do.
    CHECK(FindNeeds(Saved({2}), {Open(0, 0)}, onlyFirst).empty());
}

TEST_CASE("steps that name no windows share one group expecting everything missing") {
    LaunchPlan plan;
    plan.steps = {Step("a.exe"), Step("b.exe")};
    LaunchRequest request;
    request.missing = {0, 2, 3};

    const std::vector<LaunchGroup> groups = GroupSteps(plan, request);
    REQUIRE(groups.size() == 1);
    CHECK(groups[0].steps.size() == 2);
    CHECK(groups[0].windows == Indexes{0, 2, 3});
}

TEST_CASE("a step that names its windows is waited for by itself") {
    LaunchPlan plan;
    plan.steps = {Step("open.exe", {0}), Step("open.exe", {2})};
    LaunchRequest request;
    request.missing = {0, 2};

    const std::vector<LaunchGroup> groups = GroupSteps(plan, request);
    REQUIRE(groups.size() == 2);
    CHECK(groups[0].windows == Indexes{0});
    CHECK(groups[1].windows == Indexes{2});
    CHECK(groups[1].steps.size() == 1);
}

TEST_CASE("skipped windows are expected from no group") {
    LaunchPlan plan;
    plan.steps = {Step("app.exe")};
    plan.skipped[1] = "cannot come back";
    LaunchRequest request;
    request.missing = {0, 1};
    CHECK(GroupSteps(plan, request)[0].windows == Indexes{0});

    // Nor is a window that was not asked for, whatever a step claims.
    LaunchPlan named;
    named.steps = {Step("app.exe", {0, 5})};
    CHECK(GroupSteps(named, request)[0].windows == Indexes{0});
}

TEST_CASE("named and unnamed steps mix: the shared group takes what is left and goes first") {
    LaunchPlan plan;
    plan.steps = {Step("one.exe", {1}), Step("rest.exe")};
    LaunchRequest request;
    request.missing = {0, 1, 2};

    const std::vector<LaunchGroup> groups = GroupSteps(plan, request);
    REQUIRE(groups.size() == 2);
    CHECK(groups[0].steps[0].exe == "rest.exe");
    CHECK(groups[0].windows == Indexes{0, 2});
    CHECK(groups[1].windows == Indexes{1});
}

TEST_CASE("a plan with no steps has no groups") {
    LaunchRequest request;
    request.missing = {0};
    CHECK(GroupSteps(LaunchPlan{}, request).empty());
}

TEST_CASE("JudgeWait waits for the first window up to the appearance timeout") {
    Timeouts t;
    t.appearMs = 30000;
    t.quietMs = 8000;
    WaitState s{2, 0, 1000, 1000};
    CHECK(JudgeWait(s, t, 1000) == WaitVerdict::Waiting);
    CHECK(JudgeWait(s, t, 30999) == WaitVerdict::Waiting);
    CHECK(JudgeWait(s, t, 31000) == WaitVerdict::TimedOut);
}

TEST_CASE("JudgeWait gives up on further windows after a quiet period") {
    Timeouts t;
    t.appearMs = 30000;
    t.quietMs = 8000;
    WaitState s{3, 1, 1000, 5000};
    CHECK(JudgeWait(s, t, 12999) == WaitVerdict::Waiting);
    CHECK(JudgeWait(s, t, 13000) == WaitVerdict::TimedOut);

    // A slow first window does not shorten the wait for the second one.
    WaitState late{2, 1, 1000, 29000};
    CHECK(JudgeWait(late, t, 32000) == WaitVerdict::Waiting);
}

TEST_CASE("JudgeWait is complete once every window is there") {
    Timeouts t;
    CHECK(JudgeWait(WaitState{2, 2, 0, 500}, t, 999999) == WaitVerdict::Complete);
    CHECK(JudgeWait(WaitState{1, 3, 0, 500}, t, 600) == WaitVerdict::Complete);
    // A group that expects nothing (every window skipped) never waits.
    CHECK(JudgeWait(WaitState{0, 0, 0, 0}, t, 1) == WaitVerdict::Complete);
}
