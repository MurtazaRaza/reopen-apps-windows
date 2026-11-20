#pragma once

#include <windows.h>

#include "shell/power.h"
#include "shell/preview.h"

namespace reopener {

// Asks whether to go ahead with "restart and reopen" (or shut down, or sign out), showing
// what would come back. True when the user chose to go ahead. Blocks, running a message loop.
bool ConfirmExit(HWND owner, PowerAction action, const ExitPreview& preview);

// The text on the dialog's go-ahead button: "Restart", "Shut down", "Sign out".
const wchar_t* ExitButtonText(PowerAction action);

// The dialog's title, so that a test can find it.
inline constexpr wchar_t kConfirmTitle[] = L"Reopener";

}  // namespace reopener
