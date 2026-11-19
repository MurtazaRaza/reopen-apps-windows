#include "restore/placer.h"

#include <format>

namespace reopener {

namespace {

RECT ToRECT(const Rect& r) { return RECT{r.left, r.top, r.right, r.bottom}; }

std::string DescribeError(const char* what, DWORD code) {
    if (code == ERROR_ACCESS_DENIED) {
        return std::format("{}: access denied (the app probably runs as administrator)", what);
    }
    return std::format("{}: error {}", what, code);
}

bool SetPlacement(HWND hwnd, UINT showCmd, UINT flags, const Rect& normal, DWORD* error) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    placement.flags = flags;
    placement.showCmd = showCmd;
    placement.ptMinPosition = POINT{-1, -1};
    placement.ptMaxPosition = POINT{-1, -1};
    placement.rcNormalPosition = ToRECT(normal);
    if (SetWindowPlacement(hwnd, &placement)) return true;
    *error = GetLastError();
    return false;
}

}  // namespace

ApplyResult ApplyPlacement(HWND hwnd, const PlacementTarget& target, bool alreadyMaximizedThere) {
    if (!IsWindow(hwnd)) return ApplyResult{false, "the window no longer exists"};
    // A hung app would block these calls until it recovers.
    if (IsHungAppWindow(hwnd)) return ApplyResult{false, "the app is not responding"};

    DWORD error = 0;
    switch (target.show) {
        case ShowState::Normal: {
            if (!SetPlacement(hwnd, SW_SHOWNOACTIVATE, 0, target.normalRect, &error)) {
                return ApplyResult{false, DescribeError("could not position window", error)};
            }
            if (target.snapRect) {
                const Rect& s = *target.snapRect;
                if (!SetWindowPos(hwnd, nullptr, s.left, s.top, s.Width(), s.Height(),
                                  SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
                    return ApplyResult{false, DescribeError("could not snap window", GetLastError())};
                }
            }
            break;
        }
        case ShowState::Minimized: {
            const UINT flags = target.restoreToMaximized ? WPF_RESTORETOMAXIMIZED : 0u;
            if (!SetPlacement(hwnd, SW_SHOWMINNOACTIVE, flags, target.normalRect, &error)) {
                return ApplyResult{false, DescribeError("could not minimise window", error)};
            }
            break;
        }
        case ShowState::Maximized: {
            // Windows maximises onto whichever monitor the window is on, so put it on the right
            // one as a normal window first.
            if (!alreadyMaximizedThere &&
                !SetPlacement(hwnd, SW_SHOWNOACTIVATE, 0, target.normalRect, &error)) {
                return ApplyResult{false, DescribeError("could not position window", error)};
            }
            if (!SetPlacement(hwnd, SW_SHOWMAXIMIZED, 0, target.normalRect, &error)) {
                return ApplyResult{false, DescribeError("could not maximise window", error)};
            }
            break;
        }
    }
    return ApplyResult{true, {}};
}

void RestoreZOrder(const std::vector<HWND>& frontToBack, bool raiseFront) {
    constexpr UINT kFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;

    // Always-on-top windows live in their own band above everything else; leave them there.
    std::vector<HWND> windows;
    for (HWND hwnd : frontToBack) {
        if (!IsWindow(hwnd) || IsHungAppWindow(hwnd)) continue;
        if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) continue;
        windows.push_back(hwnd);
    }
    if (windows.empty()) return;

    // Windows ignores a plain "bring to top" from a process that is not in the foreground
    // (the call succeeds and does nothing). Two things it does honour, measured on build 26200:
    // briefly making a window always-on-top, and placing a window directly behind another.
    if (raiseFront && !IsIconic(windows.front()) && GetForegroundWindow() != windows.front()) {
        SetWindowPos(windows.front(), HWND_TOPMOST, 0, 0, 0, 0, kFlags);
        SetWindowPos(windows.front(), HWND_NOTOPMOST, 0, 0, 0, 0, kFlags);
    }
    for (size_t i = 1; i < windows.size(); ++i) {
        SetWindowPos(windows[i], windows[i - 1], 0, 0, 0, 0, kFlags);
    }
}

bool ActivateWindow(HWND hwnd) {
    if (!IsWindow(hwnd) || IsIconic(hwnd)) return false;
    if (GetForegroundWindow() == hwnd) return true;

    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() == hwnd) return true;

    // Only the process that received the most recent input may change the foreground window.
    // Injecting a mouse move of zero distance makes that us without doing anything visible.
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(input));
    SetForegroundWindow(hwnd);
    return GetForegroundWindow() == hwnd;
}

}  // namespace reopener
