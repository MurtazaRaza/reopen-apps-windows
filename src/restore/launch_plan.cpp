#include "restore/launch_plan.h"

#include <algorithm>
#include <set>

namespace reopener {

std::vector<AppNeed> FindNeeds(const Snapshot& saved, const std::vector<WindowMatch>& matches,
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
                need.request.open.push_back(w);
            } else if (included(a, w)) {
                need.request.missing.push_back(w);
            }
        }
        if (!need.request.missing.empty()) needs.push_back(std::move(need));
    }
    return needs;
}

LaunchPlan PlanFor(const AppRecord& app, const LaunchRequest& request, const Probe& probe,
                   const Config& config) {
    const AppRule* rule = FindRule(config, app);
    if (!rule || !rule->launch) return AdapterFor(app).PlanLaunch(app, request, probe);

    LaunchPlan plan;
    if (!request.open.empty()) return plan;  // running: the command would not add windows
    if (app.elevated) {
        plan.refusal = "it runs as administrator";
        return plan;
    }
    LaunchStep step;
    step.exe = rule->launch->exe;
    step.args = rule->launch->args;
    step.cwd = rule->launch->cwd;
    plan.steps.push_back(std::move(step));
    return plan;
}

Timeouts TimeoutsFor(const AppRecord& app, const Config& config) {
    Timeouts timeouts = AdapterFor(app).GetTimeouts(app);
    if (const AppRule* rule = FindRule(config, app)) {
        if (rule->appearTimeoutMs) timeouts.appearMs = *rule->appearTimeoutMs;
        if (rule->settleMs) timeouts.settleMs = *rule->settleMs;
    }
    return timeouts;
}

std::vector<LaunchGroup> GroupSteps(const LaunchPlan& plan, const LaunchRequest& request) {
    // Only windows that were asked for and not given up on can be expected.
    std::set<size_t> expectable;
    for (const size_t w : request.missing) {
        if (!plan.skipped.contains(w)) expectable.insert(w);
    }

    std::vector<LaunchGroup> groups;
    LaunchGroup shared;
    std::set<size_t> named;
    for (const LaunchStep& step : plan.steps) {
        if (step.windows.empty()) {
            shared.steps.push_back(step);
            continue;
        }
        LaunchGroup group;
        group.steps.push_back(step);
        for (const size_t w : step.windows) {
            if (expectable.contains(w) && named.insert(w).second) group.windows.push_back(w);
        }
        groups.push_back(std::move(group));
    }

    if (!shared.steps.empty()) {
        for (const size_t w : expectable) {
            if (!named.contains(w)) shared.windows.push_back(w);
        }
        groups.insert(groups.begin(), std::move(shared));
    }
    return groups;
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
