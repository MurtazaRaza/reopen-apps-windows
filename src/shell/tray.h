#pragma once

#include <windows.h>

#include <optional>
#include <string>

#include "shell/power.h"

namespace reopener {

struct TrayOptions {
    bool signIn = false;                // run the sign-in restore first
    std::optional<PowerAction> action;  // open the confirm dialog for this at once
    // Keep running once that is done. Off when started only for one job: the one-time
    // sign-in entry, or "reopenerw restart" with no tray running.
    bool stay = true;
};

// The tray icon and its menu, in this process, until Exit. One per sign-in: a second one hands
// its job to the first and returns. Returns a process exit code.
int RunTray(const TrayOptions& options);

// Requests another process can make of the running tray.
enum class TrayRequest : unsigned {
    Restart = 1,
    Shutdown = 2,
    SignOut = 3,
    Hello = 10,  // say that it is running
    Exit = 11,
};

// Sends a request to the tray of this sign-in. False when no tray is running.
bool SendTrayRequest(TrayRequest request);

// The running tray's hidden window, or null. A test uses its class to find it.
HWND FindTray();
std::wstring TrayWindowClass();

// Menu command IDs, which a test sends as WM_COMMAND.
enum TrayCommand : unsigned {
    kCmdRestart = 1,
    kCmdShutdown = 2,
    kCmdSignOut = 3,
    kCmdSave = 10,
    kCmdRestore = 11,
    kCmdCancelRestore = 12,
    kCmdAutostart = 20,
    kCmdOpenSettings = 21,
    kCmdOpenLog = 22,
    kCmdOpenLastRestore = 23,
    kCmdExit = 30,
};

}  // namespace reopener
