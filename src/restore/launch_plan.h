#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "adapters/adapter.h"
#include "core/config.h"
#include "core/snapshot.h"
#include "restore/matcher.h"

namespace reopener {

// A saved app with at least one wanted window that is not open.
struct AppNeed {
    size_t app = 0;  // index into the saved snapshot's apps
    // What its adapter is asked to bring back, and what it has to work around.
    LaunchRequest request;
};

// Finds the saved apps that have windows missing. `matches` pairs saved windows with open
// ones; `included` says which saved windows the user asked for (app index, window index).
// Whether and how each one is started is its adapter's decision.
std::vector<AppNeed> FindNeeds(const Snapshot& saved, const std::vector<WindowMatch>& matches,
                               const std::function<bool(size_t app, size_t window)>& included);

// What to start for one app: its adapter's plan, unless config.json gives the app its own
// command. That command is run once, when none of the app's windows are open, and is
// expected to bring back every missing window.
LaunchPlan PlanFor(const AppRecord& app, const LaunchRequest& request, const Probe& probe,
                   const Config& config);

// The app's adapter's timeouts, with config.json's overrides for that app.
Timeouts TimeoutsFor(const AppRecord& app, const Config& config);

// A group of steps that is started together and waited for together.
struct LaunchGroup {
    std::vector<LaunchStep> steps;
    std::vector<size_t> windows;  // the saved windows it should bring back, in order
};

// Splits an adapter's plan into the groups a restore waits for separately. A step that names
// its windows is its own group, so that one slow or failed window does not hold up the
// others and each can be started on its own virtual desktop. Steps that name none share one
// group, which expects every missing window that is neither skipped nor named elsewhere.
std::vector<LaunchGroup> GroupSteps(const LaunchPlan& plan, const LaunchRequest& request);

// Progress of one launched group. Times are milliseconds on any steady clock.
struct WaitState {
    int expected = 0;  // windows it should show
    int arrived = 0;   // windows that have shown up
    std::int64_t launchedAt = 0;
    std::int64_t lastArrivalAt = 0;  // when the newest window showed up
};

enum class WaitVerdict { Waiting, Complete, TimedOut };

// Whether to keep waiting for windows: until all are there, until the first one is overdue,
// or until no further window has followed the last one for a while.
WaitVerdict JudgeWait(const WaitState& state, const Timeouts& timeouts, std::int64_t now);

}  // namespace reopener
