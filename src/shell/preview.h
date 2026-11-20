#pragma once

#include <functional>
#include <string>
#include <vector>

#include "adapters/adapter.h"
#include "core/config.h"
#include "core/snapshot.h"
#include "restore/orchestrator.h"

namespace reopener {

// How an app is named to the user.
using AppNamer = std::function<std::string(const AppRecord&)>;

// The name a person knows an app by: its program's description ("Google Chrome"), or its file
// name without ".exe".
std::string FriendlyAppName(const AppRecord& app);

// One line item of the confirm dialog: an app, how many of its windows, and for the windows
// that will not come back, why.
struct PreviewEntry {
    std::string name;
    int windows = 0;
    std::string reason;  // only for notReopened

    bool operator==(const PreviewEntry&) const = default;
};

// What "restart and reopen" would bring back if the layout were saved now.
struct ExitPreview {
    int windows = 0;   // windows that will come back, either way
    int desktops = 0;  // distinct virtual desktops they are on
    // Apps whose folders, projects, documents or tabs come back, by an adapter or a command
    // from config.json.
    std::vector<PreviewEntry> reopened;
    // Apps that are started again and placed; what they show is up to them.
    std::vector<PreviewEntry> started;
    std::vector<PreviewEntry> notReopened;
};

// Asks each app's adapter, as a restore at the next sign-in would, with every window missing
// and nothing running.
ExitPreview PreviewExit(const Snapshot& snapshot, const Probe& probe, const Config& config,
                        const AppNamer& nameOf);

// "Reopen 14 windows on 2 desktops when you sign back in?"
std::string PreviewHeadline(const ExitPreview& preview);
// One line per group, such as "Reopened as they were: Chrome (3), Cursor (2)".
std::string PreviewBody(const ExitPreview& preview);

// The notification at the end of a restore.
struct Notice {
    std::string title;
    std::string text;
};
Notice SummariseRestore(const Snapshot& saved, const RestoreReport& report, const AppNamer& nameOf);

}  // namespace reopener
