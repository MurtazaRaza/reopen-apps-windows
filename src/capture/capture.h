#pragma once

#include "core/snapshot.h"

namespace reopener {

// Captures the current window layout. COM must be initialised on the calling thread.
Snapshot CaptureSnapshot();

}  // namespace reopener
