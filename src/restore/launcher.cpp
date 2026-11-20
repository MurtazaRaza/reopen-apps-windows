#include "restore/launcher.h"

#include <windows.h>

#include <shellapi.h>
#include <shobjidl.h>
#include <userenv.h>
#include <wrl/client.h>

#include <format>

#include "core/log.h"
#include "core/strutil.h"

namespace reopener {

namespace {

using Microsoft::WRL::ComPtr;

void AppendQuoted(std::wstring& out, const std::wstring& arg) {
    // Commas and semicolons need no quotes for a standard parser, but explorer.exe splits its
    // command line on them.
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\",;") == std::wstring::npos) {
        out += arg;
        return;
    }
    out += L'"';
    for (size_t i = 0;; ++i) {
        size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == arg.size()) {
            // Backslashes before the closing quote must be doubled, or they would escape it.
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
        } else {
            out.append(backslashes, L'\\');
        }
        out += arg[i];
    }
    out += L'"';
}

std::wstring JoinArgs(const std::vector<std::string>& args) {
    std::wstring out;
    for (const std::string& arg : args) {
        if (!out.empty()) out += L' ';
        AppendQuoted(out, ToWide(arg));
    }
    return out;
}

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

bool DirectoryExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// The environment a program gets when the user starts it from the Start menu.
class UserEnvironment {
public:
    UserEnvironment() {
        HANDLE token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(),
                             TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, &token)) {
            if (!CreateEnvironmentBlock(&block_, token, FALSE)) block_ = nullptr;
            CloseHandle(token);
        }
        if (!block_) log::Warn("could not build a clean environment; apps inherit ours");
    }
    ~UserEnvironment() {
        if (block_) DestroyEnvironmentBlock(block_);
    }
    UserEnvironment(const UserEnvironment&) = delete;
    UserEnvironment& operator=(const UserEnvironment&) = delete;
    void* Block() const { return block_; }

private:
    void* block_ = nullptr;
};

LaunchResult LaunchProcess(const LaunchStep& step) {
    LaunchResult result;
    const std::wstring exe = ToWide(step.exe);
    std::vector<std::wstring> args;
    for (const std::string& arg : step.args) args.push_back(ToWide(arg));
    std::wstring commandLine = BuildCommandLine(exe, args);

    std::wstring cwd = ToWide(step.cwd);
    if (cwd.empty() || !DirectoryExists(cwd)) {
        const size_t slash = exe.find_last_of(L"\\/");
        cwd = slash == std::wstring::npos ? std::wstring() : exe.substr(0, slash);
    }

    const UserEnvironment environment;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};

    // A console program gets its own console instead of sharing ours. Breaking away from our
    // job keeps the app alive when whatever started Reopener cleans up after it; not every
    // job allows that, so fall back to starting inside it.
    const DWORD flags = CREATE_NEW_CONSOLE | (environment.Block() ? CREATE_UNICODE_ENVIRONMENT : 0);
    BOOL started = FALSE;
    DWORD error = ERROR_SUCCESS;
    for (const DWORD extra : {DWORD{CREATE_BREAKAWAY_FROM_JOB}, DWORD{0}}) {
        started = CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                                 flags | extra, environment.Block(),
                                 cwd.empty() ? nullptr : cwd.c_str(), &startup, &process);
        if (started) break;
        error = GetLastError();
        if (error != ERROR_ACCESS_DENIED) break;
    }
    if (!started) {
        result.error = error == ERROR_ELEVATION_REQUIRED ? "it needs administrator rights"
                                                         : SystemMessage(error);
        return result;
    }
    result.ok = true;
    result.pid = process.dwProcessId;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return result;
}

LaunchResult LaunchPackagedApp(const LaunchStep& step) {
    LaunchResult result;
    const std::wstring aumid = ToWide(step.aumid);
    const std::wstring arguments = JoinArgs(step.args);

    ComPtr<IApplicationActivationManager> manager;
    HRESULT hr = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
                                  CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager));
    if (SUCCEEDED(hr)) {
        CoAllowSetForegroundWindow(manager.Get(), nullptr);
        DWORD pid = 0;
        hr = manager->ActivateApplication(aumid.c_str(),
                                          arguments.empty() ? nullptr : arguments.c_str(), AO_NONE,
                                          &pid);
        if (SUCCEEDED(hr)) {
            result.ok = true;
            result.pid = pid;
            return result;
        }
    }
    log::Warn("activating {} failed (0x{:08x}); trying the apps folder", step.aumid,
              static_cast<unsigned>(hr));

    // Second route: the same thing the Start menu does. It does not say which process started.
    const std::wstring target = L"shell:AppsFolder\\" + aumid;
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpFile = target.c_str();
    info.lpParameters = arguments.empty() ? nullptr : arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) {
        result.ok = true;
        return result;
    }
    result.error = std::format("Windows could not start the app (0x{:08x})",
                               static_cast<unsigned>(hr));
    return result;
}

}  // namespace

std::wstring BuildCommandLine(const std::wstring& exe, const std::vector<std::wstring>& args) {
    // The program name is parsed by simpler rules than the arguments: it is taken up to the
    // closing quote, with no escapes. A path cannot contain a quote, so plain quoting is exact.
    std::wstring out = L"\"" + exe + L"\"";
    for (const std::wstring& arg : args) {
        out += L' ';
        AppendQuoted(out, arg);
    }
    return out;
}

std::string DescribeStep(const LaunchStep& step) {
    if (step.kind == LaunchStep::Kind::PackagedApp) {
        const std::string args = ToUtf8(JoinArgs(step.args));
        return "app " + step.aumid + (args.empty() ? std::string() : " " + args);
    }
    std::vector<std::wstring> args;
    for (const std::string& arg : step.args) args.push_back(ToWide(arg));
    return ToUtf8(BuildCommandLine(ToWide(step.exe), args));
}

LaunchResult Launch(const LaunchStep& step) {
    LaunchResult result = step.kind == LaunchStep::Kind::PackagedApp ? LaunchPackagedApp(step)
                                                                    : LaunchProcess(step);
    if (result.ok) {
        log::Info("launched {} (pid {})", DescribeStep(step), result.pid);
    } else {
        log::Error("could not launch {}: {}", DescribeStep(step), result.error);
    }
    return result;
}

}  // namespace reopener
