#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "adapters/adapter.h"
#include "core/snapshot.h"
#include "restore/matcher.h"

namespace reopener {

enum class LaunchDecision {
    Launch,          // none of the app's windows is open
    AlreadyRunning,  // some of its windows are open; starting it again would not bring the rest
};

// A saved app with at least one window that is not open.
struct AppNeed {
    size_t app = 0;   // index into the saved snapshot's apps
    int missing = 0;  // wanted windows with no live counterpart
    int open = 0;     // windows of this app that are open, wanted or not
    LaunchDecision decision = LaunchDecision::Launch;
};

// Works out which saved apps have to be started. `matches` pairs saved windows with open
// ones; `included` says which saved windows the user asked for (app index, window index).
std::vector<AppNeed> DecideLaunches(
    const Snapshot& saved, const std::vector<WindowMatch>& matches,
    const std::function<bool(size_t app, size_t window)>& included);

// Progress of one launched app. Times are milliseconds on any steady clock.
struct WaitState {
    int expected = 0;  // windows it should show
    int arrived = 0;   // windows that have shown up
    std::int64_t launchedAt = 0;
    std::int64_t lastArrivalAt = 0;  // when the newest window showed up
};

enum class WaitVerdict { Waiting, Complete, TimedOut };

// Whether to keep waiting for an app's windows: until all are there, until the first one is
// overdue, or until no further window has followed the last one for a while.
WaitVerdict JudgeWait(const WaitState& state, const Timeouts& timeouts, std::int64_t now);

}  // namespace reopener
