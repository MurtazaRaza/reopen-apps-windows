#include "restore/place_only.h"

#include <windows.h>

#include <algorithm>
#include <format>
#include <map>

#include "capture/capture.h"
#include "core/log.h"
#include "core/strutil.h"
#include "restore/matcher.h"
#include "restore/placer.h"

namespace reopener {

namespace {

constexpr int kInPlaceTolerance = 1;  // pixels; anything looser and we would skip real drift
constexpr int kVerifyTolerance = 8;   // pixels; the acceptance threshold in the spec
constexpr DWORD kSettleMs = 300;

HWND ToHwnd(std::uint64_t value) {
    return reinterpret_cast<HWND>(static_cast<std::uintptr_t>(value));
}

bool ContainsNoCase(const std::string& haystack, const std::string& needleLower) {
    return ToLowerAscii(haystack).find(needleLower) != std::string::npos;
}

bool PassesFilter(const AppRecord& app, const WindowRecord& window, const std::string& only) {
    if (only.empty()) return true;
    const std::string needle = ToLowerAscii(only);
    const size_t slash = app.exe.find_last_of("\\/");
    const std::string exeName = slash == std::string::npos ? app.exe : app.exe.substr(slash + 1);
    return ContainsNoCase(window.title, needle) || ContainsNoCase(exeName, needle);
}

const WindowRecord* FindByHandle(const Snapshot& snapshot, std::uint64_t hwnd) {
    for (const AppRecord& app : snapshot.apps) {
        for (const WindowRecord& w : app.windows) {
            if (w.hwnd == hwnd) return &w;
        }
    }
    return nullptr;
}

// verb: "now at" before anything was done, "ended at" after a failed attempt.
std::string DescribeDifference(const PlacementTarget& target, const WindowRecord& live,
                               const std::vector<MonitorRecord>& monitors, const char* verb) {
    if (target.show != live.show) {
        return std::format("is {} instead of {}", ShowStateName(live.show),
                           ShowStateName(target.show));
    }
    const Rect want = target.show == ShowState::Normal ? VisibleRect(target, monitors)
                                                       : target.normalRect;
    const Rect have =
        target.show == ShowState::Normal ? VisibleRect(live, monitors) : live.normalRect;
    return std::format("{} {},{} {}x{}", verb, have.left, have.top, have.Width(), have.Height());
}

struct Pending {
    size_t outcome = 0;  // index into report.outcomes
    std::uint64_t hwnd = 0;
    bool applied = false;
};

}  // namespace

size_t PlaceReport::Count(PlaceStatus status) const {
    return static_cast<size_t>(std::count_if(
        outcomes.begin(), outcomes.end(),
        [status](const PlaceOutcome& o) { return o.status == status; }));
}

const char* PlaceStatusName(PlaceStatus status) {
    switch (status) {
        case PlaceStatus::InPlace: return "in place";
        case PlaceStatus::Moved: return "moved";
        case PlaceStatus::WouldMove: return "would move";
        case PlaceStatus::NotOpen: return "not open";
        case PlaceStatus::Elevated: return "skipped";
        case PlaceStatus::Failed: return "failed";
    }
    return "?";
}

PlaceReport RestorePlaceOnly(const Snapshot& saved, const PlaceOptions& options) {
    PlaceReport report;

    Snapshot live = CaptureSnapshot();
    report.monitors = live.monitors;
    const std::vector<MonitorMatch> mapping = MapMonitors(saved.monitors, live.monitors);
    const std::vector<WindowMatch> matches = MatchWindows(saved, live);

    // (saved app, saved window) -> match
    std::map<std::pair<size_t, size_t>, const WindowMatch*> matchBySaved;
    for (const WindowMatch& m : matches) matchBySaved[{m.savedApp, m.savedWindow}] = &m;

    std::vector<Pending> pending;
    for (size_t a = 0; a < saved.apps.size(); ++a) {
        const AppRecord& app = saved.apps[a];
        for (size_t w = 0; w < app.windows.size(); ++w) {
            const WindowRecord& window = app.windows[w];
            if (!PassesFilter(app, window, options.only)) continue;

            PlaceOutcome outcome;
            outcome.app = a;
            outcome.window = w;
            outcome.target = ComputeTarget(window, saved.monitors, live.monitors, mapping);
            outcome.adjusted = outcome.target.adjusted;

            Pending p;
            p.outcome = report.outcomes.size();

            const auto found = matchBySaved.find({a, w});
            if (found == matchBySaved.end()) {
                outcome.status = PlaceStatus::NotOpen;
            } else {
                const AppRecord& liveApp = live.apps[found->second->liveApp];
                const WindowRecord& liveWindow = liveApp.windows[found->second->liveWindow];
                p.hwnd = liveWindow.hwnd;
                outcome.liveDesktop = liveWindow.desktop;
                outcome.wrongDesktop = window.desktop >= 0 && liveWindow.desktop >= 0 &&
                                       window.desktop != liveWindow.desktop;

                if (SamePlacement(outcome.target, liveWindow, live.monitors, kInPlaceTolerance)) {
                    outcome.status = PlaceStatus::InPlace;
                } else if (liveApp.elevated) {
                    outcome.status = PlaceStatus::Elevated;
                    outcome.detail = "runs as administrator";
                } else if (options.dryRun) {
                    outcome.status = PlaceStatus::WouldMove;
                    outcome.detail =
                        DescribeDifference(outcome.target, liveWindow, live.monitors, "now at");
                } else {
                    const bool alreadyMaximizedThere =
                        liveWindow.show == ShowState::Maximized &&
                        liveWindow.monitor == outcome.target.monitor;
                    const ApplyResult applied =
                        ApplyPlacement(ToHwnd(p.hwnd), outcome.target, alreadyMaximizedThere);
                    if (applied.ok) {
                        p.applied = true;
                        outcome.status = PlaceStatus::Moved;  // provisional until verified
                    } else {
                        outcome.status = PlaceStatus::Failed;
                        outcome.detail = applied.error;
                    }
                }
            }
            report.outcomes.push_back(std::move(outcome));
            pending.push_back(p);
        }
    }

    if (!options.dryRun) {
        const bool anyApplied =
            std::any_of(pending.begin(), pending.end(), [](const Pending& p) { return p.applied; });

        if (anyApplied) {
            // Apps often react to being moved (a DPI change, their own layout pass). Give them a
            // moment, put back anything that drifted, then judge the result.
            Sleep(kSettleMs);
            live = CaptureSnapshot();
            bool reapplied = false;
            for (const Pending& p : pending) {
                if (!p.applied) continue;
                const PlaceOutcome& outcome = report.outcomes[p.outcome];
                const WindowRecord* now = FindByHandle(live, p.hwnd);
                if (!now || SamePlacement(outcome.target, *now, live.monitors, kVerifyTolerance)) {
                    continue;
                }
                const bool alreadyMaximizedThere = now->show == ShowState::Maximized &&
                                                   now->monitor == outcome.target.monitor;
                ApplyPlacement(ToHwnd(p.hwnd), outcome.target, alreadyMaximizedThere);
                reapplied = true;
            }
            if (reapplied) {
                Sleep(kSettleMs);
                live = CaptureSnapshot();
            }

            for (const Pending& p : pending) {
                if (!p.applied) continue;
                PlaceOutcome& outcome = report.outcomes[p.outcome];
                const WindowRecord* now = FindByHandle(live, p.hwnd);
                if (!now) {
                    outcome.status = PlaceStatus::Failed;
                    outcome.detail = "the window closed while it was being placed";
                } else if (!SamePlacement(outcome.target, *now, live.monitors, kVerifyTolerance)) {
                    outcome.status = PlaceStatus::Failed;
                    outcome.detail =
                        DescribeDifference(outcome.target, *now, live.monitors, "ended at");
                }
            }
        }

        // Stacking order. Only meaningful among the windows we know about, so compare their
        // current relative order with the saved one and leave it alone when it already agrees.
        struct Stacked {
            int savedZ;
            int liveZ;
            std::uint64_t hwnd;
        };
        std::vector<Stacked> stacked;
        for (const Pending& p : pending) {
            if (p.hwnd == 0) continue;
            const PlaceOutcome& outcome = report.outcomes[p.outcome];
            const WindowRecord* now = FindByHandle(live, p.hwnd);
            if (!now) continue;
            stacked.push_back(
                Stacked{saved.apps[outcome.app].windows[outcome.window].z, now->z, p.hwnd});
        }
        std::sort(stacked.begin(), stacked.end(),
                  [](const Stacked& a, const Stacked& b) { return a.savedZ < b.savedZ; });
        const bool orderAgrees = std::is_sorted(
            stacked.begin(), stacked.end(),
            [](const Stacked& a, const Stacked& b) { return a.liveZ < b.liveZ; });
        if (!orderAgrees) {
            std::vector<HWND> frontToBack;
            for (const Stacked& s : stacked) frontToBack.push_back(ToHwnd(s.hwnd));
            // A filtered restore tidies its own windows without pulling them over whatever the
            // user is doing; a full one puts the saved front window back on top.
            RestoreZOrder(frontToBack, /*raiseFront=*/options.only.empty());
            report.zOrderRestored = true;
        }

        // Focus goes back to the window that had it, if that window is one we handled. A
        // window saved as minimised can be recorded as the foreground window (minimising
        // without activating something else leaves it so), but there is nothing to focus.
        for (const Pending& p : pending) {
            const PlaceOutcome& outcome = report.outcomes[p.outcome];
            const WindowRecord& window = saved.apps[outcome.app].windows[outcome.window];
            if (p.hwnd != 0 && window.foreground) {
                if (window.show != ShowState::Minimized &&
                    GetForegroundWindow() != ToHwnd(p.hwnd)) {
                    report.focusRestored = ActivateWindow(ToHwnd(p.hwnd));
                    report.focusFailed = !report.focusRestored;
                }
                break;
            }
        }
    }

    std::sort(report.outcomes.begin(), report.outcomes.end(),
              [&saved](const PlaceOutcome& a, const PlaceOutcome& b) {
                  return saved.apps[a.app].windows[a.window].z <
                         saved.apps[b.app].windows[b.window].z;
              });

    log::Info("place-only{}: {} in place, {} moved, {} would move, {} not open, {} skipped, {} "
              "failed",
              options.dryRun ? " (dry run)" : "", report.Count(PlaceStatus::InPlace),
              report.Count(PlaceStatus::Moved), report.Count(PlaceStatus::WouldMove),
              report.Count(PlaceStatus::NotOpen), report.Count(PlaceStatus::Elevated),
              report.Count(PlaceStatus::Failed));
    return report;
}

}  // namespace reopener
