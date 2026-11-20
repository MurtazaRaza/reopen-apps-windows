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
#include "core/log.h"
#include "core/paths.h"
#include "core/snapshot.h"
#include "core/strutil.h"
#include "restore/layout.h"
#include "restore/orchestrator.h"
#include "restore/place_only.h"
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
        } else if (options.verb == L"desktops") {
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
          "  windows    Debug: show every visible top-level window and whether it is kept\n"
          "  desktops   Debug: show virtual desktops and the method used to change them; also\n"
          "             'desktops move <title> <n>', 'switch <n>', 'create', 'remove <n>'\n"
          "\n"
          "Options:\n"
          "  --file <path>   Use this snapshot file instead of the default\n"
          "  --verbose, -v   list: also show how each app would be relaunched\n"
          "  --place-only    restore: start nothing, only move windows that are already open\n"
          "  --dry-run       restore: show what would happen and change nothing\n"
          "  --only <text>   restore: only windows whose title or app name contains <text>\n"
          "  --timeout <s>   restore: seconds to wait for a started app's first window\n"
          "                  (default 30)\n"
          "  --desktop-method <auto|internal|keyboard|none>\n"
          "                  restore, desktops: how virtual desktops are changed (default auto)\n"
          "  --all           windows: include invisible windows\n"
          "  --version       Print the version\n",
          REOPENER_VERSION);
}

// Keeps a second save or restore from running at the same time.
class OperationLock {
public:
    OperationLock() {
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\Reopener.Operation");
        if (mutex_) {
            const DWORD wait = WaitForSingleObject(mutex_, 0);
            held_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
    }
    ~OperationLock() {
        if (mutex_) {
            if (held_) ReleaseMutex(mutex_);
            CloseHandle(mutex_);
        }
    }
    OperationLock(const OperationLock&) = delete;
    OperationLock& operator=(const OperationLock&) = delete;
    bool Held() const { return held_; }

private:
    HANDLE mutex_ = nullptr;
    bool held_ = false;
};

std::string FileName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// What to call an app in a table: its program, or for a store app (whose window belongs to a
// shared host process) the package name out of its app ID.
std::string AppLabel(const AppRecord& app) {
    const std::string name = FileName(app.exe);
    if (!app.aumid.empty() && (name.empty() || ToLowerAscii(name) == "applicationframehost.exe")) {
        return app.aumid.substr(0, app.aumid.find('_'));
    }
    return name.empty() ? std::string("(unknown)") : name;
}

std::string Clip(const std::string& utf8, size_t maxChars) {
    return ToUtf8(Truncate(ToWide(utf8), maxChars));
}

std::string DesktopLabel(int index) {
    return index >= 0 ? std::to_string(index + 1) : std::string("?");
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

std::string DescribeTarget(const PlacementTarget& target,
                           const std::vector<MonitorRecord>& monitors) {
    switch (target.show) {
        case ShowState::Minimized: return target.restoreToMaximized ? "min>max" : "min";
        case ShowState::Maximized: return "max";
        case ShowState::Normal: break;
    }
    const Rect r = VisibleRect(target, monitors);
    return std::format("{},{} {}x{}{}", r.left, r.top, r.Width(), r.Height(),
                       target.snapRect ? " snapped" : "");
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
    const PlaceReport& report = full.place;

    if (report.outcomes.empty()) {
        Print("No saved windows{}.\n",
              options.only.empty() ? std::string() : " match '" + options.only + "'");
        return kExitOk;
    }

    Print("  {:<10}  {:>4}  {:<20}  {:<44}  {}\n", "Result", "Desk", "App", "Title", "Target");
    bool anyWrongDesktop = false;
    size_t desktopMoves = 0;
    for (const PlaceOutcome& o : report.outcomes) {
        const AppRecord& app = saved->apps[o.app];
        const WindowRecord& w = app.windows[o.window];

        std::string notes = DescribeTarget(o.target, report.monitors);
        if (o.adjusted) notes += "  [resized to fit this display]";
        if (o.desktopMoved) {
            notes += std::format("  [from desktop {}]", DesktopLabel(o.liveDesktop));
            ++desktopMoves;
        }
        if (o.wrongDesktop) {
            notes += std::format("  [stays on desktop {}]", DesktopLabel(o.liveDesktop));
            anyWrongDesktop = true;
        }
        if (!o.detail.empty()) notes += "  (" + o.detail + ")";

        Print("  {:<10}  {:>4}  {:<20}  {:<44}  {}\n", PlaceStatusName(o.status),
              DesktopLabel(o.targetDesktop >= 0 ? o.targetDesktop : w.desktop),
              Clip(AppLabel(app), 20), Clip(w.title, 44), notes);
    }

    Print("\n");
    if (options.dryRun) {
        if (full.Count(LaunchStatus::WouldLaunch) > 0) {
            Print("{} app(s) would be started, to open {} window(s):\n",
                  full.Count(LaunchStatus::WouldLaunch), report.Count(PlaceStatus::WouldLaunch));
            for (const AppOutcome& app : full.apps) {
                if (app.status == LaunchStatus::WouldLaunch) Print("  {}\n", app.command);
            }
        }
        Print("Dry run: {} would move, {} already in place, {} not open, {} skipped.\n",
              report.Count(PlaceStatus::WouldMove), report.Count(PlaceStatus::InPlace),
              report.Count(PlaceStatus::NotOpen), report.Count(PlaceStatus::Elevated));
        if (desktopMoves > 0) {
            Print("{} of them would change virtual desktop.\n", desktopMoves);
        }
        if (report.desktopsCreated > 0) {
            Print("{} virtual desktop(s) would be added.\n", report.desktopsCreated);
        }
        if (report.switchedToDesktop >= 0) {
            Print("The screen would switch to desktop {}.\n", report.switchedToDesktop + 1);
        }
    } else {
        if (full.Count(LaunchStatus::Launched) > 0) {
            Print("Started {} app(s).\n", full.Count(LaunchStatus::Launched));
        }
        if (report.desktopsCreated > 0) {
            Print("Added {} virtual desktop(s).\n", report.desktopsCreated);
        }
        if (desktopMoves > 0) {
            Print("{} window(s) changed virtual desktop.\n", desktopMoves);
        }
        if (report.switchedToDesktop >= 0) {
            Print("Switched to desktop {}.\n", report.switchedToDesktop + 1);
        }
        if (report.Count(PlaceStatus::Reopened) > 0) {
            Print("{} reopened, ", report.Count(PlaceStatus::Reopened));
        }
        Print("{} moved, {} already in place, {} not open, {} skipped, {} failed.{}{}\n",
              report.Count(PlaceStatus::Moved), report.Count(PlaceStatus::InPlace),
              report.Count(PlaceStatus::NotOpen), report.Count(PlaceStatus::Elevated),
              report.Count(PlaceStatus::Failed),
              report.zOrderRestored ? " Stacking order restored." : "",
              report.focusRestored ? " Focus restored." : "");
        if (report.focusFailed) {
            Print("Windows refused to give focus back to the window that had it.\n");
        }
    }
    if (!report.desktopError.empty()) Print("Virtual desktops: {}.\n", report.desktopError);
    if (anyWrongDesktop && report.desktopMethod != DesktopMethod::Internal) {
        Print("Some windows are on a different virtual desktop than saved and were left there: "
              "the {} method cannot move windows that are already open{}.\n",
              DesktopMethodName(report.desktopMethod),
              report.desktopNote.empty() ? std::string() : " (" + report.desktopNote + ")");
    }
    const bool failed = report.Count(PlaceStatus::Failed) > 0 ||
                        full.Count(LaunchStatus::Failed) > 0 ||
                        (!options.dryRun && !report.desktopError.empty());
    return failed ? kExitFailure : kExitOk;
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

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) {
        PrintError("could not initialise COM (0x{:08x})", static_cast<unsigned>(com));
        return kExitFailure;
    }

    int exitCode = kExitUsage;
    if (options->verb == L"save") {
        exitCode = CommandSave(*options);
    } else if (options->verb == L"list") {
        exitCode = CommandList(*options);
    } else if (options->verb == L"restore") {
        exitCode = CommandRestore(*options);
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
