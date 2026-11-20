#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/snapshot.h"

namespace reopener {

// One thing to start in order to bring windows back.
struct LaunchStep {
    enum class Kind {
        Process,      // start exe with args
        PackagedApp,  // activate a store or MSIX app by its app user model ID
    };
    Kind kind = Kind::Process;
    std::string exe;
    std::vector<std::string> args;
    std::string cwd;    // empty: the program's own folder
    std::string aumid;  // PackagedApp only
    // The saved windows (indexes into the app's windows) this step brings back. Empty: every
    // window the plan covers that no other step names.
    std::vector<size_t> windows;

    bool operator==(const LaunchStep&) const = default;
};

// What a restore asks of an adapter for one saved app.
struct LaunchRequest {
    std::vector<size_t> missing;  // saved windows that are wanted and not open
    std::vector<size_t> open;     // saved windows that are open, wanted or not
};

struct LaunchPlan {
    std::vector<LaunchStep> steps;
    // Why nothing is started. Empty when there are steps, and also when the only reason is
    // that the app is already running.
    std::string refusal;
    // Missing windows the steps will not bring back, and why (window index -> reason).
    std::map<size_t, std::string> skipped;
    // Missing windows that come back with less than was saved (window index -> what is lost).
    std::map<size_t, std::string> notes;
};

struct Timeouts {
    int appearMs = 30000;  // from launch to the first window
    int quietMs = 8000;    // after a window arrives, how long to wait for the next one
    int settleMs = 1000;   // how long a new window is left alone before it is placed again
};

// What an adapter may ask about this machine. Unit tests supply their own.
struct Probe {
    std::function<bool(const std::string& path)> fileExists;
    // A folder that can be opened: a directory, or a shell location such as This PC.
    std::function<bool(const std::string& location)> folderExists;
    // Contents of a small text file; empty when it cannot be read.
    std::function<std::string(const std::string& path)> readFile;
    std::string localAppData;    // %LOCALAPPDATA%
    std::string roamingAppData;  // %APPDATA%
};
Probe SystemProbe();

// An adapter's view on whether a live window can be a saved one.
struct MatchOpinion {
    bool veto = false;  // it cannot be: a different document, project or profile
    int bonus = 0;      // added to the score when it positively is the same
};

// Decides, for one kind of application, what extra state to save, which open window is which
// saved one, and how to bring missing windows back.
class AppAdapter {
public:
    virtual ~AppAdapter() = default;
    virtual const char* Name() const = 0;
    virtual bool Claims(const AppRecord& app) const = 0;

    // Called once per captured app, with its windows filled in. Adds what the other hooks
    // need, and removes anything that must not be stored. Runs for every capture, including
    // the ones a restore takes of the current state, so both sides of a match have it.
    virtual void Capture(AppRecord&) const {}

    virtual MatchOpinion Match(const AppRecord& /*savedApp*/, const WindowRecord& /*saved*/,
                               const AppRecord& /*liveApp*/, const WindowRecord& /*live*/) const {
        return {};
    }

    virtual LaunchPlan PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                  const Probe& probe) const = 0;

    // Called once for each saved window a restore started, when its new window (`hwnd`)
    // first shows up and before it is placed. For what can only be done to a live window.
    virtual void Arrived(const AppRecord& /*app*/, const WindowRecord& /*saved*/,
                         std::uint64_t /*hwnd*/) const {}
    virtual Timeouts GetTimeouts(const AppRecord&) const { return {}; }
};

// The adapter that handles this app. Never fails: the generic adapter claims everything.
const AppAdapter& AdapterFor(const AppRecord& app);

// Small helpers the adapters share. Paths use either slash.
std::string FileNameOf(std::string_view path);   // last component
std::string FolderOf(std::string_view path);     // everything before it, no trailing slash
// For comparing two paths: lower case, backslashes, no trailing slash.
std::string NormalizePath(std::string_view path);
// The value of the argument after `name` (compared without case), or of `name=value`.
std::string ArgValue(const std::vector<std::string>& args, std::string_view name);

}  // namespace reopener
