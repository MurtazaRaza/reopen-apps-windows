#include "shell/tray.h"

#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>

#include <atomic>
#include <cstdio>
#include <format>
#include <functional>
#include <memory>
#include <thread>

#include "adapters/adapter.h"
#include "capture/capture.h"
#include "core/config.h"
#include "core/log.h"
#include "core/oplock.h"
#include "core/paths.h"
#include "core/strutil.h"
#include "restore/orchestrator.h"
#include "shell/confirm.h"
#include "shell/hotkey.h"
#include "shell/preview.h"
#include "shell/report.h"
#include "shell/startup.h"
#include "shell/tray_icon.h"

namespace reopener {

namespace {

constexpr UINT kIconId = 1;
constexpr int kHotkeyId = 1;

constexpr UINT kMsgIcon = WM_APP + 1;     // events on the tray icon
constexpr UINT kMsgCounts = WM_APP + 2;   // worker: wParam done, lParam total
constexpr UINT kMsgStarting = WM_APP + 3; // worker: the sign-in wait is over
constexpr UINT kMsgDone = WM_APP + 4;     // worker: lParam is a WorkResult*, ours to delete

constexpr UINT_PTR kTimerExitWatch = 1;  // no verdict from Windows after an exit request
constexpr UINT_PTR kTimerLinger = 2;     // a one-job tray waits this long for its notification
constexpr UINT_PTR kTimerAddIcon = 3;    // the taskbar was not there yet

constexpr UINT kExitWatchMs = 10 * 60 * 1000;
constexpr UINT kLingerMs = 30 * 1000;
constexpr UINT kAddIconRetryMs = 2000;

constexpr wchar_t kRequestMessage[] = L"Reopener.TrayRequest";

// A test runs with its own data folder, and then also with its own tray, so that it never
// talks to the real one.
std::wstring InstanceSuffix() {
    wchar_t dir[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"REOPENER_DATA_DIR", dir, static_cast<DWORD>(std::size(dir)));
    if (n == 0 || n >= std::size(dir)) return {};
    const std::string lower = ToLowerAscii(ToUtf8(dir));
    return std::format(L".{:016x}", std::hash<std::string>{}(lower));
}

std::wstring Truncated(const std::string& utf8, size_t chars) {
    std::wstring wide = ToWide(utf8);
    if (wide.size() >= chars) wide = Truncate(wide, chars - 1);
    return wide;
}

void OpenFile(const std::filesystem::path& path) {
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result > 32) return;
    // No program is set to open this kind of file.
    const std::wstring args = L"\"" + path.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"notepad.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

PowerAction ActionOf(const std::string& name) {
    if (name == "shutdown") return PowerAction::Shutdown;
    if (name == "signout") return PowerAction::SignOut;
    return PowerAction::Restart;
}

enum class Job { None, Save, Restore, SignIn };

struct WorkResult {
    Job job = Job::None;
    std::string title;
    std::string text;
    bool warning = false;
    bool opensReport = false;  // clicking the notification shows last-restore.txt
};

class Tray {
public:
    explicit Tray(const TrayOptions& options) : options_(options), stay_(options.stay) {}
    ~Tray();

    bool Create();

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);

    bool Idle() const { return job_ == Job::None && !exitWatch_ && !dialogOpen_; }

    // The icon.
    void AddIcon();
    void UpdateIcon();
    void SetStatus(const std::string& tip, double progress);
    void Notify(const std::string& title, const std::string& text, bool warning = false,
                bool opensReport = false);

    // Settings.
    void ApplyConfig();

    // What the menu does.
    void ShowMenu(int x, int y);
    void Command(UINT id);
    void StartExit(PowerAction action);
    void StartJob(Job job, std::function<WorkResult(const std::atomic<bool>& cancel, HWND hwnd)> work);
    void StartSave();
    void StartRestore();
    void StartSignIn();
    void FinishJob(std::unique_ptr<WorkResult> result);
    void OnExitVerdict(bool ending);
    void Quit();
    void MaybeQuit();

    const TrayOptions options_;
    bool stay_;
    HWND hwnd_ = nullptr;
    UINT taskbarCreated_ = 0;
    UINT requestMessage_ = 0;

    HICON icon_ = nullptr;
    bool iconAdded_ = false;
    int addIconTries_ = 0;
    std::wstring tip_ = L"Reopener";
    double progress_ = -1;
    bool balloonUp_ = false;
    bool balloonOpensReport_ = false;

    Job job_ = Job::None;
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    bool dialogOpen_ = false;
    bool exitWatch_ = false;  // we asked Windows to end the session and are waiting
    PowerAction exitAction_ = PowerAction::Restart;

    std::string hotkeyText_;
    bool hotkeyRegistered_ = false;
    PowerAction hotkeyAction_ = PowerAction::Restart;
    std::vector<std::string> shownProblems_;
};

Tray::~Tray() {
    if (worker_.joinable()) {
        cancel_.store(true);
        worker_.join();
    }
    if (icon_) DestroyIcon(icon_);
}

bool Tray::Create() {
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    requestMessage_ = RegisterWindowMessageW(kRequestMessage);

    const std::wstring cls = TrayWindowClass();
    WNDCLASSW wc = {};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls.c_str();
    if (!RegisterClassW(&wc)) return false;

    // A real top-level window, never shown, so that Windows asks it about the session ending;
    // message-only windows are not asked.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, cls.c_str(), L"Reopener", WS_POPUP, 0, 0, 0, 0,
                            nullptr, nullptr, wc.hInstance, this);
    if (!hwnd_) return false;
    // Other processes of this user post requests to it, and a test sends menu commands.
    ChangeWindowMessageFilterEx(hwnd_, requestMessage_, MSGFLT_ALLOW, nullptr);

    AddIcon();
    ApplyConfig();
    log::Info("tray started{}{}", options_.signIn ? " for the sign-in restore" : "",
              stay_ ? "" : " for one job");

    if (options_.signIn) {
        StartSignIn();
    } else if (options_.action) {
        PostMessageW(hwnd_, requestMessage_, static_cast<WPARAM>(*options_.action) + 1, 0);
    }
    return true;
}

LRESULT CALLBACK Tray::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<Tray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (!self->hwnd_) self->hwnd_ = hwnd;
    return self->Handle(message, wParam, lParam);
}

LRESULT Tray::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == taskbarCreated_ && taskbarCreated_ != 0) {
        // Explorer started, or restarted: the icon has to be added again.
        iconAdded_ = false;
        AddIcon();
        return 0;
    }
    if (message == requestMessage_ && requestMessage_ != 0) {
        switch (static_cast<TrayRequest>(wParam)) {
            case TrayRequest::Restart: StartExit(PowerAction::Restart); break;
            case TrayRequest::Shutdown: StartExit(PowerAction::Shutdown); break;
            case TrayRequest::SignOut: StartExit(PowerAction::SignOut); break;
            case TrayRequest::Hello:
                Notify("Reopener is running", "Its menu is on the Reopener icon in the notification area.");
                break;
            case TrayRequest::Exit: Quit(); break;
        }
        return 0;
    }

    switch (message) {
        case kMsgIcon:
            switch (LOWORD(lParam)) {
                case WM_CONTEXTMENU:
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    ShowMenu(GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam));
                    break;
                case NIN_BALLOONUSERCLICK:
                    balloonUp_ = false;
                    if (balloonOpensReport_) OpenFile(LastRestorePath());
                    MaybeQuit();
                    break;
                case NIN_BALLOONTIMEOUT:
                case NIN_BALLOONHIDE:
                    balloonUp_ = false;
                    MaybeQuit();
                    break;
            }
            return 0;

        case WM_COMMAND:
            Command(LOWORD(wParam));
            return 0;

        case WM_HOTKEY:
            if (wParam == kHotkeyId) StartExit(hotkeyAction_);
            return 0;

        case kMsgCounts: {
            const int done = static_cast<int>(wParam);
            const int total = static_cast<int>(lParam);
            if (total > 0) {
                SetStatus(std::format("Reopener: reopening windows, {} of {}", done, total),
                          static_cast<double>(done) / total);
            }
            return 0;
        }
        case kMsgStarting:
            SetStatus("Reopener: reopening windows", 0);
            return 0;
        case kMsgDone:
            FinishJob(std::unique_ptr<WorkResult>(reinterpret_cast<WorkResult*>(lParam)));
            return 0;

        case WM_TIMER:
            if (wParam == kTimerExitWatch) {
                KillTimer(hwnd_, kTimerExitWatch);
                if (exitWatch_) {
                    exitWatch_ = false;
                    DisarmExit();
                    log::Warn("nothing heard from Windows about the {}; the mark is cleared",
                              PowerActionName(exitAction_));
                    Notify("Nothing will be reopened",
                           std::format("Windows did not {} within ten minutes, so the saved layout "
                                       "will not be reopened at the next sign-in.",
                                       PowerActionName(exitAction_)),
                           true);
                }
            } else if (wParam == kTimerLinger) {
                KillTimer(hwnd_, kTimerLinger);
                balloonUp_ = false;
                MaybeQuit();
            } else if (wParam == kTimerAddIcon) {
                KillTimer(hwnd_, kTimerAddIcon);
                AddIcon();
            }
            return 0;

        case WM_QUERYENDSESSION:
            return TRUE;  // never in the way
        case WM_ENDSESSION:
            OnExitVerdict(wParam != 0);
            return 0;

        case WM_SETTINGCHANGE:
            if (lParam && std::wstring_view(reinterpret_cast<const wchar_t*>(lParam)) == L"ImmersiveColorSet") {
                UpdateIcon();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            UpdateIcon();
            return 0;

        case WM_CLOSE:
            Quit();
            return 0;
        case WM_DESTROY:
            if (hotkeyRegistered_) UnregisterHotKey(hwnd_, kHotkeyId);
            if (iconAdded_) {
                NOTIFYICONDATAW nid = {};
                nid.cbSize = sizeof(nid);
                nid.hWnd = hwnd_;
                nid.uID = kIconId;
                Shell_NotifyIconW(NIM_DELETE, &nid);
                iconAdded_ = false;
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

// ---- The icon --------------------------------------------------------------------------------

void Tray::UpdateIcon() {
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(hwnd_));
    HICON fresh = MakeGlyphIcon(size, progress_, TaskbarIsLight());
    if (!fresh) return;
    if (iconAdded_) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kIconId;
        nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        nid.hIcon = fresh;
        wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
    if (icon_) DestroyIcon(icon_);
    icon_ = fresh;
}

void Tray::AddIcon() {
    if (iconAdded_) return;
    UpdateIcon();
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kMsgIcon;
    nid.hIcon = icon_;
    wcsncpy_s(nid.szTip, tip_.c_str(), _TRUNCATE);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        // Early at sign-in the taskbar may not be there yet. It announces itself when it
        // comes, but a few retries cover a missed announcement.
        if (++addIconTries_ <= 30) SetTimer(hwnd_, kTimerAddIcon, kAddIconRetryMs, nullptr);
        return;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    iconAdded_ = true;
}

void Tray::SetStatus(const std::string& tip, double progress) {
    tip_ = Truncated(tip, 128);
    progress_ = progress;
    UpdateIcon();
}

void Tray::Notify(const std::string& title, const std::string& text, bool warning, bool opensReport) {
    log::Info("notification: {}: {}", title, text);
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kIconId;
    nid.uFlags = NIF_INFO;
    wcsncpy_s(nid.szInfoTitle, Truncated(title, 64).c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, Truncated(text, 256).c_str(), _TRUNCATE);
    nid.dwInfoFlags = (warning ? NIIF_WARNING : NIIF_INFO) | NIIF_RESPECT_QUIET_TIME;
    balloonUp_ = iconAdded_ && Shell_NotifyIconW(NIM_MODIFY, &nid);
    balloonOpensReport_ = opensReport;
    if (balloonUp_ && !stay_) SetTimer(hwnd_, kTimerLinger, kLingerMs, nullptr);
}

// ---- Settings --------------------------------------------------------------------------------

void Tray::ApplyConfig() {
    const std::vector<std::string> problems = ReloadConfig();
    if (!problems.empty() && problems != shownProblems_) {
        Notify("config.json has a problem",
               problems.size() == 1 ? problems[0]
                                    : std::format("{} (and {} more; see the log)", problems[0],
                                                  problems.size() - 1),
               true);
    }
    shownProblems_ = problems;

    const std::shared_ptr<const Config> config = ActiveConfig();
    hotkeyAction_ = ActionOf(config->hotkeyAction);
    if (config->hotkey == hotkeyText_) return;
    if (hotkeyRegistered_) {
        UnregisterHotKey(hwnd_, kHotkeyId);
        hotkeyRegistered_ = false;
    }
    hotkeyText_ = config->hotkey;
    if (hotkeyText_.empty()) return;

    std::string error;
    const std::optional<Hotkey> hotkey = ParseHotkey(hotkeyText_, &error);
    if (!hotkey) {
        Notify("config.json has a problem", error, true);
        return;
    }
    if (!RegisterHotKey(hwnd_, kHotkeyId, hotkey->modifiers | MOD_NOREPEAT, hotkey->key)) {
        log::Warn("hotkey {} could not be registered (error {})", hotkeyText_, GetLastError());
        Notify("The hotkey is not available",
               std::format("{} is already used by another program. Choose another in config.json.",
                           hotkeyText_),
               true);
        return;
    }
    hotkeyRegistered_ = true;
    log::Info("hotkey {} opens the {} dialog", hotkeyText_, PowerActionName(hotkeyAction_));
}

// ---- The menu --------------------------------------------------------------------------------

void Tray::ShowMenu(int x, int y) {
    ApplyConfig();
    const bool idle = Idle();
    const UINT ready = idle ? MF_ENABLED : MF_GRAYED;
    std::error_code ec;
    const bool haveSnapshot = std::filesystem::exists(SnapshotPath(), ec);
    const bool haveReport = std::filesystem::exists(LastRestorePath(), ec);

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | ready, kCmdRestart, L"Restart and reopen…");
    AppendMenuW(menu, MF_STRING | ready, kCmdShutdown, L"Shut down and reopen…");
    AppendMenuW(menu, MF_STRING | ready, kCmdSignOut, L"Sign out and reopen…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | ready, kCmdSave, L"Save layout now");
    if (job_ == Job::Restore || job_ == Job::SignIn) {
        AppendMenuW(menu, MF_STRING, kCmdCancelRestore, L"Cancel restore");
    } else {
        AppendMenuW(menu, MF_STRING | (idle && haveSnapshot ? MF_ENABLED : MF_GRAYED), kCmdRestore,
                    L"Restore saved layout");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (IsAutostartOn() ? MF_CHECKED : MF_UNCHECKED), kCmdAutostart,
                L"Start with Windows");
    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Open settings file");
    AppendMenuW(menu, MF_STRING, kCmdOpenLog, L"Open log");
    if (haveReport) AppendMenuW(menu, MF_STRING, kCmdOpenLastRestore, L"Show last restore");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    // Without this the menu does not close when the user clicks elsewhere.
    SetForegroundWindow(hwnd_);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    TrackPopupMenuEx(menu, align | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON, x, y, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void Tray::Command(UINT id) {
    switch (id) {
        case kCmdRestart: StartExit(PowerAction::Restart); break;
        case kCmdShutdown: StartExit(PowerAction::Shutdown); break;
        case kCmdSignOut: StartExit(PowerAction::SignOut); break;
        case kCmdSave: StartSave(); break;
        case kCmdRestore: StartRestore(); break;
        case kCmdCancelRestore:
            if (job_ == Job::Restore || job_ == Job::SignIn) {
                cancel_.store(true);
                SetStatus("Reopener: cancelling", progress_);
            }
            break;
        case kCmdAutostart: {
            const bool on = !IsAutostartOn();
            std::string error;
            if (!SetAutostart(on, &error)) {
                Notify("Could not change starting with Windows", error, true);
            } else {
                // With the standing entry on, the one-time entry is no longer needed.
                if (on) DisarmOnce();
                stay_ = stay_ || on;
                log::Info("autostart turned {}", on ? "on" : "off");
            }
            break;
        }
        case kCmdOpenSettings: {
            const std::filesystem::path path = ConfigPath();
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) {
                std::FILE* file = nullptr;
                if (_wfopen_s(&file, path.c_str(), L"wb") == 0 && file) {
                    const std::string text = ConfigTemplate();
                    std::fwrite(text.data(), 1, text.size(), file);
                    std::fclose(file);
                }
            }
            OpenFile(path);
            break;
        }
        case kCmdOpenLog: OpenFile(LogDir() / L"reopener.log"); break;
        case kCmdOpenLastRestore: OpenFile(LastRestorePath()); break;
        case kCmdExit: Quit(); break;
    }
}

// ---- Restart, shut down, sign out ------------------------------------------------------------

void Tray::StartExit(PowerAction action) {
    if (!Idle()) {
        if (!dialogOpen_) {
            Notify("Reopener is busy",
                   exitWatch_ ? "Windows has already been asked to end the session."
                              : "Wait for the current save or restore to finish, or cancel it.");
        }
        return;
    }
    ApplyConfig();

    // The dialog shows what would come back, as a restore at the next sign-in would see it.
    dialogOpen_ = true;
    const Snapshot now = CaptureSnapshot(/*quiet=*/true);
    const ExitPreview preview = PreviewExit(now, SystemProbe(), *ActiveConfig(), FriendlyAppName);
    const bool go = ConfirmExit(nullptr, action, preview);
    dialogOpen_ = false;
    if (!go) {
        log::Info("{} and reopen: cancelled in the dialog", PowerActionName(action));
        MaybeQuit();
        return;
    }

    // Saved again now that the dialog is gone, in case something changed while it was open.
    std::string error;
    const std::optional<Snapshot> saved = SaveForExit(&error);
    if (!saved) {
        log::Error("save before {} failed: {}", PowerActionName(action), error);
        Notify("Nothing was saved", error, true);
        MaybeQuit();
        return;
    }
    const PowerResult asked = RequestExit(action);
    if (!asked.ok) {
        DisarmExit();
        log::Error("{} refused: {}", PowerActionName(action), asked.error);
        Notify(std::format("Windows refused to {}", PowerActionName(action)), asked.error, true);
        MaybeQuit();
        return;
    }
    log::Info("{}: saved {} windows, marked for reopening", PowerActionName(action),
              saved->WindowCount());

    exitWatch_ = true;
    exitAction_ = action;
    SetTimer(hwnd_, kTimerExitWatch, kExitWatchMs, nullptr);
    if (CurrentExitMode() != ExitMode::Real) {
        Notify("Test mode", std::format("Windows was not asked to {}. The layout is saved and "
                                        "marked for reopening.",
                                        PowerActionName(action)));
    }
}

void Tray::OnExitVerdict(bool ending) {
    if (ending) {
        log::Info("the session is ending");
        return;
    }
    // Whoever asked, this tray or a "reopener restart" command, a layout marked in this
    // sign-in must not be reopened at a later one: the session it was saved for goes on.
    const bool ours = exitWatch_;
    exitWatch_ = false;
    KillTimer(hwnd_, kTimerExitWatch);
    std::string error;
    const std::optional<Snapshot> saved = LoadSnapshot(SnapshotPath(), &error);
    if (saved && DecideSignIn(*saved, CurrentLogonIdentity()) == SignInDecision::SameSession) {
        DisarmExit();
        log::Warn("the session did not end; the mark is cleared");
        Notify("Nothing will be reopened",
               std::format("Windows did not {}: it was cancelled. The saved layout will not be "
                           "reopened at the next sign-in.",
                           ours ? PowerActionName(exitAction_) : "end the session"),
               true);
    }
    MaybeQuit();
}

// ---- Save and restore ------------------------------------------------------------------------

void Tray::StartJob(Job job,
                    std::function<WorkResult(const std::atomic<bool>& cancel, HWND hwnd)> work) {
    if (worker_.joinable()) worker_.join();
    job_ = job;
    cancel_.store(false);
    HWND hwnd = hwnd_;
    worker_ = std::thread([this, hwnd, job, work = std::move(work)] {
        auto result = std::make_unique<WorkResult>();
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
            *result = work(cancel_, hwnd);
            CoUninitialize();
        } else {
            result->title = "Something went wrong";
            result->text = "COM could not be initialised; see the log.";
            result->warning = true;
        }
        result->job = job;
        if (PostMessageW(hwnd, kMsgDone, 0, reinterpret_cast<LPARAM>(result.get()))) {
            result.release();
        }
    });
}

void Tray::StartSave() {
    if (!Idle()) return;
    SetStatus("Reopener: saving the layout", -1);
    StartJob(Job::Save, [](const std::atomic<bool>&, HWND) {
        WorkResult result;
        OperationLock lock;
        if (!lock.Held()) {
            return WorkResult{Job::Save, "Nothing was saved", "Another save or restore is running.", true};
        }
        const Snapshot snapshot = CaptureSnapshot();
        std::string error;
        if (!SaveSnapshot(SnapshotPath(), snapshot, &error)) {
            return WorkResult{Job::Save, "Nothing was saved", error, true};
        }
        result.title = "Layout saved";
        result.text = std::format("{} windows from {} apps on {} desktop(s).", snapshot.WindowCount(),
                                  snapshot.apps.size(), std::max<size_t>(snapshot.desktops.size(), 1));
        return result;
    });
}

void Tray::StartRestore() {
    if (!Idle()) return;
    SetStatus("Reopener: reopening windows", 0);
    StartJob(Job::Restore, [](const std::atomic<bool>& cancel, HWND hwnd) {
        std::string error;
        const std::optional<Snapshot> saved = LoadSnapshot(SnapshotPath(), &error);
        if (!saved) return WorkResult{Job::Restore, "Nothing to restore", error, true};
        OperationLock lock;
        if (!lock.Held()) {
            return WorkResult{Job::Restore, "Nothing was restored", "Another save or restore is running.", true};
        }
        RestoreOptions options;
        options.cancel = &cancel;
        options.counts = [hwnd](int done, int total) {
            PostMessageW(hwnd, kMsgCounts, static_cast<WPARAM>(done), static_cast<LPARAM>(total));
        };
        options.progress = [](const std::string& line) { log::Info("restore: {}", line); };
        const ULONGLONG started = GetTickCount64();
        const RestoreReport report = RestoreAll(*saved, options);
        const double seconds = static_cast<double>(GetTickCount64() - started) / 1000.0;

        WriteLastRestore(std::format("Restored from the tray, {} (layout saved {}), in {:.1f} s\n\n{}",
                                     NowIso8601Utc(), saved->capturedAt, seconds,
                                     report.cancelled ? std::string("Cancelled: windows were left where they are.\n")
                                                      : FormatRestoreReport(*saved, report, ReportStyle{})));
        const Notice notice = SummariseRestore(*saved, report, FriendlyAppName);
        WorkResult result{Job::Restore, notice.title, notice.text};
        result.warning = RestoreFailed(report, false);
        result.opensReport = true;
        return result;
    });
}

void Tray::StartSignIn() {
    SetStatus("Reopener: waiting for Windows to finish starting", 0);
    StartJob(Job::SignIn, [](const std::atomic<bool>& cancel, HWND hwnd) {
        SignInHooks hooks;
        hooks.cancel = &cancel;
        hooks.counts = [hwnd](int done, int total) {
            PostMessageW(hwnd, kMsgCounts, static_cast<WPARAM>(done), static_cast<LPARAM>(total));
        };
        hooks.starting = [hwnd] { PostMessageW(hwnd, kMsgStarting, 0, 0); };
        const SignInResult outcome = RunSignInRestore(hooks);
        WorkResult result;
        if (outcome.restored && outcome.saved) {
            const Notice notice = SummariseRestore(*outcome.saved, outcome.report, FriendlyAppName);
            result.title = notice.title;
            result.text = notice.text;
            result.warning = outcome.code != 0;
            result.opensReport = true;
        }
        return result;
    });
}

void Tray::FinishJob(std::unique_ptr<WorkResult> result) {
    if (worker_.joinable()) worker_.join();
    job_ = Job::None;
    SetStatus("Reopener", -1);
    if (!result->title.empty()) Notify(result->title, result->text, result->warning, result->opensReport);
    MaybeQuit();
}

// ---- Ending ----------------------------------------------------------------------------------

void Tray::Quit() {
    if (worker_.joinable()) {
        cancel_.store(true);
        worker_.join();
        // Its last message would arrive after the window is gone.
        MSG message;
        while (PeekMessageW(&message, hwnd_, kMsgDone, kMsgDone, PM_REMOVE)) {
            delete reinterpret_cast<WorkResult*>(message.lParam);
        }
    }
    if (exitWatch_) log::Warn("tray closed while waiting for Windows; a cancel would go unnoticed");
    log::Info("tray closed");
    DestroyWindow(hwnd_);
}

// A tray started for one job goes once that job, and its notification, are done.
void Tray::MaybeQuit() {
    if (stay_ || !Idle() || balloonUp_) return;
    Quit();
}

}  // namespace

std::wstring TrayWindowClass() { return L"ReopenerTray" + InstanceSuffix(); }

HWND FindTray() { return FindWindowW(TrayWindowClass().c_str(), nullptr); }

bool SendTrayRequest(TrayRequest request) {
    HWND tray = FindTray();
    if (!tray) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    // The tray's dialog has to be allowed to come to the front.
    AllowSetForegroundWindow(pid);
    return PostMessageW(tray, RegisterWindowMessageW(kRequestMessage), static_cast<WPARAM>(request), 0) != 0;
}

int RunTray(const TrayOptions& options) {
    const std::wstring mutexName = L"Local\\Reopener.Tray" + InstanceSuffix();
    HANDLE mutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (!mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // One tray per sign-in: hand the job over to the one that is running.
        CloseHandle(mutex);
        if (options.action) {
            SendTrayRequest(static_cast<TrayRequest>(static_cast<unsigned>(*options.action) + 1));
        } else if (!options.signIn) {
            SendTrayRequest(TrayRequest::Hello);
        }
        return 0;
    }

    int code = 1;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        {
            Tray tray(options);
            if (tray.Create()) {
                MSG message;
                while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                code = 0;
            }
        }
        CoUninitialize();
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return code;
}

}  // namespace reopener
