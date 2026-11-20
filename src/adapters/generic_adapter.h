#pragma once

#include "adapters/adapter.h"

namespace reopener {

// True for store and MSIX apps, which are started by app user model ID and not by path: their
// install folder changes with every update.
bool IsPackagedApp(const AppRecord& app);

// Relaunches an app the way it was started: same program, arguments and working folder.
// Knows a few install layouts where the saved program is not the one to start.
class GenericAdapter final : public AppAdapter {
public:
    const char* Name() const override { return "generic"; }
    bool Claims(const AppRecord&) const override { return true; }
    LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                          const Probe& probe) const override;
};

}  // namespace reopener
