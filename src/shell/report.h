#pragma once

#include <string>

#include "core/snapshot.h"
#include "restore/orchestrator.h"

namespace reopener {

// What to call an app in a table: its program, or for a store app (whose window belongs to a
// shared host process) the package name out of its app ID.
std::string AppLabel(const AppRecord& app);

// Cuts UTF-8 text to at most maxChars characters, with an ellipsis when something was removed.
std::string Clip(const std::string& utf8, size_t maxChars);

// A desktop's number as the user counts them, or "?" when unknown.
std::string DesktopLabel(int index);

struct ReportStyle {
    bool dryRun = false;
    std::string only;  // the filter that was used, for the "nothing matched" line
};

// The table and summary lines for a finished restore, as the command line prints them.
std::string FormatRestoreReport(const Snapshot& saved, const RestoreReport& full,
                                const ReportStyle& style);

// Whether the restore should count as failed (a non-zero exit code).
bool RestoreFailed(const RestoreReport& full, bool dryRun);

}  // namespace reopener
