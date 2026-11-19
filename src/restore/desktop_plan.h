#pragma once

#include <string>
#include <vector>

#include "core/snapshot.h"

namespace reopener {

struct DesktopPlan {
    // For each saved desktop, by its position in the snapshot: the position it maps to in the
    // current desktop list. A value at or past the current count means a desktop that has to be
    // added first (current count is the first new one, and so on). -1 means the saved desktop
    // has no counterpart and nothing needs it.
    std::vector<int> target;
    int toCreate = 0;

    int TargetFor(int savedDesktop) const {
        return savedDesktop >= 0 && savedDesktop < static_cast<int>(target.size())
                   ? target[static_cast<size_t>(savedDesktop)]
                   : -1;
    }
};

// Decides which current desktop stands in for each saved one.
//   1. The same desktop (same ID) when it still exists.
//   2. Otherwise the desktop in the same position, if nothing has claimed it.
//   3. Otherwise the first unclaimed desktop.
//   4. Otherwise a new desktop, but only when needed[saved] says a window has to go there.
// currentIds are in Task View order. needed is indexed like saved; missing entries are false.
DesktopPlan PlanDesktops(const std::vector<DesktopRecord>& saved,
                         const std::vector<std::string>& currentIds,
                         const std::vector<bool>& needed);

}  // namespace reopener
