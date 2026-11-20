#pragma once

#include <cstdint>
#include <functional>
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

// With config.json's "explorerTabs" on: the folders a reopened window's tabs are given, in
// order. The tab that was showing goes last, because a tab added to Explorer is the one it
// shows; the others keep their order, and those whose folder is gone are left out. Empty
// when there is nothing to add.
std::vector<std::string> ExplorerTabPlan(const WindowRecord& window,
                                         const std::function<bool(const std::string&)>& folderExists);

// Gives a newly opened Explorer window (one tab) the tabs of a plan. False when Explorer did
// not add a tab; the window then still shows the plan's last folder. COM must be initialised.
bool OpenExplorerTabs(std::uint64_t hwnd, const std::vector<std::string>& plan);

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
    void Arrived(const AppRecord& app, const WindowRecord& saved, std::uint64_t hwnd) const override;

    // Writes a window's tabs into its record. Separate from Capture so it can be tested.
    static void Record(WindowRecord& window, const ExplorerTabs& tabs);
};

}  // namespace reopener
