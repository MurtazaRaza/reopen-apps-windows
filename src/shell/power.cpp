#include "shell/power.h"

#include <reason.h>

#include <format>

#include "core/log.h"
#include "core/strutil.h"

namespace reopener {

namespace {

constexpr DWORD kReason =
    SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED;

std::string SystemMessage(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text = length ? std::wstring(buffer, length) : L"";
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L'.' ||
                             text.back() == L' ')) {
        text.pop_back();
    }
    return text.empty() ? std::format("error {}", code) : ToUtf8(text);
}

// Restarting and shutting down need a privilege that every interactive user holds but that
// is switched off until asked for.
bool EnableShutdownPrivilege(std::string* error) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        *error = SystemMessage(GetLastError());
        return false;
    }
    TOKEN_PRIVILEGES privileges = {};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &privileges.Privileges[0].Luid) != 0;
    if (ok) {
        ok = AdjustTokenPrivileges(token, FALSE, &privileges, 0, nullptr, nullptr) != 0 &&
             GetLastError() == ERROR_SUCCESS;  // success with ERROR_NOT_ALL_ASSIGNED is a failure
    }
    if (!ok) *error = SystemMessage(GetLastError());
    CloseHandle(token);
    return ok;
}

}  // namespace

const char* PowerActionName(PowerAction action) {
    switch (action) {
        case PowerAction::Restart: return "restart";
        case PowerAction::Shutdown: return "shut down";
        case PowerAction::SignOut: return "sign out";
    }
    return "?";
}

UINT ExitFlags(PowerAction action) {
    switch (action) {
        case PowerAction::Restart: return EWX_REBOOT;
        case PowerAction::Shutdown: return EWX_SHUTDOWN | EWX_HYBRID_SHUTDOWN;
        case PowerAction::SignOut: return EWX_LOGOFF;
    }
    return EWX_LOGOFF;
}

ExitMode CurrentExitMode() {
    wchar_t value[16] = {};
    const DWORD length = GetEnvironmentVariableW(L"REOPENER_SIMULATE_EXIT", value, 16);
    if (length == 0 || length >= 16) return ExitMode::Real;
    return std::wstring(value) == L"wait" ? ExitMode::SimulatedWait : ExitMode::Simulated;
}

PowerResult RequestExit(PowerAction action) {
    PowerResult result;
    if (CurrentExitMode() != ExitMode::Real) {
        log::Warn("simulated: Windows was not asked to {}", PowerActionName(action));
        result.ok = true;
        return result;
    }

    if (action != PowerAction::SignOut && !EnableShutdownPrivilege(&result.error)) {
        result.error = "could not get the right to shut Windows down: " + result.error;
        return result;
    }
    if (!ExitWindowsEx(ExitFlags(action), kReason)) {
        result.error = SystemMessage(GetLastError());
        return result;
    }
    log::Info("asked Windows to {}", PowerActionName(action));
    result.ok = true;
    return result;
}

EndSessionWatcher::EndSessionWatcher() {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kEndSessionWatcherClass;
    RegisterClassW(&wc);  // fails harmlessly when a second watcher is made

    // A real top-level window, never shown: message-only windows are not asked.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, kEndSessionWatcherClass, L"Reopener", WS_POPUP, 0,
                              0, 0, 0, nullptr, nullptr, wc.hInstance, this);
}

EndSessionWatcher::~EndSessionWatcher() {
    if (window_) DestroyWindow(window_);
}

LRESULT CALLBACK EndSessionWatcher::WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                               LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<EndSessionWatcher*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_QUERYENDSESSION) return TRUE;  // we never stand in the way
    if (message == WM_ENDSESSION && self) {
        self->decided_ = true;
        self->outcome_ = wParam ? ExitOutcome::Ending : ExitOutcome::Cancelled;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

ExitOutcome EndSessionWatcher::Wait(DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!decided_) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return ExitOutcome::TimedOut;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(deadline - now),
                                  QS_ALLINPUT);
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return outcome_;
}

}  // namespace reopener
