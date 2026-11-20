#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "adapters/adapter.h"

namespace reopener {

// The folders one Explorer window shows, one per tab.
struct ExplorerTabs {
    // Parsing names: a path for a real folder, "::{...}" for a place such as This PC.
    std::vector<std::string> folders;
    int active = -1;  // index of the tab on screen; -1 when it could not be told
};

// Asks the shell for every open Explorer window, by top-level window handle.
// COM must be initialised on the calling thread.
std::map<std::uint64_t, ExplorerTabs> QueryExplorerWindows();

// The folder a captured Explorer window shows; empty when it was not recorded.
std::string ExplorerFolder(const WindowRecord& window);

// File Explorer: every window lives in one process, so windows are told apart by folder and
// each missing one is opened by itself.
class ExplorerAdapter final : public AppAdapter {
public:
    const char* Name() const override { return "explorer"; }
    bool Claims(const AppRecord& app) const override;
    void Capture(AppRecord& app) const override;
    MatchOpinion Match(const AppRecord& savedApp, const WindowRecord& saved,
                       const AppRecord& liveApp, const WindowRecord& live) const override;
    LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                          const Probe& probe) const override;

    // Writes a window's tabs into its record. Separate from Capture so it can be tested.
    static void Record(WindowRecord& window, const ExplorerTabs& tabs);
};

}  // namespace reopener
