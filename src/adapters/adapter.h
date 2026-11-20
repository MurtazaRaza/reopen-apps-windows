#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/snapshot.h"

namespace reopener {

// One thing to start in order to bring an app back.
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

    bool operator==(const LaunchStep&) const = default;
};

struct LaunchPlan {
    std::vector<LaunchStep> steps;
    // Why the app is deliberately not relaunched. Empty when there are steps.
    std::string refusal;
};

struct Timeouts {
    int appearMs = 30000;  // from launch to the first window
    int quietMs = 8000;    // after a window arrives, how long to wait for the next one
    int settleMs = 1000;   // how long a new window is left alone before it is placed
};

// What an adapter may ask about this machine. Unit tests supply their own.
struct Probe {
    std::function<bool(const std::string& path)> fileExists;
};
Probe SystemProbe();

// Decides, for one kind of application, how to bring it back. Extra capture and window
// matching hooks join this interface when the first dedicated adapter needs them.
class AppAdapter {
public:
    virtual ~AppAdapter() = default;
    virtual const char* Name() const = 0;
    virtual bool Claims(const AppRecord& app) const = 0;
    virtual LaunchPlan PlanLaunch(const AppRecord& app, const Probe& probe) const = 0;
    virtual Timeouts GetTimeouts(const AppRecord&) const { return {}; }
};

// The adapter that handles this app. Never fails: the generic adapter claims everything.
const AppAdapter& AdapterFor(const AppRecord& app);

}  // namespace reopener
