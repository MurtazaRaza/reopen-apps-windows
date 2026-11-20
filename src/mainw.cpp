// reopenerw.exe: Reopener without a console window, for what runs at sign-in.
//
//   reopenerw --autostart         what Windows runs at sign-in. Hands over to a second copy
//                                 and returns at once, so that Windows, which may wait for a
//                                 sign-in program to finish before starting the next one, is
//                                 not held up while apps are reopened.
//   reopenerw --sign-in-restore   the work itself: reopen the saved layout if it is marked
//                                 for that and comes from an earlier sign-in.

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "core/log.h"
#include "core/paths.h"
#include "shell/startup.h"

namespace {

int HandOver() {
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    std::wstring command = L"\"" + std::wstring(self) + L"\" --sign-in-restore";

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
        reopener::log::Error("sign-in: could not start the restore (error {})", GetLastError());
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    for (int i = 1; argv && i < argc; ++i) args.emplace_back(argv[i]);
    LocalFree(argv);

    reopener::log::Init(reopener::LogDir());
    if (args.size() == 1 && args[0] == L"--autostart") return HandOver();
    if (args.size() == 1 && args[0] == L"--sign-in-restore") {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
        const int code = reopener::RunSignInRestore();
        CoUninitialize();
        return code;
    }
    // Started by hand with nothing to do. The tray icon will live here (M7).
    return 2;
}
