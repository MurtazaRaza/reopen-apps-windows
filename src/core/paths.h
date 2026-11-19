#pragma once

#include <filesystem>

namespace reopener {

// %LOCALAPPDATA%\Reopener, or REOPENER_DATA_DIR when set. Created on first use.
std::filesystem::path DataDir();
std::filesystem::path SnapshotPath();
std::filesystem::path LogDir();

}  // namespace reopener
