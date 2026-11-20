#pragma once

#include <string>
#include <vector>

#include "adapters/adapter.h"

namespace reopener {

// One window in the list Cursor keeps of what it has open.
struct CursorEntry {
    std::string uri;         // file:///e%3A/Projs/thing, or a remote or workspace-file URI
    bool workspace = false;  // a .code-workspace file rather than a folder

    bool operator==(const CursorEntry&) const = default;
};

// Reads the window list out of Cursor's storage.json. Empty when it has another shape.
std::vector<CursorEntry> ParseCursorWindows(const std::string& storageJson);

// A file: URI as a Windows path; empty for any other kind of URI.
std::string CursorUriToPath(const std::string& uri);

// The name Cursor shows for an entry in its window titles.
std::string CursorRootName(const CursorEntry& entry);

// Whether a Cursor started with no arguments reopens every window it had, going by the text
// of its settings.json. True unless window.restoreWindows says otherwise.
bool CursorRestoresAllWindows(const std::string& settingsJson);

// Cursor (a VS Code fork): one process, one window per folder. Started with no arguments it
// reopens what it had; a single folder is reopened with --new-window.
class CursorAdapter final : public AppAdapter {
public:
    const char* Name() const override { return "cursor"; }
    bool Claims(const AppRecord& app) const override;
    void Capture(AppRecord& app) const override;
    MatchOpinion Match(const AppRecord& savedApp, const WindowRecord& saved,
                       const AppRecord& liveApp, const WindowRecord& live) const override;
    LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                          const Probe& probe) const override;

    // The part of Capture that needs nothing from the system: gives each window the entry
    // whose name its title carries.
    static void Assign(AppRecord& app, const std::vector<CursorEntry>& entries);
};

}  // namespace reopener
