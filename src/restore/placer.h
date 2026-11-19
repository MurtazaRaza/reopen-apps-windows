#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "restore/layout.h"

namespace reopener {

struct ApplyResult {
    bool ok = false;
    std::string error;  // empty on success
};

// Moves one window to its target show state and rectangle. Does not wait for the app to
// settle and does not verify; the caller re-reads the window afterwards.
// alreadyMaximizedThere: the window is currently maximised on the target monitor, so only its
// restore rectangle needs updating.
ApplyResult ApplyPlacement(HWND hwnd, const PlacementTarget& target, bool alreadyMaximizedThere);

// Puts the given windows in the given stacking order relative to each other, first in front,
// without activating any of them. With raiseFront the first window is also brought above every
// other window; without it the group is gathered directly behind wherever the first one is.
void RestoreZOrder(const std::vector<HWND>& frontToBack, bool raiseFront);

// Makes hwnd the foreground window. Returns whether it ended up in the foreground.
bool ActivateWindow(HWND hwnd);

}  // namespace reopener
