#include "restore/layout.h"

namespace reopener {

namespace {

constexpr int kMinVisiblePixels = 96;

const MonitorRecord* MonitorAt(const std::vector<MonitorRecord>& monitors, int index) {
    if (index < 0 || static_cast<size_t>(index) >= monitors.size()) return nullptr;
    return &monitors[static_cast<size_t>(index)];
}

int PrimaryIndex(const std::vector<MonitorRecord>& monitors) {
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].primary) return static_cast<int>(i);
    }
    return monitors.empty() ? -1 : 0;
}

}  // namespace

std::vector<MonitorMatch> MapMonitors(const std::vector<MonitorRecord>& saved,
                                      const std::vector<MonitorRecord>& current) {
    std::vector<MonitorMatch> result(saved.size());
    const int primary = PrimaryIndex(current);

    for (size_t i = 0; i < saved.size(); ++i) {
        const MonitorRecord& s = saved[i];
        int found = -1;

        if (!s.id.empty()) {
            for (size_t j = 0; j < current.size() && found < 0; ++j) {
                if (current[j].id == s.id) found = static_cast<int>(j);
            }
        }
        for (size_t j = 0; j < current.size() && found < 0; ++j) {
            if (current[j].bounds == s.bounds) found = static_cast<int>(j);
        }
        if (found < 0) found = primary;

        result[i].current = found;
        if (const MonitorRecord* c = MonitorAt(current, found)) {
            result[i].sameGeometry = c->bounds == s.bounds && c->work == s.work;
        }
    }
    return result;
}

Rect WorkspaceToScreen(const Rect& r, const MonitorRecord& monitor) {
    return Offset(r, monitor.work.left - monitor.bounds.left, monitor.work.top - monitor.bounds.top);
}

Rect ScreenToWorkspace(const Rect& r, const MonitorRecord& monitor) {
    return Offset(r, monitor.bounds.left - monitor.work.left, monitor.bounds.top - monitor.work.top);
}

int BorderSlack(int dpi) {
    if (dpi <= 0) dpi = 96;
    return 8 * dpi / 96 + 4;
}

PlacementTarget ComputeTarget(const WindowRecord& saved,
                              const std::vector<MonitorRecord>& savedMonitors,
                              const std::vector<MonitorRecord>& currentMonitors,
                              const std::vector<MonitorMatch>& mapping) {
    PlacementTarget target;
    target.show = saved.show;
    target.restoreToMaximized = saved.restoreToMaximized;
    target.normalRect = saved.normalRect;
    target.snapRect = saved.snapRect;

    const MonitorRecord* from = MonitorAt(savedMonitors, saved.monitor);
    const MonitorMatch match =
        (from && static_cast<size_t>(saved.monitor) < mapping.size())
            ? mapping[static_cast<size_t>(saved.monitor)]
            : MonitorMatch{};
    const MonitorRecord* to = MonitorAt(currentMonitors, match.current);
    if (!from || !to) return target;  // nothing to reason about; use the saved values as they are

    target.monitor = match.current;
    const int slack = BorderSlack(to->dpi);

    auto fit = [&](const Rect& screen) {
        if (!match.sameGeometry) {
            // Different display: keep the window's relative position and size, fully on screen.
            Rect r = ScaleBetween(screen, from->work, to->work);
            r = ShrinkToFit(r, to->work, slack);
            return MoveInside(r, to->work, slack);
        }
        if (Oversized(screen, to->bounds, slack)) {
            // Same display, but the rectangle is left over from a larger one. There is no
            // meaningful position to preserve, so fit it cleanly inside the work area.
            Rect r = ShrinkToFit(screen, to->work, 0);
            return MoveInside(r, to->work, 0);
        }
        // Same display: leave it exactly where it was, unless it would be unreachable.
        return EnsureVisible(screen, to->work, kMinVisiblePixels * to->dpi / 96);
    };

    const Rect normalScreen = WorkspaceToScreen(saved.normalRect, *from);
    const Rect fittedNormal = fit(normalScreen);
    target.normalRect = ScreenToWorkspace(fittedNormal, *to);
    if (fittedNormal != normalScreen) target.adjusted = true;

    if (saved.snapRect) {
        const Rect fittedSnap = fit(*saved.snapRect);
        target.snapRect = fittedSnap;
        if (fittedSnap != *saved.snapRect) target.adjusted = true;
    }
    return target;
}

Rect VisibleRect(const WindowRecord& window, const std::vector<MonitorRecord>& monitors) {
    if (window.snapRect) return *window.snapRect;
    const MonitorRecord* monitor = MonitorAt(monitors, window.monitor);
    return monitor ? WorkspaceToScreen(window.normalRect, *monitor) : window.normalRect;
}

Rect VisibleRect(const PlacementTarget& target, const std::vector<MonitorRecord>& monitors) {
    if (target.snapRect) return *target.snapRect;
    const MonitorRecord* monitor = MonitorAt(monitors, target.monitor);
    return monitor ? WorkspaceToScreen(target.normalRect, *monitor) : target.normalRect;
}

bool SamePlacement(const PlacementTarget& target, const WindowRecord& live,
                   const std::vector<MonitorRecord>& currentMonitors, int tolerance) {
    if (target.show != live.show) return false;

    switch (target.show) {
        case ShowState::Normal:
            // A snapped window we restored reports the snap rectangle as its normal position,
            // so compare what is on screen rather than the stored fields.
            return NearlyEqual(VisibleRect(target, currentMonitors),
                               VisibleRect(live, currentMonitors), tolerance);
        case ShowState::Minimized:
            return target.restoreToMaximized == live.restoreToMaximized &&
                   NearlyEqual(target.normalRect, live.normalRect, tolerance);
        case ShowState::Maximized:
            return target.monitor == live.monitor &&
                   NearlyEqual(target.normalRect, live.normalRect, tolerance);
    }
    return false;
}

}  // namespace reopener
