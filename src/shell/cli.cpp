#include "shell/cli.h"

#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>

#include "capture/capture.h"
#include "capture/window_enum.h"
#include "adapters/adapter.h"
#include "core/config.h"
#include "core/log.h"
#include "core/oplock.h"
#include "core/paths.h"
#include "core/snapshot.h"
#include "core/strutil.h"
#include "restore/layout.h"
#include "restore/orchestrator.h"
#include "restore/place_only.h"
#include "shell/confirm.h"
#include "shell/power.h"
#include "shell/preview.h"
#include "shell/report.h"
#include "shell/startup.h"
#include "shell/tray.h"
#include "vdesk/vdesk_controller.h"
#include "vdesk/vdesk_reader.h"

namespace reopener {

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

template <class... Args>
void Print(std::format_string<Args...> fmt, Args&&... args) {
    const std::string text = std::format(fmt, std::forward<Args>(args)...);
    std::fwrite(text.data(), 1, text.size(), stdout);
}

template <class... Args>
void PrintError(std::format_string<Args...> fmt, Args&&... args) {
    const std::string text = "reopener: " + std::format(fmt, std::forward<Args>(args)...) + "\n";
    std::fwrite(text.data(), 1, text.size(), stderr);
}

struct Options {
    std::wstring verb;
    std::optional<std::filesystem::path> file;
    bool verbose = false;
    bool all = false;
    bool placeOnly = false;
    bool dryRun = false;
    bool yes = false;  // restart, shutdown, signout: no confirm dialog
    std::string only;
    int timeoutSeconds = 0;  // 0: each app's default
    DesktopMethod desktopMethod = DesktopMethod::Auto;
    std::vector<std::wstring> rest;  // words after the command
};

std::optional<Options> ParseOptions(const std::vector<std::wstring>& args) {
    Options options;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& arg = args[i];
        if (arg == L"--file") {
            if (i + 1 >= args.size()) {
                PrintError("--file needs a path");
                return std::nullopt;
            }
            options.file = std::filesystem::path(args[++i]);
        } else if (arg == L"--verbose" || arg == L"-v") {
            options.verbose = true;
        } else if (arg == L"--all") {
            options.all = true;
        } else if (arg == L"--place-only") {
            options.placeOnly = true;
        } else if (arg == L"--dry-run") {
            options.dryRun = true;
        } else if (arg == L"--yes" || arg == L"-y") {
            options.yes = true;
        } else if (arg == L"--only") {
            if (i + 1 >= args.size()) {
                PrintError("--only needs some text to match");
                return std::nullopt;
            }
            options.only = ToUtf8(args[++i]);
        } else if (arg == L"--timeout") {
            const int seconds = i + 1 < args.size() ? _wtoi(args[i + 1].c_str()) : 0;
            if (seconds < 1 || seconds > 3600) {
                PrintError("--timeout needs a number of seconds from 1 to 3600");
                return std::nullopt;
            }
            options.timeoutSeconds = seconds;
            ++i;
        } else if (arg == L"--desktop-method") {
            const std::optional<DesktopMethod> method =
                i + 1 < args.size() ? ParseDesktopMethod(ToUtf8(args[i + 1])) : std::nullopt;
            if (!method) {
                PrintError("--desktop-method needs one of: auto, internal, keyboard, none");
                return std::nullopt;
            }
            options.desktopMethod = *method;
            ++i;
        } else if (options.verb.empty()) {
            options.verb = arg;
        } else if (options.verb == L"desktops" || options.verb == L"autostart") {
            options.rest.push_back(arg);
        } else {
            PrintError("unexpected argument '{}'", ToUtf8(arg));
            return std::nullopt;
        }
    }
    return options;
}

void PrintUsage() {
    Print("Reopener {}\n"
          "\n"
          "Usage: reopener <command> [options]\n"
          "\n"
          "Commands:\n"
          "  save       Capture the current window layout\n"
          "  list       Show the saved layout\n"
          "  restore    Reopen the saved apps that are closed and put every window back where\n"
          "             the saved layout says it was. Ctrl+C stops it.\n"
          "  restart    Save the layout, restart Windows, and reopen everything at sign-in.\n"
          "             Asks first in a dialog, which --yes skips.\n"
          "  shutdown   The same, shutting down; everything reopens at the next start\n"
          "  signout    The same, signing out\n"
          "  status     Show whether a layout is waiting to be reopened, and related settings\n"
          "  autostart  'autostart on' starts Reopener at every sign-in, 'autostart off' stops\n"
          "             that. Not needed for restart, shutdown and signout.\n"
          "  windows    Debug: show every visible top-level window and whether it is kept\n"
          "  desktops   Debug: show virtual desktops and the method used to change them; also\n"
          "             'desktops move <title> <n>', 'switch <n>', 'create', 'remove <n>'\n"
          "\n"
          "Options:\n"
          "  --file <path>   Use this snapshot file instead of the default\n"
          "  --verbose, -v   list: also show how each app would be relaunched\n"
          "  --place-only    restore: start nothing, only move windows that are already open\n"
          "  --dry-run       restore, restart, shutdown, signout: show what would happen and\n"
          "                  change nothing\n"
          "  --yes, -y       restart, shutdown, signout: do not ask first\n"
          "  --only <text>   restore: only windows whose title or app name contains <text>\n"
          "  --timeout <s>   restore: seconds to wait for a started app's first window\n"
          "                  (default 30)\n"
          "  --desktop-method <auto|internal|keyboard|none>\n"
          "                  restore, desktops: how virtual desktops are changed (default auto)\n"
          "  --all           windows: include invisible windows\n"
          "  --version       Print the version\n"
          "\n"
          "reopenerw.exe, next to this program, is the tray icon. Settings are in\n"
          "config.json in the data folder; the tray menu opens it.\n",
          REOPENER_VERSION);
}

const char* ShortState(const WindowRecord& w) {
    switch (w.show) {
        case ShowState::Minimized: return w.restoreToMaximized ? "min>max" : "min";
        case ShowState::Maximized: return "max";
        case ShowState::Normal: return w.snapRect ? "snapped" : "normal";
    }
    return "?";
}

int CommandSave(const Options& options) {
    OperationLock lock;
    if (!lock.Held()) {
        PrintError("another save or restore is already running");
        return kExitFailure;
    }

    const std::filesystem::path path = options.file.value_or(SnapshotPath());
    const Snapshot snapshot = CaptureSnapshot();

    std::string error;
    if (!SaveSnapshot(path, snapshot, &error)) {
        PrintError("{}", error);
        log::Error("save failed: {}", error);
        return kExitFailure;
    }

    Print("Saved {} windows from {} apps across {} desktop(s) to {}\n", snapshot.WindowCount(),
          snapshot.apps.size(), snapshot.desktops.size(), ToUtf8(path.wstring()));
    return kExitOk;
}

int CommandList(const Options& options) {
    const std::filesystem::path path = options.file.value_or(SnapshotPath());
    std::string error;
    const std::optional<Snapshot> loaded = LoadSnapshot(path, &error);
    if (!loaded) {
        PrintError("{} ({})", error, ToUtf8(path.wstring()));
        return kExitFailure;
    }
    const Snapshot& s = *loaded;

    Print("Captured {}  Windows build {}  pending: {}\n\n", s.capturedAt, s.windowsBuild,
          s.pending ? "yes" : "no");

    Print("Monitors\n");
    for (size_t i = 0; i < s.monitors.size(); ++i) {
        const MonitorRecord& m = s.monitors[i];
        Print("  {}  {}x{} at ({},{})  {}%{}{}\n", i, m.bounds.Width(), m.bounds.Height(),
              m.bounds.left, m.bounds.top, m.dpi * 100 / 96, m.primary ? "  primary" : "",
              m.name.empty() ? std::string() : "  " + m.name);
    }

    Print("\nDesktops\n");
    for (const DesktopRecord& d : s.desktops) {
        Print("  {}{}{}\n", d.index + 1, d.name.empty() ? std::string() : "  " + d.name,
              d.index == s.currentDesktop ? "  (current)" : "");
    }

    struct Row {
        const AppRecord* app;
        const WindowRecord* window;
    };
    std::vector<Row> rows;
    for (const AppRecord& app : s.apps) {
        for (const WindowRecord& w : app.windows) rows.push_back(Row{&app, &w});
    }
    std::sort(rows.begin(), rows.end(),
              [](const Row& a, const Row& b) { return a.window->z < b.window->z; });

    Print("\nWindows ({} in {} apps, front to back)\n", rows.size(), s.apps.size());
    Print("  {:>2}  {:>4}  {:<7}  {:>13}  {:>9}  {:<22}  {}\n", "#", "Desk", "State", "Position",
          "Size", "App", "Title");
    for (const Row& row : rows) {
        const WindowRecord& w = *row.window;
        const Rect r = w.snapRect.value_or(w.normalRect);
        const std::string app = Clip(AppLabel(*row.app), 22);
        Print("  {:>2}  {:>4}  {:<7}  {:>13}  {:>9}  {:<22}  {}{}{}\n", w.z, DesktopLabel(w.desktop),
              ShortState(w), std::format("{},{}", r.left, r.top),
              std::format("{}x{}", r.Width(), r.Height()), app, Clip(w.title, 60),
              row.app->elevated ? "  [elevated]" : "", w.foreground ? "  [active]" : "");
    }

    if (options.verbose) {
        Print("\nApps\n");
        for (const AppRecord& app : s.apps) {
            Print("  {}\n", app.exe.empty() ? "(executable unknown)" : app.exe);
            if (!app.aumid.empty()) Print("    app id:   {}\n", app.aumid);
            if (!app.launch.known) {
                Print("    args:     (could not be read)\n");
            } else {
                std::string joined;
                for (const std::string& arg : app.launch.args) {
                    if (!joined.empty()) joined += ' ';
                    joined += arg.find(' ') == std::string::npos ? arg : '"' + arg + '"';
                }
                Print("    args:     {}\n", joined.empty() ? "(none)" : joined);
                if (app.launch.droppedArgs > 0) {
                    Print("    removed:  {} secret-looking argument(s)\n", app.launch.droppedArgs);
                }
            }
            if (!app.launch.cwd.empty()) Print("    cwd:      {}\n", app.launch.cwd);
            Print("    windows:  {}{}\n", app.windows.size(), app.elevated ? "  [elevated]" : "");
        }
    }
    return kExitOk;
}

std::atomic<bool> g_cancel{false};

BOOL WINAPI OnConsoleControl(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) return FALSE;
    g_cancel.store(true);
    return TRUE;
}

int CommandRestore(const Options& options) {
    const std::filesystem::path path = options.file.value_or(SnapshotPath());
    std::string error;
    const std::optional<Snapshot> saved = LoadSnapshot(path, &error);
    if (!saved) {
        PrintError("{} ({})", error, ToUtf8(path.wstring()));
        return kExitFailure;
    }

    OperationLock lock;
    if (!lock.Held()) {
        PrintError("another save or restore is already running");
        return kExitFailure;
    }

    // Without --place-only, apps that are not open are started first.
    RestoreReport full;
    if (options.placeOnly) {
        PlaceOptions placeOptions;
        placeOptions.dryRun = options.dryRun;
        placeOptions.only = options.only;
        placeOptions.desktopMethod = options.desktopMethod;
        full.place = RestorePlaceOnly(*saved, placeOptions);
    } else {
        RestoreOptions restoreOptions;
        restoreOptions.dryRun = options.dryRun;
        restoreOptions.only = options.only;
        restoreOptions.desktopMethod = options.desktopMethod;
        restoreOptions.appearTimeoutMs = options.timeoutSeconds * 1000;
        restoreOptions.cancel = &g_cancel;
        restoreOptions.progress = [](const std::string& line) {
            Print("{}\n", line);
            std::fflush(stdout);
        };
        SetConsoleCtrlHandler(OnConsoleControl, TRUE);
        full = RestoreAll(*saved, restoreOptions);
        SetConsoleCtrlHandler(OnConsoleControl, FALSE);

        if (full.cancelled) {
            Print("Cancelled. {} app(s) had been started; windows were left where they are.\n",
                  full.Count(LaunchStatus::Launched));
            return kExitFailure;
        }
        if (full.Count(LaunchStatus::Launched) > 0) Print("\n");
    }
    ReportStyle style;
    style.dryRun = options.dryRun;
    style.only = options.only;
    Print("{}", FormatRestoreReport(*saved, full, style));
    return RestoreFailed(full, options.dryRun) ? kExitFailure : kExitOk;
}

// A command run inside a packaged app works on that app's private copy of the data folder.
void WarnIfRedirected(const Options& options) {
    const std::string package = RedirectingPackage();
    if (package.empty() || options.file) return;
    PrintError("note: this terminal runs inside a packaged app ({}), so Windows gives Reopener "
               "a private copy of its data folder here. What this command reads and saves is not "
               "what the tray and the sign-in restore use. Run it from a terminal outside the app.",
               package);
}

// restart, shutdown, signout: save the layout, mark it for reopening, and ask Windows to go.
int CommandExit(const Options& options, PowerAction action) {
    if (options.file) {
        PrintError("--file cannot be used here: the sign-in after this reads the default snapshot");
        return kExitUsage;
    }
    // Saved from inside a packaged app, the layout and the sign-in entry would land in that
    // app's private copies, and nothing would reopen. The tray runs outside, so it does this.
    if (const std::string package = RedirectingPackage(); !package.empty() && !options.dryRun) {
        if (SendTrayRequest(static_cast<TrayRequest>(static_cast<unsigned>(action) + 1))) {
            Print("This terminal runs inside a packaged app ({}), where Reopener's files would go "
                  "to a private copy. Handed to the tray instead: its dialog asks before anything "
                  "happens.\n",
                  package);
            return kExitOk;
        }
        PrintError("this terminal runs inside a packaged app ({}), where Reopener's files and "
                   "sign-in entry would go to a private copy, so nothing would reopen. Start the "
                   "tray (reopenerw.exe) from Explorer or the Start menu and use its menu, or run "
                   "this from a terminal outside the app.",
                   package);
        return kExitFailure;
    }

    // What would come back, as the restore at the next sign-in would see it.
    const auto preview = [] {
        const Snapshot now = CaptureSnapshot(/*quiet=*/true);
        return PreviewExit(now, SystemProbe(), *ActiveConfig(), FriendlyAppName);
    };

    if (options.dryRun) {
        const ExitPreview what = preview();
        Print("{}\n{}\n\n", PreviewHeadline(what), PreviewBody(what));
        Print("Would save the layout, mark it to be reopened, and {}.\n", PowerActionName(action));
        Print("Nothing was saved and Windows was not asked to do anything.\n");
        return kExitOk;
    }
    if (!options.yes && !ConfirmExit(nullptr, action, preview())) {
        Print("Cancelled. Nothing was saved.\n");
        return kExitFailure;
    }

    std::string error;
    const std::optional<Snapshot> snapshot = SaveForExit(&error);
    if (!snapshot) {
        PrintError("{}", error);
        log::Error("save before {} failed: {}", PowerActionName(action), error);
        return kExitFailure;
    }

    EndSessionWatcher watcher;
    const PowerResult asked = RequestExit(action);
    if (!asked.ok) {
        PrintError("Windows refused to {}: {}", PowerActionName(action), asked.error);
        log::Error("{} refused: {}", PowerActionName(action), asked.error);
        DisarmExit();
        return kExitFailure;
    }
    Print("Saved {} windows from {} apps. They will be reopened at the next sign-in.\n",
          snapshot->WindowCount(), snapshot->apps.size());
    std::fflush(stdout);
    log::Info("{}: saved {} windows, marked for reopening", PowerActionName(action),
              snapshot->WindowCount());

    const ExitMode mode = CurrentExitMode();
    if (mode == ExitMode::Simulated) {
        Print("Simulated: Windows was not asked to {}.\n", PowerActionName(action));
        return kExitOk;
    }
    if (!watcher.Ready()) return kExitOk;  // cannot learn the outcome; the mark stays

    // Either the session ends, taking this process with it, or it does not: an app refused,
    // or the user chose Cancel. In that case nothing must be reopened later.
    switch (watcher.Wait(10 * 60 * 1000)) {
        case ExitOutcome::Ending:
            log::Info("the session is ending");
            return kExitOk;
        case ExitOutcome::Cancelled:
            DisarmExit();
            log::Warn("the {} was cancelled; the mark is cleared", PowerActionName(action));
            Print("Windows did not {}: it was cancelled. Nothing will be reopened.\n",
                  PowerActionName(action));
            return kExitFailure;
        case ExitOutcome::TimedOut:
            DisarmExit();
            log::Warn("nothing heard from Windows about the {}; the mark is cleared",
                      PowerActionName(action));
            Print("Windows did not {} within ten minutes. Nothing will be reopened.\n",
                  PowerActionName(action));
            return kExitFailure;
    }
    return kExitOk;
}

int CommandAutostart(const Options& options) {
    const std::wstring action = options.rest.empty() ? L"status" : options.rest[0];
    std::string error;
    if (action == L"on" || action == L"off") {
        if (!SetAutostart(action == L"on", &error)) {
            PrintError("{}", error);
            return kExitFailure;
        }
    } else if (action != L"status") {
        PrintError("usage: autostart on | off | status");
        return kExitUsage;
    }
    Print("Autostart is {}.\n", IsAutostartOn() ? "on: Reopener starts at every sign-in"
                                                : "off");
    return kExitOk;
}

int CommandStatus(const Options&) {
    const std::filesystem::path path = SnapshotPath();
    std::string error;
    const std::optional<Snapshot> saved = LoadSnapshot(path, &error);
    if (!saved) {
        Print("Saved layout:   none ({})\n", error);
    } else {
        Print("Saved layout:   {} windows from {} apps, saved {}\n", saved->WindowCount(),
              saved->apps.size(), saved->capturedAt);
    }

    const bool autostart = IsAutostartOn();
    const bool armed = IsArmedOnce();
    const SignInDecision decision =
        saved ? DecideSignIn(*saved, CurrentLogonIdentity()) : SignInDecision::NotPending;
    if (decision == SignInDecision::NotPending) {
        Print("At next sign-in: nothing will be reopened\n");
    } else if (!autostart && !armed) {
        Print("At next sign-in: nothing will be reopened. The layout is marked for it, but "
              "nothing is set to run at sign-in.\n");
    } else {
        Print("At next sign-in: the saved layout will be reopened{}\n",
              decision == SignInDecision::Restore ? " (it was saved in an earlier sign-in)" : "");
    }
    Print("Runs at sign-in: {}\n", autostart ? "always (autostart is on)"
                                   : armed   ? "once, at the next sign-in"
                                             : "no");
    Print("Tray icon:       {}\n", FindTray() ? "running" : "not running");
    Print("Data folder:     {}\n", ToUtf8(DataDir().wstring()));
    if (const std::string package = RedirectingPackage(); !package.empty()) {
        Print("                 (seen through a private copy: this terminal runs inside the "
              "packaged app {}. The tray and the sign-in restore see the real folder, so the "
              "lines above may not match what they see.)\n",
              package);
    }
    if (CurrentExitMode() != ExitMode::Real) {
        Print("Test mode:       restart, shutdown and signout are simulated "
              "(REOPENER_SIMULATE_EXIT is set)\n");
    }

    std::error_code ec;
    if (std::filesystem::exists(LastRestorePath(), ec)) {
        Print("Last sign-in restore: see {}\n", ToUtf8(LastRestorePath().wstring()));
    }

    if (WindowsRestartsApps()) {
        Print("Note: Windows is set to restart apps at sign-in (Settings > Accounts > Sign-in "
              "options). Both will reopen apps; Reopener waits a little longer and places "
              "whatever Windows has already opened.\n");
    }
    if (ExplorerReopensFolders()) {
        Print("Note: File Explorer is set to restore folder windows at sign-in. Reopener waits "
              "a little longer and places the windows Explorer has already opened.\n");
    }
    return kExitOk;
}

int CommandWindows(const Options& options) {
    VirtualDesktopReader desktops;
    const std::vector<LiveWindow> windows = EnumerateTopLevelWindows(desktops);

    int kept = 0;
    Print("{:<24}  {:>6}  {:>4}  {:<34}  {}\n", "Verdict", "PID", "Desk", "Class", "Title");
    for (const LiveWindow& w : windows) {
        if (!w.facts.visible && !options.all) continue;
        if (w.reject == Reject::None) ++kept;
        const int desktop = w.desktop ? desktops.IndexOf(*w.desktop) : -1;
        Print("{:<24}  {:>6}  {:>4}  {:<34}  {}\n", RejectName(w.reject), w.pid,
              w.desktop ? DesktopLabel(desktop) : std::string("-"),
              ToUtf8(Truncate(w.facts.cls, 34)), ToUtf8(Truncate(w.facts.title, 60)));
    }
    Print("\n{} kept of {} top-level windows\n", kept, windows.size());
    return kExitOk;
}

// Debug surface for the virtual desktop controller:
//   desktops                      show the method in use and the desktop list
//   desktops move <title> <n>     move the first window whose title contains <title>
//   desktops switch <n>
//   desktops create
//   desktops remove <n>
int CommandDesktops(const Options& options) {
    VirtualDesktopController controller(options.desktopMethod);
    const std::vector<GUID> ids = controller.Desktops();
    const std::optional<GUID> current = controller.Current();

    const auto desktopArg = [&](size_t position) -> std::optional<GUID> {
        if (position >= options.rest.size()) return std::nullopt;
        const int n = _wtoi(options.rest[position].c_str());
        if (n < 1 || n > static_cast<int>(ids.size())) return std::nullopt;
        return ids[static_cast<size_t>(n - 1)];
    };

    if (options.rest.empty()) {
        Print("Method: {}{}\n", DesktopMethodName(controller.Method()),
              controller.Note().empty() ? std::string() : "  (" + controller.Note() + ")");
        const DesktopState state = ReadDesktopState();
        for (size_t i = 0; i < ids.size(); ++i) {
            std::string name;
            for (const DesktopInfo& d : state.desktops) {
                if (IsEqualGUID(d.id, ids[i])) name = ToUtf8(d.name);
            }
            Print("  {}  {}{}{}\n", i + 1, ToUtf8(GuidToString(ids[i])),
                  name.empty() ? std::string() : "  " + name,
                  current && IsEqualGUID(*current, ids[i]) ? "  (current)" : "");
        }
        return kExitOk;
    }

    const std::wstring& action = options.rest[0];
    std::string error;
    if (action == L"move") {
        const std::optional<GUID> target = desktopArg(2);
        if (!target) {
            PrintError("usage: desktops move <title text> <desktop number>");
            return kExitUsage;
        }
        const std::string needle = ToLowerAscii(ToUtf8(options.rest[1]));
        VirtualDesktopReader reader;
        for (const LiveWindow& w : EnumerateTopLevelWindows(reader)) {
            if (w.reject != Reject::None) continue;
            if (ToLowerAscii(ToUtf8(w.facts.title)).find(needle) == std::string::npos) continue;
            if (!controller.MoveWindow(w.hwnd, *target, &error)) {
                PrintError("{}", error);
                return kExitFailure;
            }
            Print("Moved '{}'\n", ToUtf8(w.facts.title));
            return kExitOk;
        }
        PrintError("no window title contains '{}'", ToUtf8(options.rest[1]));
        return kExitFailure;
    }
    if (action == L"switch") {
        const std::optional<GUID> target = desktopArg(1);
        if (!target) {
            PrintError("usage: desktops switch <desktop number>");
            return kExitUsage;
        }
        if (!controller.SwitchTo(*target, &error)) {
            PrintError("{}", error);
            return kExitFailure;
        }
        return kExitOk;
    }
    if (action == L"create") {
        const std::optional<GUID> created = controller.CreateDesktop(&error);
        if (!created) {
            PrintError("{}", error);
            return kExitFailure;
        }
        Print("Created {}\n", ToUtf8(GuidToString(*created)));
        return kExitOk;
    }
    if (action == L"remove") {
        const std::optional<GUID> target = desktopArg(1);
        if (!target) {
            PrintError("usage: desktops remove <desktop number>");
            return kExitUsage;
        }
        if (!controller.RemoveDesktop(*target, &error)) {
            PrintError("{}", error);
            return kExitFailure;
        }
        return kExitOk;
    }
    PrintError("unknown desktops action '{}'", ToUtf8(action));
    return kExitUsage;
}

}  // namespace

int RunCli(const std::vector<std::wstring>& args) {
    if (args.empty() || args[0] == L"--help" || args[0] == L"-h" || args[0] == L"help") {
        PrintUsage();
        return args.empty() ? kExitUsage : kExitOk;
    }
    if (args[0] == L"--version") {
        Print("reopener {}\n", REOPENER_VERSION);
        return kExitOk;
    }

    const std::optional<Options> options = ParseOptions(args);
    if (!options) return kExitUsage;

    log::Init(LogDir());
    for (const std::string& problem : ReloadConfig()) PrintError("config.json: {}", problem);

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) {
        PrintError("could not initialise COM (0x{:08x})", static_cast<unsigned>(com));
        return kExitFailure;
    }

    const std::wstring& verb = options->verb;
    if (verb == L"save" || verb == L"list" || verb == L"restore" || verb == L"autostart") {
        WarnIfRedirected(*options);
    }

    int exitCode = kExitUsage;
    if (options->verb == L"save") {
        exitCode = CommandSave(*options);
    } else if (options->verb == L"list") {
        exitCode = CommandList(*options);
    } else if (options->verb == L"restore") {
        exitCode = CommandRestore(*options);
    } else if (options->verb == L"restart") {
        exitCode = CommandExit(*options, PowerAction::Restart);
    } else if (options->verb == L"shutdown") {
        exitCode = CommandExit(*options, PowerAction::Shutdown);
    } else if (options->verb == L"signout") {
        exitCode = CommandExit(*options, PowerAction::SignOut);
    } else if (options->verb == L"autostart") {
        exitCode = CommandAutostart(*options);
    } else if (options->verb == L"status") {
        exitCode = CommandStatus(*options);
    } else if (options->verb == L"windows") {
        exitCode = CommandWindows(*options);
    } else if (options->verb == L"desktops") {
        exitCode = CommandDesktops(*options);
    } else {
        PrintError("unknown command '{}'. Run 'reopener --help'.", ToUtf8(options->verb));
    }

    CoUninitialize();
    return exitCode;
}

}  // namespace reopener
