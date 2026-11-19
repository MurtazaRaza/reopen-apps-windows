#pragma once

#include <windows.h>

#include <optional>
#include <vector>

#include "capture/window_filter.h"
#include "vdesk/vdesk_reader.h"

namespace reopener {

struct LiveWindow {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    WindowFacts facts;
    Reject reject = Reject::None;
    std::optional<GUID> desktop;
    WINDOWPLACEMENT placement{};
    RECT rect{};  // screen coordinates
    HMONITOR monitor = nullptr;
    int order = 0;  // position in top-to-bottom Z-order among all top-level windows
};

// Every top-level window, front to back, each already classified.
std::vector<LiveWindow> EnumerateTopLevelWindows(const VirtualDesktopReader& desktops);

}  // namespace reopener
