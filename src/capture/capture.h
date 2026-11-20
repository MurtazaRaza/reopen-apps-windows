#pragma once

#include "core/snapshot.h"

namespace reopener {

// Captures the current window layout. COM must be initialised on the calling thread.
// quiet: do not write the summary line to the log; for callers that capture in a loop.
Snapshot CaptureSnapshot(bool quiet = false);

}  // namespace reopener
