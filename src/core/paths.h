#pragma once

#include <filesystem>
#include <string>

namespace reopener {

// %LOCALAPPDATA%\Reopener, or REOPENER_DATA_DIR when set. Created on first use.
std::filesystem::path DataDir();
std::filesystem::path SnapshotPath();
std::filesystem::path LogDir();

// Set when this process runs inside a packaged (MSIX) app, such as a terminal in the Claude
// app, and no REOPENER_DATA_DIR is given: the package family name. Windows then gives the
// process its own copy of the data folder (and of the registry's per-user keys), which the
// tray and the sign-in restore never see. Empty otherwise.
std::string RedirectingPackage();

}  // namespace reopener
