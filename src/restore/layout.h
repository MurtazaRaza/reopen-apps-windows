#pragma once

#include <optional>
#include <vector>

#include "core/geometry.h"
#include "core/snapshot.h"

namespace reopener {

// Where a saved monitor ended up in the current display configuration.
struct MonitorMatch {
    int current = -1;           // index into the current monitor list, -1 if there are none
    bool sameGeometry = false;  // bounds and work area are unchanged
};

// Pairs each saved monitor with a current one: by stable ID, then by identical bounds, then
// the primary. Several saved monitors may land on the same current one.
std::vector<MonitorMatch> MapMonitors(const std::vector<MonitorRecord>& saved,
                                      const std::vector<MonitorRecord>& current);

// GetWindowPlacement and SetWindowPlacement work in workspace coordinates: screen coordinates
// shifted by how far the monitor's work area is inset from its bounds.
Rect WorkspaceToScreen(const Rect& r, const MonitorRecord& monitor);
Rect ScreenToWorkspace(const Rect& r, const MonitorRecord& monitor);

// Allowance for the invisible resize border Windows draws outside a window's visible frame,
// which makes maximised and snapped windows extend slightly past the monitor edge.
int BorderSlack(int dpi);

// Where a saved window should go on the displays that exist now.
struct PlacementTarget {
    ShowState show = ShowState::Normal;
    bool restoreToMaximized = false;
    Rect normalRect;               // workspace coordinates on the target monitor
    std::optional<Rect> snapRect;  // screen coordinates
    int monitor = -1;              // index into the current monitor list
    bool adjusted = false;         // the saved rectangle had to be changed to fit

    bool operator==(const PlacementTarget&) const = default;
};

PlacementTarget ComputeTarget(const WindowRecord& saved,
                              const std::vector<MonitorRecord>& savedMonitors,
                              const std::vector<MonitorRecord>& currentMonitors,
                              const std::vector<MonitorMatch>& mapping);

// The rectangle a window shown normally actually occupies on screen.
Rect VisibleRect(const WindowRecord& window, const std::vector<MonitorRecord>& monitors);
Rect VisibleRect(const PlacementTarget& target, const std::vector<MonitorRecord>& monitors);

// Whether a live window already sits where the target says, within tolerance pixels per edge.
bool SamePlacement(const PlacementTarget& target, const WindowRecord& live,
                   const std::vector<MonitorRecord>& currentMonitors, int tolerance);

}  // namespace reopener
