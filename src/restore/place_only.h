#pragma once

#include <string>
#include <vector>

#include "core/snapshot.h"
#include "restore/layout.h"

namespace reopener {

struct PlaceOptions {
    bool dryRun = false;
    // When not empty, only saved windows whose title or executable name contains this text
    // (case-insensitive) are touched, and they are not raised above other windows.
    std::string only;
};

enum class PlaceStatus {
    InPlace,     // already where it belongs
    Moved,       // placed and verified
    WouldMove,   // dry run: needs placing
    NotOpen,     // no live window matches
    Elevated,    // the app runs as administrator; a normal process cannot move it
    Failed,      // tried, but the window is not where it should be
};

struct PlaceOutcome {
    size_t app = 0;     // index into the saved snapshot's apps
    size_t window = 0;  // index into that app's windows
    PlaceStatus status = PlaceStatus::NotOpen;
    PlacementTarget target;
    std::string detail;        // why it failed, or what is off
    bool adjusted = false;     // the saved rectangle was changed to fit the current display
    bool wrongDesktop = false; // open, but on a different virtual desktop than saved
    int liveDesktop = -1;
};

struct PlaceReport {
    std::vector<PlaceOutcome> outcomes;   // in saved Z-order, front first
    std::vector<MonitorRecord> monitors;  // the displays the targets were computed for
    bool zOrderRestored = false;
    bool focusRestored = false;
    bool focusFailed = false;  // tried to give focus back and Windows refused

    size_t Count(PlaceStatus status) const;
};

const char* PlaceStatusName(PlaceStatus status);

// Moves windows that are already open back to where the snapshot says they were. Launches
// nothing and does not move windows between virtual desktops.
// COM must be initialised on the calling thread.
PlaceReport RestorePlaceOnly(const Snapshot& saved, const PlaceOptions& options);

}  // namespace reopener
