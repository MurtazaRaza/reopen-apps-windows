#include "restore/launch_plan.h"

namespace reopener {

std::vector<AppNeed> DecideLaunches(
    const Snapshot& saved, const std::vector<WindowMatch>& matches,
    const std::function<bool(size_t app, size_t window)>& included) {
    std::vector<std::vector<bool>> open(saved.apps.size());
    for (size_t a = 0; a < saved.apps.size(); ++a) open[a].resize(saved.apps[a].windows.size());
    for (const WindowMatch& m : matches) {
        if (m.savedApp < open.size() && m.savedWindow < open[m.savedApp].size()) {
            open[m.savedApp][m.savedWindow] = true;
        }
    }

    std::vector<AppNeed> needs;
    for (size_t a = 0; a < saved.apps.size(); ++a) {
        AppNeed need;
        need.app = a;
        for (size_t w = 0; w < open[a].size(); ++w) {
            if (open[a][w]) {
                ++need.open;
            } else if (included(a, w)) {
                ++need.missing;
            }
        }
        if (need.missing == 0) continue;
        need.decision = need.open == 0 ? LaunchDecision::Launch : LaunchDecision::AlreadyRunning;
        needs.push_back(need);
    }
    return needs;
}

WaitVerdict JudgeWait(const WaitState& state, const Timeouts& timeouts, std::int64_t now) {
    if (state.arrived >= state.expected) return WaitVerdict::Complete;
    if (state.arrived == 0) {
        return now - state.launchedAt >= timeouts.appearMs ? WaitVerdict::TimedOut
                                                           : WaitVerdict::Waiting;
    }
    return now - state.lastArrivalAt >= timeouts.quietMs ? WaitVerdict::TimedOut
                                                         : WaitVerdict::Waiting;
}

}  // namespace reopener
