#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/snapshot.h"

namespace reopener {

// Identifies "the same application" across a save and a later run: the executable path, or
// the app user model ID for store apps, which all share one host executable.
std::string AppKey(const AppRecord& app);

// Removes the per-launch parts some frameworks put in window class names (WPF appends a
// fresh GUID each run, MFC appends handle values, Windows Forms appends a per-process hash).
std::string NormalizeClass(std::string_view cls);

// Lower-cases, trims and strips unsaved-document markers.
std::string NormalizeTitle(std::string_view title);

// Fraction, 0 to 1, of title segments (the parts between " - " or " | ") the two titles share.
double TitleSimilarity(std::string_view a, std::string_view b);

struct MatchContext {
    // Both windows belong to the same process in the same sign-in, so equal window handles
    // really are the same window.
    bool sameProcess = false;
    // The two apps were started with identical arguments.
    bool sameArgs = false;
};

// How well a live window fits a saved one. Negative means it cannot be the same window.
int ScoreWindow(const WindowRecord& saved, const WindowRecord& live, const MatchContext& context);

struct WindowMatch {
    size_t savedApp = 0;
    size_t savedWindow = 0;
    size_t liveApp = 0;
    size_t liveWindow = 0;
    int score = 0;
};

// Whether a live app is the saved one: the same executable, or the same app user model ID.
// The ID covers apps whose install folder changes with every update.
bool SameApp(const AppRecord& saved, const AppRecord& live);

struct MatchHints {
    // Processes that count as a saved app's own even though SameApp says no: the ones a
    // restore started for it, and their descendants. Saved app index -> process IDs.
    std::map<size_t, std::set<std::uint32_t>> adopted;
};

// Pairs saved windows with live ones, best fits first; each window is used at most once.
// Windows are only ever paired within the same application. `live` is a snapshot of the
// current state, so both sides are plain data.
std::vector<WindowMatch> MatchWindows(const Snapshot& saved, const Snapshot& live,
                                      const MatchHints& hints = {});

}  // namespace reopener
