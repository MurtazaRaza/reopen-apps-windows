#pragma once

#include <windows.h>

#include <string>

namespace reopener {

struct ProcessInfo {
    DWORD pid = 0;
    std::wstring exePath;
    bool haveCommandLine = false;
    std::wstring commandLine;
    std::wstring cwd;
    // True when the process runs elevated, or is locked down enough that we could not tell.
    // Either way a normal-integrity process cannot move its windows.
    bool elevated = false;
    std::wstring packageAumid;  // app user model ID of a packaged process
};

// Best effort: fields that cannot be read are left empty.
ProcessInfo QueryProcess(DWORD pid);

// App user model ID set on a window, which is how the shell groups store-app frames.
std::wstring WindowAumid(HWND hwnd);

}  // namespace reopener
