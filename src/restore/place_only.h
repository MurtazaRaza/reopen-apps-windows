#pragma once

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/snapshot.h"
#include "restore/layout.h"
#include "restore/matcher.h"
#include "vdesk/vdesk_controller.h"

namespace reopener {

struct PlaceOptions {
    bool dryRun = false;
    // When not empty, only saved windows whose title or executable name contains this text
    // (case-insensitive) are touched; they are not raised above other windows and the desktop
    // on screen is left alone.
    std::string only;
    DesktopMethod desktopMethod = DesktopMethod::Auto;

    // The rest is for the full restore, which places windows as the apps it started show them.
    // When set, only these saved windows (app index, window index) are touched.
    std::optional<std::set<std::pair<size_t, size_t>>> windows;
    // Stacking order, the desktop on screen and focus. Off for the intermediate passes.
    bool finalize = true;
    MatchHints hints;
};

// The --only rule: the window's title or its app's executable name contains the text.
bool MatchesOnlyFilter(const AppRecord& app, const WindowRecord& window, const std::string& only);

enum class PlaceStatus {
    InPlace,     // already where it belongs
    Moved,       // placed and verified
    WouldMove,   // dry run: needs placing
    WouldLaunch, // dry run of a full restore: its app would be started
    Reopened,    // full restore: its app was started and the window is in place
    NotOpen,     // no live window matches
    Elevated,    // the app runs as administrator; a normal process cannot move it
    Failed,      // tried, but the window is not where it should be
};

struct PlaceOutcome {
    size_t app = 0;     // index into the saved snapshot's apps
    size_t window = 0;  // index into that app's windows
    PlaceStatus status = PlaceStatus::NotOpen;
    PlacementTarget target;
    std::string detail;     // why it failed, or what is off
    bool adjusted = false;  // the saved rectangle was changed to fit the current display

    // Virtual desktops, as positions in the current desktop list. -1 when unknown.
    int targetDesktop = -1;     // where it belongs; may be a desktop that had to be added
    int liveDesktop = -1;       // where it was found
    bool desktopMoved = false;  // it was moved (dry run: would be moved) between desktops
    bool wrongDesktop = false;  // it is on another desktop than it belongs on and stays there
};

struct PlaceReport {
    std::vector<PlaceOutcome> outcomes;   // in saved Z-order, front first
    std::vector<MonitorRecord> monitors;  // the displays the targets were computed for
    bool zOrderRestored = false;
    bool focusRestored = false;
    bool focusFailed = false;  // tried to give focus back and Windows refused

    DesktopMethod desktopMethod = DesktopMethod::None;  // the method that was in use
    std::string desktopNote;       // why the internal method was not used; empty when it was
    int desktopsCreated = 0;       // dry run: how many would be created
    int switchedToDesktop = -1;    // position of the desktop it switched to (dry run: would)
    std::string desktopError;      // adding or switching desktops failed

    size_t Count(PlaceStatus status) const;
};

const char* PlaceStatusName(PlaceStatus status);

// Moves windows that are already open back to where the snapshot says they were, including
// onto the virtual desktop they were on. Launches nothing.
// COM must be initialised on the calling thread.
PlaceReport RestorePlaceOnly(const Snapshot& saved, const PlaceOptions& options);

}  // namespace reopener
