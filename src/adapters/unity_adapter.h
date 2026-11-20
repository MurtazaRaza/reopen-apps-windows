#pragma once

#include <string>
#include <vector>

#include "adapters/adapter.h"

namespace reopener {

// The project folder named by -projectPath on a Unity editor's command line; empty when the
// argument is not there.
std::string UnityProjectFromArgs(const std::vector<std::string>& args);

// The project a captured editor had open; empty when it was not recorded.
std::string UnityProject(const AppRecord& app);

// Unity editors: one process per project, all the same program with the same window class,
// so the project path is what tells them apart. An editor started by the Hub carries Hub and
// licensing arguments that must be neither stored nor replayed; only the project is kept.
class UnityAdapter final : public AppAdapter {
public:
    const char* Name() const override { return "unity"; }
    bool Claims(const AppRecord& app) const override;
    void Capture(AppRecord& app) const override;
    MatchOpinion Match(const AppRecord& savedApp, const WindowRecord& saved,
                       const AppRecord& liveApp, const WindowRecord& live) const override;
    LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                          const Probe& probe) const override;
    Timeouts GetTimeouts(const AppRecord&) const override;

    // The part of Capture that needs nothing from the system. `cwdIsProject` says whether the
    // editor's working folder looks like a Unity project, the fallback when it was started
    // without -projectPath.
    static void Strip(AppRecord& app, bool cwdIsProject);
};

}  // namespace reopener
