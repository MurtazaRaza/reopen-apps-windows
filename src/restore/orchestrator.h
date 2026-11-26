#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/snapshot.h"
#include "restore/place_only.h"
#include "vdesk/vdesk_controller.h"

namespace reopener {

struct RestoreOptions {
    bool dryRun = false;
    // When not empty, only saved windows whose title or executable name contains this text
    // are restored, and only their apps are started.
    std::string only;
    DesktopMethod desktopMethod = DesktopMethod::Auto;
    // How long to wait for a started app's first window. 0: the app's own default.
    int appearTimeoutMs = 0;
    // Never wait less than this for a first window. Used at sign-in, when everything is slow.
    int minAppearTimeoutMs = 0;
    // A window an app showed and then closed again (a first window it replaced) is waited for
    // this much longer at the end. 0: the default, 30 s.
    int lateWaitMs = 0;
    // Set from another thread to stop: nothing more is started and nothing more is waited for.
    const std::atomic<bool>* cancel = nullptr;
    // Called with one line of text as things happen, for a caller that shows progress.
    std::function<void(const std::string&)> progress;
    // Called as started apps' windows show up: how many of the windows being reopened are
    // done (shown, or given up on) out of how many. Not called when nothing is started.
    std::function<void(int done, int total)> counts;
};

enum class LaunchStatus {
    Launched,        // started
    WouldLaunch,     // dry run: would be started
    AlreadyRunning,  // some of its windows are open and it cannot reopen the others
    Refused,         // deliberately not started; detail, or each window's reason, says why
    Failed,          // could not be started; detail says why
};

// What happened to one saved app that had windows missing.
struct AppOutcome {
    size_t app = 0;  // index into the saved snapshot's apps
    LaunchStatus status = LaunchStatus::Launched;
    std::vector<std::string> commands;  // what was, or would be, started
    std::string detail;
    int expected = 0;       // windows the commands should bring back
    int arrived = 0;        // how many of those showed up
    bool timedOut = false;  // gave up waiting for the rest
    // Per saved window (index into the app's windows):
    std::set<size_t> started;               // a command was, or would be, run for it
    std::map<size_t, std::string> skipped;  // deliberately not reopened, and why
    std::map<size_t, std::string> notes;    // reopened with less than was saved
    std::map<size_t, std::string> errors;   // its command could not be run
};

struct RestoreReport {
    PlaceReport place;             // every wanted window; empty when cancelled
    std::vector<AppOutcome> apps;  // only apps that had windows missing
    bool cancelled = false;

    size_t Count(LaunchStatus status) const;
};

// The full restore: starts the saved apps that are not open, waits for their windows, and puts
// every window back in its place and on its virtual desktop.
// COM must be initialised on the calling thread, which must not be needed for anything else
// meanwhile: this returns only when every app has shown its windows or timed out.
RestoreReport RestoreAll(const Snapshot& saved, const RestoreOptions& options);

}  // namespace reopener
