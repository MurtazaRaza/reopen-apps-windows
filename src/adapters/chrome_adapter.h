#pragma once

#include <string>
#include <vector>

#include "adapters/adapter.h"

namespace reopener {

// The profile folder ("Default", "Profile 2") behind the ID Chrome puts on that profile's
// windows ("Chrome", "Chrome.UserData.Profile2"). `localState` is the text of the Local State
// file in the user data folder, which lists the profiles; without it the common names are
// guessed. Empty when it cannot be told.
std::string ChromeProfileFolder(const std::string& windowId, const std::string& localState);

// Whether this Chrome opens its profile picker when started without a profile named, going by
// the same Local State text. When it does, such a start restores no windows at all.
bool ChromeShowsPickerAtStartup(const std::string& localState);

// Chrome: one process holds the windows of every profile, and their tabs cannot be read from
// outside, so this leans on Chrome's own session restore. Windows of different profiles are
// never taken for each other.
class ChromeAdapter final : public AppAdapter {
public:
    const char* Name() const override { return "chrome"; }
    bool Claims(const AppRecord& app) const override;
    void Capture(AppRecord& app) const override;
    MatchOpinion Match(const AppRecord& savedApp, const WindowRecord& saved,
                       const AppRecord& liveApp, const WindowRecord& live) const override;
    LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                          const Probe& probe) const override;
    Timeouts GetTimeouts(const AppRecord&) const override;
};

}  // namespace reopener
