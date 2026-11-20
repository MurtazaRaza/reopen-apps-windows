#include "shell/report.h"

#include <format>
#include <iterator>

#include "core/strutil.h"
#include "restore/layout.h"

namespace reopener {

namespace {

std::string FileName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string DescribeTarget(const PlacementTarget& target,
                           const std::vector<MonitorRecord>& monitors) {
    switch (target.show) {
        case ShowState::Minimized: return target.restoreToMaximized ? "min>max" : "min";
        case ShowState::Maximized: return "max";
        case ShowState::Normal: break;
    }
    const Rect r = VisibleRect(target, monitors);
    return std::format("{},{} {}x{}{}", r.left, r.top, r.Width(), r.Height(),
                       target.snapRect ? " snapped" : "");
}

}  // namespace

std::string AppLabel(const AppRecord& app) {
    const std::string name = FileName(app.exe);
    if (!app.aumid.empty() && (name.empty() || ToLowerAscii(name) == "applicationframehost.exe")) {
        return app.aumid.substr(0, app.aumid.find('_'));
    }
    return name.empty() ? std::string("(unknown)") : name;
}

std::string Clip(const std::string& utf8, size_t maxChars) {
    return ToUtf8(Truncate(ToWide(utf8), maxChars));
}

std::string DesktopLabel(int index) {
    return index >= 0 ? std::to_string(index + 1) : std::string("?");
}

bool RestoreFailed(const RestoreReport& full, bool dryRun) {
    return full.place.Count(PlaceStatus::Failed) > 0 || full.Count(LaunchStatus::Failed) > 0 ||
           (!dryRun && !full.place.desktopError.empty());
}

std::string FormatRestoreReport(const Snapshot& saved, const RestoreReport& full,
                                const ReportStyle& style) {
    const PlaceReport& report = full.place;
    std::string out;
    const auto add = [&out]<class... Args>(std::format_string<Args...> fmt, Args&&... args) {
        std::format_to(std::back_inserter(out), fmt, std::forward<Args>(args)...);
    };

    if (report.outcomes.empty()) {
        add("No saved windows{}.\n",
            style.only.empty() ? std::string() : " match '" + style.only + "'");
        return out;
    }

    add("  {:<10}  {:>4}  {:<20}  {:<44}  {}\n", "Result", "Desk", "App", "Title", "Target");
    bool anyWrongDesktop = false;
    size_t desktopMoves = 0;
    for (const PlaceOutcome& o : report.outcomes) {
        const AppRecord& app = saved.apps[o.app];
        const WindowRecord& w = app.windows[o.window];

        std::string notes = DescribeTarget(o.target, report.monitors);
        if (o.adjusted) notes += "  [resized to fit this display]";
        if (o.desktopMoved) {
            notes += std::format("  [from desktop {}]", DesktopLabel(o.liveDesktop));
            ++desktopMoves;
        }
        if (o.wrongDesktop) {
            notes += std::format("  [stays on desktop {}]", DesktopLabel(o.liveDesktop));
            anyWrongDesktop = true;
        }
        if (!o.detail.empty()) notes += "  (" + o.detail + ")";

        add("  {:<10}  {:>4}  {:<20}  {:<44}  {}\n", PlaceStatusName(o.status),
            DesktopLabel(o.targetDesktop >= 0 ? o.targetDesktop : w.desktop),
            Clip(AppLabel(app), 20), Clip(w.title, 44), notes);
    }

    add("\n");
    if (style.dryRun) {
        if (full.Count(LaunchStatus::WouldLaunch) > 0) {
            add("{} app(s) would be started, to open {} window(s):\n",
                full.Count(LaunchStatus::WouldLaunch), report.Count(PlaceStatus::WouldLaunch));
            for (const AppOutcome& app : full.apps) {
                if (app.status != LaunchStatus::WouldLaunch) continue;
                for (const std::string& command : app.commands) add("  {}\n", command);
            }
        }
        add("Dry run: {} would move, {} already in place, {} not open, {} skipped.\n",
            report.Count(PlaceStatus::WouldMove), report.Count(PlaceStatus::InPlace),
            report.Count(PlaceStatus::NotOpen), report.Count(PlaceStatus::Elevated));
        if (desktopMoves > 0) add("{} of them would change virtual desktop.\n", desktopMoves);
        if (report.desktopsCreated > 0) {
            add("{} virtual desktop(s) would be added.\n", report.desktopsCreated);
        }
        if (report.switchedToDesktop >= 0) {
            add("The screen would switch to desktop {}.\n", report.switchedToDesktop + 1);
        }
    } else {
        if (full.Count(LaunchStatus::Launched) > 0) {
            add("Started {} app(s).\n", full.Count(LaunchStatus::Launched));
        }
        if (report.desktopsCreated > 0) {
            add("Added {} virtual desktop(s).\n", report.desktopsCreated);
        }
        if (desktopMoves > 0) add("{} window(s) changed virtual desktop.\n", desktopMoves);
        if (report.switchedToDesktop >= 0) {
            add("Switched to desktop {}.\n", report.switchedToDesktop + 1);
        }
        if (report.Count(PlaceStatus::Reopened) > 0) {
            add("{} reopened, ", report.Count(PlaceStatus::Reopened));
        }
        add("{} moved, {} already in place, {} not open, {} skipped, {} failed.{}{}\n",
            report.Count(PlaceStatus::Moved), report.Count(PlaceStatus::InPlace),
            report.Count(PlaceStatus::NotOpen), report.Count(PlaceStatus::Elevated),
            report.Count(PlaceStatus::Failed),
            report.zOrderRestored ? " Stacking order restored." : "",
            report.focusRestored ? " Focus restored." : "");
        if (report.focusFailed) {
            add("Windows refused to give focus back to the window that had it.\n");
        }
    }
    if (!report.desktopError.empty()) add("Virtual desktops: {}.\n", report.desktopError);
    if (anyWrongDesktop && report.desktopMethod != DesktopMethod::Internal) {
        add("Some windows are on a different virtual desktop than saved and were left there: "
            "the {} method cannot move windows that are already open{}.\n",
            DesktopMethodName(report.desktopMethod),
            report.desktopNote.empty() ? std::string() : " (" + report.desktopNote + ")");
    }
    return out;
}

}  // namespace reopener
