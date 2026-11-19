#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace reopener {

struct MonitorInfo {
    HMONITOR handle = nullptr;
    std::wstring device;  // \\.\DISPLAY1
    std::wstring id;      // stable monitor device path; empty if it could not be resolved
    std::wstring name;
    bool primary = false;
    RECT bounds{};
    RECT work{};
    UINT dpi = 96;
};

// Primary first, then left to right, top to bottom.
std::vector<MonitorInfo> EnumerateMonitors();

}  // namespace reopener
