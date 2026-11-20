#pragma once

#include <windows.h>

#include <string>

namespace reopener {

enum class PowerAction { Restart, Shutdown, SignOut };

const char* PowerActionName(PowerAction action);  // "restart", "shut down", "sign out"

// The ExitWindowsEx flags for an action. Never forced: an app with unsaved work can still
// hold the shutdown up, as it can from the Start menu. "Shut down" is the hybrid kind, so
// Fast Startup behaves as it does from the Start menu.
UINT ExitFlags(PowerAction action);

// How the test hook REOPENER_SIMULATE_EXIT changes things. Without it, Windows is really asked.
enum class ExitMode {
    Real,
    Simulated,       // "1": Windows is not asked, and nobody waits for the outcome
    SimulatedWait,   // "wait": Windows is not asked, but the outcome is still waited for
};
ExitMode CurrentExitMode();

struct PowerResult {
    bool ok = false;
    std::string error;
};

// Asks Windows to restart, shut down or sign out. Returns as soon as Windows has accepted the
// request; the session ends a little later, or not at all if the user cancels.
PowerResult RequestExit(PowerAction action);

enum class ExitOutcome {
    Ending,     // Windows told us the session is ending
    Cancelled,  // Windows told us it is not: an app refused, or the user chose Cancel
    TimedOut,   // nothing was heard in time
};

// Listens for what becomes of an exit request. Windows asks every top-level window whether
// the session may end and then tells each one the verdict, so this owns a hidden window.
// Create it before calling RequestExit, on the thread that will call Wait.
class EndSessionWatcher {
public:
    EndSessionWatcher();
    ~EndSessionWatcher();
    EndSessionWatcher(const EndSessionWatcher&) = delete;
    EndSessionWatcher& operator=(const EndSessionWatcher&) = delete;

    bool Ready() const { return window_ != nullptr; }
    ExitOutcome Wait(DWORD timeoutMs);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    HWND window_ = nullptr;
    bool decided_ = false;
    ExitOutcome outcome_ = ExitOutcome::TimedOut;
};

// The window class of the hidden window, so a test can find it.
inline constexpr wchar_t kEndSessionWatcherClass[] = L"ReopenerEndSessionWatcher";

}  // namespace reopener
