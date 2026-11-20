#pragma once

#include <atomic>
#include <functional>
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
    // Set from another thread to stop: nothing more is started and nothing more is waited for.
    const std::atomic<bool>* cancel = nullptr;
    // Called with one line of text as things happen, for a caller that shows progress.
    std::function<void(const std::string&)> progress;
};

enum class LaunchStatus {
    Launched,        // started
    WouldLaunch,     // dry run: would be started
    AlreadyRunning,  // some of its windows are open; the missing ones are not reopened
    Refused,         // deliberately not started; detail says why
    Failed,          // could not be started; detail says why
};

// What happened to one saved app that had windows missing.
struct AppOutcome {
    size_t app = 0;  // index into the saved snapshot's apps
    LaunchStatus status = LaunchStatus::Launched;
    std::string command;  // what was, or would be, started
    std::string detail;
    int expected = 0;       // windows that were missing
    int arrived = 0;        // how many of those showed up
    bool timedOut = false;  // gave up waiting for the rest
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
