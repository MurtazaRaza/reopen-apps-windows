#include "shell/startup.h"

#include <windows.h>

#include <format>
#include <fstream>
#include <optional>

#include "capture/capture.h"
#include "core/log.h"
#include "core/oplock.h"
#include "core/paths.h"
#include "core/strutil.h"
#include "restore/orchestrator.h"
#include "shell/report.h"

namespace reopener {

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunOnceKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce";

constexpr DWORD kShellWaitMs = 60000;        // for the taskbar to exist after sign-in
constexpr DWORD kGraceMs = 3000;             // for apps that start themselves to show up
constexpr DWORD kGraceOverlapMs = 12000;     // longer when Windows reopens apps as well
constexpr int kSignInAppearMs = 120000;      // a cold start is slow
constexpr int kSignInLateMs = 60000;         // for a first window that was replaced

// The name of our value under Run and RunOnce. A test sets its own so it never touches the
// real one.
std::wstring ValueName() {
    wchar_t value[64] = {};
    const DWORD length = GetEnvironmentVariableW(L"REOPENER_STARTUP_VALUE", value, 64);
    return length > 0 && length < 64 ? std::wstring(value) : std::wstring(L"Reopener");
}

std::optional<std::wstring> ReadString(const wchar_t* key, const std::wstring& name) {
    wchar_t buffer[1024] = {};
    DWORD size = sizeof(buffer) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name.c_str(), RRF_RT_REG_SZ, nullptr, buffer,
                     &size) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return std::wstring(buffer);
}

bool WriteString(const wchar_t* key, const std::wstring& name, const std::wstring& value,
                 std::string* error) {
    HKEY handle = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                                     &handle, nullptr);
    if (status == ERROR_SUCCESS) {
        status = RegSetValueExW(handle, name.c_str(), 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(value.c_str()),
                                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(handle);
    }
    if (status != ERROR_SUCCESS && error) {
        *error = "could not write the registry (error " + std::to_string(status) + ")";
    }
    return status == ERROR_SUCCESS;
}

bool DeleteValue(const wchar_t* key, const std::wstring& name) {
    const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, key, name.c_str());
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

DWORD ReadDword(const wchar_t* key, const wchar_t* name) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) !=
        ERROR_SUCCESS) {
        return 0;
    }
    return value;
}

bool WriteEntry(const wchar_t* key, std::string* error) {
    const std::filesystem::path exe = BackgroundExePath();
    std::error_code ec;
    if (!std::filesystem::exists(exe, ec)) {
        if (error) *error = "reopenerw.exe is not next to reopener.exe (" + ToUtf8(exe.wstring()) + ")";
        return false;
    }
    return WriteString(key, ValueName(), SignInCommand(exe), error);
}

bool IsCancelled(const SignInHooks& hooks) { return hooks.cancel && hooks.cancel->load(); }

// Sleeps, waking early to stop when cancelled. False when cancelled.
bool Pause(DWORD ms, const SignInHooks& hooks) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (GetTickCount64() < deadline) {
        if (IsCancelled(hooks)) return false;
        Sleep(100);
    }
    return !IsCancelled(hooks);
}

// The taskbar existing is the sign that the shell can be asked about virtual desktops.
bool WaitForShell(const SignInHooks& hooks) {
    const ULONGLONG deadline = GetTickCount64() + kShellWaitMs;
    while (GetTickCount64() < deadline) {
        if (GetShellWindow() && FindWindowW(L"Shell_TrayWnd", nullptr)) return true;
        if (!Pause(250, hooks)) return false;
    }
    log::Warn("the taskbar did not appear within {} s; going ahead anyway", kShellWaitMs / 1000);
    return !IsCancelled(hooks);
}

}  // namespace

void WriteLastRestore(const std::string& text) {
    std::ofstream out(LastRestorePath(), std::ios::binary | std::ios::trunc);
    if (out) out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::optional<Snapshot> SaveForExit(std::string* error) {
    OperationLock lock;
    if (!lock.Held()) {
        *error = "another save or restore is already running";
        return std::nullopt;
    }
    Snapshot snapshot = CaptureSnapshot();
    snapshot.pending = true;
    const std::filesystem::path path = SnapshotPath();
    if (!SaveSnapshot(path, snapshot, error)) return std::nullopt;
    // Something has to run at the next sign-in. With autostart on, that is already so.
    if (!IsAutostartOn() && !ArmOnce(error)) {
        *error = "could not arrange for the layout to be reopened at sign-in: " + *error;
        DisarmExit();
        return std::nullopt;
    }
    return snapshot;
}

void DisarmExit() {
    std::string error;
    if (!SetPending(SnapshotPath(), false, &error)) log::Error("could not clear the mark: {}", error);
    DisarmOnce();
}

SignInDecision DecideSignIn(const Snapshot& snapshot, const LogonIdentity& now) {
    if (!snapshot.pending) return SignInDecision::NotPending;
    const LogonSession& then = snapshot.logonSession;
    // Unknown on either side: nothing shows the shutdown happened, so do not act.
    if (then.id.empty() || now.id.empty()) return SignInDecision::SameSession;
    const bool sameId = then.id == now.id;
    const bool timesKnown = !then.time.empty() && !now.time.empty();
    const bool same = sameId && (!timesKnown || then.time == now.time);
    return same ? SignInDecision::SameSession : SignInDecision::Restore;
}

std::filesystem::path BackgroundExePath() {
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    return std::filesystem::path(self).parent_path() / L"reopenerw.exe";
}

std::wstring SignInCommand(const std::filesystem::path& backgroundExe) {
    return L"\"" + backgroundExe.wstring() + L"\" --autostart";
}

bool IsAutostartOn() { return ReadString(kRunKey, ValueName()).has_value(); }

bool SetAutostart(bool on, std::string* error) {
    if (on) return WriteEntry(kRunKey, error);
    if (!DeleteValue(kRunKey, ValueName())) {
        if (error) *error = "could not remove the registry entry";
        return false;
    }
    return true;
}

bool IsArmedOnce() { return ReadString(kRunOnceKey, ValueName()).has_value(); }

bool ArmOnce(std::string* error) { return WriteEntry(kRunOnceKey, error); }

void DisarmOnce() { DeleteValue(kRunOnceKey, ValueName()); }

bool WindowsRestartsApps() {
    return ReadDword(L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", L"RestartApps") != 0;
}

bool ExplorerReopensFolders() {
    return ReadDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                     L"PersistBrowsers") != 0;
}

bool SetPending(const std::filesystem::path& snapshotPath, bool pending, std::string* error) {
    std::optional<Snapshot> snapshot = LoadSnapshot(snapshotPath, error);
    if (!snapshot) return false;
    if (snapshot->pending == pending) return true;
    snapshot->pending = pending;
    return SaveSnapshot(snapshotPath, *snapshot, error);
}

std::filesystem::path LastRestorePath() { return DataDir() / L"last-restore.txt"; }

SignInResult RunSignInRestore(const SignInHooks& hooks) {
    SignInResult result;
    // Another Reopener may be mid-save; give it a moment rather than racing it.
    OperationLock lock(10000);
    if (!lock.Held()) {
        log::Warn("sign-in: another save or restore is running; nothing done");
        result.code = 1;
        return result;
    }

    const std::filesystem::path path = SnapshotPath();
    std::string error;
    std::optional<Snapshot> saved = LoadSnapshot(path, &error);
    if (!saved) {
        log::Info("sign-in: nothing to reopen ({})", error);
        return result;
    }
    switch (DecideSignIn(*saved, CurrentLogonIdentity())) {
        case SignInDecision::NotPending:
            log::Info("sign-in: the saved layout is not marked for reopening");
            return result;
        case SignInDecision::SameSession:
            log::Info("sign-in: the saved layout is marked but was saved in this sign-in; "
                      "nothing done");
            return result;
        case SignInDecision::Restore:
            break;
    }

    // The mark comes off before anything is started. Whatever happens next, the same layout
    // is never reopened at a later sign-in.
    if (!SetPending(path, false, &error)) {
        log::Error("sign-in: could not clear the mark, so nothing is reopened: {}", error);
        result.code = 1;
        return result;
    }
    log::Info("sign-in: reopening the layout saved {}", saved->capturedAt);
    result.restored = true;

    // Apps that start themselves, and those Windows brings back, need a moment to show their
    // windows; started too early, they would be started twice.
    const bool overlap = WindowsRestartsApps() || ExplorerReopensFolders();
    if (!WaitForShell(hooks) || !Pause(overlap ? kGraceOverlapMs : kGraceMs, hooks)) {
        log::Warn("sign-in: cancelled before anything was started");
        result.report.cancelled = true;
        result.saved = std::move(saved);
        WriteLastRestore(std::format("Sign-in restore, {}: cancelled before anything was started.\n",
                                     NowIso8601Utc()));
        return result;
    }
    if (hooks.starting) hooks.starting();

    std::string progress;
    RestoreOptions options;
    options.minAppearTimeoutMs = kSignInAppearMs;
    options.lateWaitMs = kSignInLateMs;
    options.cancel = hooks.cancel;
    options.counts = hooks.counts;
    options.progress = [&progress, &hooks](const std::string& line) {
        log::Info("sign-in: {}", line);
        progress += line + "\n";
        if (hooks.progress) hooks.progress(line);
    };
    const ULONGLONG started = GetTickCount64();
    result.report = RestoreAll(*saved, options);
    const double seconds = static_cast<double>(GetTickCount64() - started) / 1000.0;

    std::string text = std::format("Reopened at sign-in, {} (layout saved {}), in {:.1f} s\n\n",
                                   NowIso8601Utc(), saved->capturedAt, seconds);
    if (!progress.empty()) text += progress + "\n";
    text += result.report.cancelled ? std::string("Cancelled: windows were left where they are.\n")
                                    : FormatRestoreReport(*saved, result.report, ReportStyle{});
    WriteLastRestore(text);
    result.code = result.report.cancelled || RestoreFailed(result.report, /*dryRun=*/false) ? 1 : 0;
    result.saved = std::move(saved);
    return result;
}

}  // namespace reopener
