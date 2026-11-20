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

}  // namespace

TEST_CASE("an app with no window open is launched") {
    const std::vector<AppNeed> needs = DecideLaunches(Saved({2}), {}, kAll);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].app == 0);
    CHECK(needs[0].missing == 2);
    CHECK(needs[0].open == 0);
    CHECK(needs[0].decision == LaunchDecision::Launch);
}

TEST_CASE("an app with every window open needs nothing") {
    CHECK(DecideLaunches(Saved({2}), {Open(0, 0), Open(0, 1)}, kAll).empty());
    CHECK(DecideLaunches(Saved({}), {}, kAll).empty());
}

TEST_CASE("an app with some windows open is not launched again") {
    const std::vector<AppNeed> needs = DecideLaunches(Saved({3}), {Open(0, 1)}, kAll);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].missing == 2);
    CHECK(needs[0].open == 1);
    CHECK(needs[0].decision == LaunchDecision::AlreadyRunning);
}

TEST_CASE("each saved app is decided separately") {
    // Two editors saved as two processes: one is open, the other is not.
    const std::vector<AppNeed> needs = DecideLaunches(Saved({1, 1, 2}), {Open(0, 0)}, kAll);
    REQUIRE(needs.size() == 2);
    CHECK(needs[0].app == 1);
    CHECK(needs[0].decision == LaunchDecision::Launch);
    CHECK(needs[1].app == 2);
    CHECK(needs[1].missing == 2);
}

TEST_CASE("windows outside the filter are not asked for but still count as open") {
    const auto onlyFirst = [](size_t, size_t window) { return window == 0; };

    // The wanted window is missing and nothing is open: launch for that one window.
    std::vector<AppNeed> needs = DecideLaunches(Saved({2}), {}, onlyFirst);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].missing == 1);
    CHECK(needs[0].decision == LaunchDecision::Launch);

    // The wanted window is missing but an unwanted one is open: the app is running.
    needs = DecideLaunches(Saved({2}), {Open(0, 1)}, onlyFirst);
    REQUIRE(needs.size() == 1);
    CHECK(needs[0].decision == LaunchDecision::AlreadyRunning);

    // Only the unwanted window is missing: nothing to do.
    CHECK(DecideLaunches(Saved({2}), {Open(0, 0)}, onlyFirst).empty());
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
}
