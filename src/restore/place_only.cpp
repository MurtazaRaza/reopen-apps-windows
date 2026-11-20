#include "restore/place_only.h"

#include <windows.h>

#include <algorithm>
#include <format>
#include <map>

#include "capture/capture.h"
#include "core/log.h"
#include "core/strutil.h"
#include "restore/desktop_plan.h"
#include "restore/matcher.h"
#include "restore/placer.h"
#include "vdesk/vdesk_reader.h"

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

const WindowRecord* FindByHandle(const Snapshot& snapshot, std::uint64_t hwnd) {
    for (const AppRecord& app : snapshot.apps) {
        for (const WindowRecord& w : app.windows) {
            if (w.hwnd == hwnd) return &w;
        }
    }
    return nullptr;
}

bool SameId(const std::string& a, const std::string& b) {
    return ToLowerAscii(a) == ToLowerAscii(b);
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
    bool applied = false;       // its placement was changed
    std::string movedToDesktop; // ID of the desktop it was moved to; empty when it was not
};

}  // namespace

size_t PlaceReport::Count(PlaceStatus status) const {
    return static_cast<size_t>(std::count_if(
        outcomes.begin(), outcomes.end(),
        [status](const PlaceOutcome& o) { return o.status == status; }));
}

bool MatchesOnlyFilter(const AppRecord& app, const WindowRecord& window, const std::string& only) {
    if (only.empty()) return true;
    const std::string needle = ToLowerAscii(only);
    const size_t slash = app.exe.find_last_of("\\/");
    const std::string exeName = slash == std::string::npos ? app.exe : app.exe.substr(slash + 1);
    return ContainsNoCase(window.title, needle) || ContainsNoCase(exeName, needle);
}

const char* PlaceStatusName(PlaceStatus status) {
    switch (status) {
        case PlaceStatus::InPlace: return "in place";
        case PlaceStatus::Moved: return "moved";
        case PlaceStatus::WouldMove: return "would move";
        case PlaceStatus::WouldLaunch: return "would open";
        case PlaceStatus::Reopened: return "reopened";
        case PlaceStatus::NotOpen: return "not open";
        case PlaceStatus::Elevated: return "skipped";
        case PlaceStatus::Failed: return "failed";
    }
    return "?";
}

PlaceReport RestorePlaceOnly(const Snapshot& saved, const PlaceOptions& options) {
    PlaceReport report;

    // Whether a saved window is one this pass was asked to handle.
    const auto wanted = [&saved, &options](size_t a, size_t w) {
        if (options.windows && !options.windows->contains({a, w})) return false;
        return MatchesOnlyFilter(saved.apps[a], saved.apps[a].windows[w], options.only);
    };
    // The screen and the stacking of other windows are left alone unless everything is restored.
    const bool everything = options.only.empty() && !options.windows;

    Snapshot live = CaptureSnapshot(/*quiet=*/!options.finalize);
    report.monitors = live.monitors;
    const std::vector<MonitorMatch> mapping = MapMonitors(saved.monitors, live.monitors);
    const std::vector<WindowMatch> matches = MatchWindows(saved, live, options.hints);

    // (saved app, saved window) -> match
    std::map<std::pair<size_t, size_t>, const WindowMatch*> matchBySaved;
    for (const WindowMatch& m : matches) matchBySaved[{m.savedApp, m.savedWindow}] = &m;

    // Virtual desktops: decide which current desktop stands in for each saved one, and add
    // desktops when an open window belongs on one that no longer exists.
    VirtualDesktopController desktops(options.desktopMethod);
    report.desktopMethod = desktops.Method();
    report.desktopNote = desktops.Note();

    std::vector<std::string> desktopIds;  // current desktops, then any that get added
    for (const DesktopRecord& d : live.desktops) desktopIds.push_back(d.guid);
    const int desktopsBefore = static_cast<int>(desktopIds.size());

    std::vector<bool> needed(saved.desktops.size(), false);
    for (const WindowMatch& m : matches) {
        const WindowRecord& window = saved.apps[m.savedApp].windows[m.savedWindow];
        if (!wanted(m.savedApp, m.savedWindow)) continue;
        if (window.desktop >= 0 && window.desktop < static_cast<int>(needed.size())) {
            needed[static_cast<size_t>(window.desktop)] = true;
        }
    }
    const DesktopPlan plan = PlanDesktops(saved.desktops, desktopIds, needed);

    if (plan.toCreate > 0 && desktops.CanMoveWindows()) {
        if (options.dryRun) {
            report.desktopsCreated = plan.toCreate;
        } else {
            for (int i = 0; i < plan.toCreate; ++i) {
                std::string error;
                const std::optional<GUID> created = desktops.CreateDesktop(&error);
                if (!created) {
                    report.desktopError = "could not add a desktop: " + error;
                    log::Error("{}", report.desktopError);
                    break;
                }
                desktopIds.push_back(ToUtf8(GuidToString(*created)));
                ++report.desktopsCreated;
            }
        }
    }
    // ID of the desktop at a position in the planned list; empty when it does not exist.
    const auto desktopId = [&desktopIds](int position) -> std::string {
        return position >= 0 && position < static_cast<int>(desktopIds.size())
                   ? desktopIds[static_cast<size_t>(position)]
                   : std::string();
    };

    std::vector<Pending> pending;
    for (size_t a = 0; a < saved.apps.size(); ++a) {
        const AppRecord& app = saved.apps[a];
        for (size_t w = 0; w < app.windows.size(); ++w) {
            const WindowRecord& window = app.windows[w];
            if (!wanted(a, w)) continue;

            PlaceOutcome outcome;
            outcome.app = a;
            outcome.window = w;
            outcome.target = ComputeTarget(window, saved.monitors, live.monitors, mapping);
            outcome.adjusted = outcome.target.adjusted;
            outcome.targetDesktop = plan.TargetFor(window.desktop);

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

                const bool needsDesktop = outcome.targetDesktop >= 0 &&
                                          liveWindow.desktop >= 0 &&
                                          outcome.targetDesktop != liveWindow.desktop;
                const bool geometryOk =
                    SamePlacement(outcome.target, liveWindow, live.monitors, kInPlaceTolerance);

                if (geometryOk && !needsDesktop) {
                    outcome.status = PlaceStatus::InPlace;
                } else if (options.dryRun) {
                    if (needsDesktop && !desktops.CanMoveWindows()) {
                        outcome.wrongDesktop = true;
                        outcome.status =
                            geometryOk ? PlaceStatus::InPlace : PlaceStatus::WouldMove;
                    } else {
                        outcome.desktopMoved = needsDesktop;
                        outcome.status = PlaceStatus::WouldMove;
                    }
                    if (!geometryOk) {
                        if (liveApp.elevated) {
                            outcome.status = needsDesktop && outcome.desktopMoved
                                                 ? PlaceStatus::WouldMove
                                                 : PlaceStatus::Elevated;
                            outcome.detail = "runs as administrator, position stays";
                        } else {
                            outcome.detail = DescribeDifference(outcome.target, liveWindow,
                                                                live.monitors, "now at");
                        }
                    }
                } else {
                    std::string desktopProblem;
                    if (needsDesktop) {
                        const std::string id = desktopId(outcome.targetDesktop);
                        const std::optional<GUID> guid =
                            id.empty() ? std::nullopt : ParseGuid(ToWide(id));
                        std::string error;
                        if (!desktops.CanMoveWindows()) {
                            outcome.wrongDesktop = true;  // a limit of the method, not a failure
                        } else if (!guid) {
                            outcome.wrongDesktop = true;
                            desktopProblem = "its desktop could not be added";
                        } else if (desktops.MoveWindow(ToHwnd(p.hwnd), *guid, &error)) {
                            outcome.desktopMoved = true;
                            p.movedToDesktop = id;
                        } else {
                            outcome.wrongDesktop = true;
                            desktopProblem = std::format("could not move it to desktop {}: {}",
                                                         outcome.targetDesktop + 1, error);
                        }
                    }

                    outcome.status =
                        outcome.desktopMoved ? PlaceStatus::Moved : PlaceStatus::InPlace;
                    if (!geometryOk) {
                        if (liveApp.elevated) {
                            outcome.status = PlaceStatus::Elevated;
                            outcome.detail = "runs as administrator";
                        } else {
                            const bool alreadyMaximizedThere =
                                liveWindow.show == ShowState::Maximized &&
                                liveWindow.monitor == outcome.target.monitor;
                            const ApplyResult applied = ApplyPlacement(
                                ToHwnd(p.hwnd), outcome.target, alreadyMaximizedThere);
                            if (applied.ok) {
                                p.applied = true;
                                outcome.status = PlaceStatus::Moved;  // provisional until verified
                            } else {
                                outcome.status = PlaceStatus::Failed;
                                outcome.detail = applied.error;
                            }
                        }
                    }
                    if (!desktopProblem.empty()) {
                        outcome.status = PlaceStatus::Failed;
                        outcome.detail = outcome.detail.empty()
                                             ? desktopProblem
                                             : desktopProblem + "; " + outcome.detail;
                    }
                }
            }
            report.outcomes.push_back(std::move(outcome));
            pending.push_back(p);
        }
    }

    // The desktop that was on screen when the layout was saved. A filtered restore leaves the
    // screen alone.
    const int wantCurrent =
        everything && options.finalize ? plan.TargetFor(saved.currentDesktop) : -1;
    const std::string wantCurrentId = desktopId(wantCurrent);
    const auto onScreenId = [&desktops]() -> std::string {
        const std::optional<GUID> current = desktops.Current();
        return current ? ToUtf8(GuidToString(*current)) : std::string();
    };

    if (options.dryRun) {
        const std::string now = onScreenId();
        if (desktops.CanSwitch() && wantCurrent >= 0 && wantCurrent < desktopsBefore &&
            !now.empty() && !SameId(now, wantCurrentId)) {
            report.switchedToDesktop = wantCurrent;
        }
    } else {
        const bool anyChanged = std::any_of(pending.begin(), pending.end(), [](const Pending& p) {
            return p.applied || !p.movedToDesktop.empty();
        });

        if (anyChanged) {
            // Apps often react to being moved (a DPI change, their own layout pass). Give them a
            // moment, put back anything that drifted, then judge the result.
            Sleep(kSettleMs);
            live = CaptureSnapshot(/*quiet=*/true);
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
                live = CaptureSnapshot(/*quiet=*/true);
            }

            for (const Pending& p : pending) {
                if (!p.applied && p.movedToDesktop.empty()) continue;
                PlaceOutcome& outcome = report.outcomes[p.outcome];
                if (outcome.status == PlaceStatus::Failed) continue;  // already explained
                const WindowRecord* now = FindByHandle(live, p.hwnd);
                if (!now) {
                    outcome.status = PlaceStatus::Failed;
                    outcome.detail = "the window closed while it was being placed";
                } else if (!p.movedToDesktop.empty() &&
                           !SameId(now->desktopGuid, p.movedToDesktop)) {
                    outcome.status = PlaceStatus::Failed;
                    outcome.desktopMoved = false;
                    outcome.wrongDesktop = true;
                    outcome.liveDesktop = now->desktop;
                    outcome.detail = "the move to its desktop did not take effect";
                } else if (p.applied && !SamePlacement(outcome.target, *now, live.monitors,
                                                       kVerifyTolerance)) {
                    outcome.status = PlaceStatus::Failed;
                    outcome.detail =
                        DescribeDifference(outcome.target, *now, live.monitors, "ended at");
                }
            }
        }
    }

    if (!options.dryRun && options.finalize) {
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
            RestoreZOrder(frontToBack, /*raiseFront=*/everything);
            report.zOrderRestored = true;
        }

        // Put the saved desktop back on screen.
        bool switched = false;
        if (desktops.CanSwitch() && !wantCurrentId.empty()) {
            const std::string now = onScreenId();
            if (!now.empty() && !SameId(now, wantCurrentId)) {
                const std::optional<GUID> guid = ParseGuid(ToWide(wantCurrentId));
                std::string error;
                if (guid && desktops.SwitchTo(*guid, &error)) {
                    report.switchedToDesktop = wantCurrent;
                    switched = true;
                } else {
                    report.desktopError = std::format("could not switch to desktop {}: {}",
                                                      wantCurrent + 1, error);
                    log::Error("{}", report.desktopError);
                }
            }
        }

        // Focus goes back to the window that had it, if that window is one we handled. A
        // window saved as minimised can be recorded as the foreground window (minimising
        // without activating something else leaves it so), but there is nothing to focus.
        // Activating a window on another desktop would drag the screen over to it, so focus
        // is only given to a window on the desktop that is on screen.
        const std::string screenId = onScreenId();
        const auto onScreenDesktop = [&](std::uint64_t hwnd) {
            const WindowRecord* now = FindByHandle(live, hwnd);
            if (!now || screenId.empty() || now->desktopGuid.empty()) return true;  // unknown
            // live was captured before any switch; where the window sits has not changed.
            return SameId(now->desktopGuid, screenId);
        };
        bool focusHandled = false;
        for (const Pending& p : pending) {
            const PlaceOutcome& outcome = report.outcomes[p.outcome];
            const WindowRecord& window = saved.apps[outcome.app].windows[outcome.window];
            if (p.hwnd != 0 && window.foreground) {
                if (window.show != ShowState::Minimized && onScreenDesktop(p.hwnd)) {
                    focusHandled = true;
                    if (GetForegroundWindow() != ToHwnd(p.hwnd)) {
                        report.focusRestored = ActivateWindow(ToHwnd(p.hwnd));
                        report.focusFailed = !report.focusRestored;
                    }
                }
                break;
            }
        }
        // A silent desktop switch leaves keyboard focus with a window on the desktop that was
        // left behind. Hand it to the shell so typing does not go to something out of sight.
        if (switched && !focusHandled) {
            if (const HWND shell = GetShellWindow()) ActivateWindow(shell);
        }
    }

    std::sort(report.outcomes.begin(), report.outcomes.end(),
              [&saved](const PlaceOutcome& a, const PlaceOutcome& b) {
                  return saved.apps[a.app].windows[a.window].z <
                         saved.apps[b.app].windows[b.window].z;
              });

    log::Info("place{}{} [desktops: {}]: {} in place, {} moved, {} would move, {} not open, "
              "{} skipped, {} failed",
              options.dryRun ? " (dry run)" : "", options.finalize ? "" : " (new windows)",
              DesktopMethodName(report.desktopMethod),
              report.Count(PlaceStatus::InPlace), report.Count(PlaceStatus::Moved),
              report.Count(PlaceStatus::WouldMove), report.Count(PlaceStatus::NotOpen),
              report.Count(PlaceStatus::Elevated), report.Count(PlaceStatus::Failed));
    return report;
}

}  // namespace reopener
