// reopenerw.exe: Reopener without a console window. The tray icon lives here.
//
//   reopenerw                     the tray icon and its menu
//   reopenerw --autostart         what Windows runs at sign-in. Hands over to a second copy
//                                 and returns at once, so that Windows, which may wait for a
//                                 sign-in program to finish before starting the next one, is
//                                 not held up while apps are reopened.
//   reopenerw --tray --sign-in    that second copy: the tray, reopening the saved layout first
//                                 if it is marked for that and comes from an earlier sign-in.
//                                 It stays only if autostart is on.
//   reopenerw restart | shutdown | signout
//                                 the confirm dialog, then the same as the tray menu; for
//                                 shortcuts on Start or the taskbar. Handed to the running
//                                 tray if there is one.
//   reopenerw --exit              closes the running tray
//   reopenerw --sign-in-restore   the sign-in restore with no tray, writing only last-restore.txt

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <optional>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/paths.h"
#include "shell/startup.h"
#include "shell/tray.h"

namespace {

int HandOver() {
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    std::wstring command = L"\"" + std::wstring(self) + L"\" --tray --sign-in";

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
        reopener::log::Error("sign-in: could not start the tray (error {})", GetLastError());
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

std::optional<reopener::PowerAction> ActionNamed(const std::wstring& word) {
    if (word == L"restart") return reopener::PowerAction::Restart;
    if (word == L"shutdown") return reopener::PowerAction::Shutdown;
    if (word == L"signout") return reopener::PowerAction::SignOut;
    return std::nullopt;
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
        const int code = reopener::RunSignInRestore().code;
        CoUninitialize();
        return code;
    }
    if (args.size() == 1 && args[0] == L"--exit") {
        return reopener::SendTrayRequest(reopener::TrayRequest::Exit) ? 0 : 1;
    }

    reopener::TrayOptions options;
    if (args.empty() || (args.size() == 1 && args[0] == L"--tray")) {
        return reopener::RunTray(options);
    }
    if (args.size() == 2 && args[0] == L"--tray" && args[1] == L"--sign-in") {
        options.signIn = true;
        options.stay = reopener::IsAutostartOn();
        return reopener::RunTray(options);
    }
    if (args.size() == 1) {
        if (const auto action = ActionNamed(args[0])) {
            options.action = action;
            options.stay = false;
            return reopener::RunTray(options);  // hands over to a running tray if there is one
        }
    }
    MessageBoxW(nullptr,
                L"Unknown arguments. Run reopenerw.exe with none for the tray icon, or with "
                L"restart, shutdown or signout.",
                L"Reopener", MB_OK | MB_ICONINFORMATION);
    return 2;
}
