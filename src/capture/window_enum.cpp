#include "capture/window_enum.h"

#include <dwmapi.h>

namespace reopener {

namespace {

struct EnumContext {
    const VirtualDesktopReader* desktops = nullptr;
    std::vector<LiveWindow>* out = nullptr;
    DWORD ownPid = 0;
};

std::wstring ReadTitle(HWND hwnd) {
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return {};
    std::wstring title(static_cast<size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
    title.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
    return title;
}

std::wstring ReadClass(HWND hwnd) {
    wchar_t buffer[256] = {};
    const int n = GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
    return n > 0 ? std::wstring(buffer, static_cast<size_t>(n)) : std::wstring();
}

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM param) {
    auto* context = reinterpret_cast<EnumContext*>(param);

    LiveWindow w;
    w.hwnd = hwnd;
    w.order = static_cast<int>(context->out->size());
    GetWindowThreadProcessId(hwnd, &w.pid);

    WindowFacts& f = w.facts;
    f.visible = IsWindowVisible(hwnd) != FALSE;
    f.ownProcess = w.pid == context->ownPid;

    // Invisible windows are the bulk of the list and are never kept; skip the costlier queries.
    if (f.visible) {
        f.title = ReadTitle(hwnd);
        f.cls = ReadClass(hwnd);

        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        f.toolWindow = (exStyle & WS_EX_TOOLWINDOW) != 0;
        f.appWindow = (exStyle & WS_EX_APPWINDOW) != 0;
        f.noActivate = (exStyle & WS_EX_NOACTIVATE) != 0;
        f.hasOwner = GetWindow(hwnd, GW_OWNER) != nullptr;
        f.minimized = IsIconic(hwnd) != FALSE;

        GetWindowRect(hwnd, &w.rect);
        f.zeroSize = w.rect.right <= w.rect.left || w.rect.bottom <= w.rect.top;

        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
            f.cloakedByApp = (cloaked & DWM_CLOAKED_APP) != 0;
            f.cloakedByShell = (cloaked & (DWM_CLOAKED_SHELL | DWM_CLOAKED_INHERITED)) != 0;
        }

        w.desktop = context->desktops->WindowDesktop(hwnd);
        f.desktopKnown = w.desktop.has_value();
        if (f.desktopKnown) {
            f.onCurrentDesktop = context->desktops->IsOnCurrentDesktop(hwnd).value_or(true);
        }

        w.placement.length = sizeof(w.placement);
        GetWindowPlacement(hwnd, &w.placement);
        w.monitor = f.minimized
                        ? MonitorFromRect(&w.placement.rcNormalPosition, MONITOR_DEFAULTTONEAREST)
                        : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    }

    w.reject = ClassifyWindow(f);
    context->out->push_back(std::move(w));
    return TRUE;
}

}  // namespace

std::vector<LiveWindow> EnumerateTopLevelWindows(const VirtualDesktopReader& desktops) {
    std::vector<LiveWindow> windows;
    EnumContext context{&desktops, &windows, GetCurrentProcessId()};
    EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&context));
    return windows;
}

}  // namespace reopener
