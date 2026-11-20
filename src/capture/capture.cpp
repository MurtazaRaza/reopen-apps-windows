#include "capture/capture.h"

#include <windows.h>

#include <map>
#include <string>

#include "adapters/adapter.h"
#include "capture/logon.h"
#include "capture/monitors.h"
#include "capture/process_info.h"
#include "capture/window_enum.h"
#include "core/cmdline.h"
#include "core/config.h"
#include "core/log.h"
#include "core/strutil.h"
#include "vdesk/vdesk_reader.h"

namespace reopener {

namespace {

Rect ToRect(const RECT& r) { return Rect{r.left, r.top, r.right, r.bottom}; }

int MonitorIndex(const std::vector<MonitorInfo>& monitors, HMONITOR handle) {
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].handle == handle) return static_cast<int>(i);
    }
    return monitors.empty() ? -1 : 0;
}

// GetWindowPlacement reports the restored rectangle in workspace coordinates, which are
// shifted from screen coordinates by however far the work area is inset on that monitor
// (a taskbar docked on the top or left edge).
Rect WorkspaceToScreen(const Rect& r, const MonitorInfo& monitor) {
    const int dx = monitor.work.left - monitor.bounds.left;
    const int dy = monitor.work.top - monitor.bounds.top;
    return Rect{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

WindowRecord MakeWindowRecord(const LiveWindow& live, const std::vector<MonitorInfo>& monitors,
                              const VirtualDesktopReader& desktops, HWND foreground, int z,
                              const std::wstring& aumid) {
    WindowRecord rec;
    rec.aumid = ToUtf8(aumid);
    rec.title = ToUtf8(live.facts.title);
    rec.cls = ToUtf8(live.facts.cls);
    rec.hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(live.hwnd));
    rec.z = z;
    rec.foreground = live.hwnd == foreground;
    rec.normalRect = ToRect(live.placement.rcNormalPosition);
    rec.monitor = MonitorIndex(monitors, live.monitor);

    if (live.facts.minimized) {
        rec.show = ShowState::Minimized;
        rec.restoreToMaximized = (live.placement.flags & WPF_RESTORETOMAXIMIZED) != 0;
    } else if (IsZoomed(live.hwnd)) {
        rec.show = ShowState::Maximized;
    } else {
        rec.show = ShowState::Normal;
        const Rect actual = ToRect(live.rect);
        if (rec.monitor >= 0) {
            const Rect expected =
                WorkspaceToScreen(rec.normalRect, monitors[static_cast<size_t>(rec.monitor)]);
            if (actual != expected) rec.snapRect = actual;
        }
    }

    if (live.desktop) {
        rec.desktopGuid = ToUtf8(GuidToString(*live.desktop));
        rec.desktop = desktops.IndexOf(*live.desktop);
    }
    return rec;
}

AppRecord MakeAppRecord(const ProcessInfo& process, const std::wstring& windowAumid,
                        const Config& config) {
    AppRecord app;
    app.pid = process.pid;
    app.exe = ToUtf8(process.exePath);
    app.elevated = process.elevated;
    app.aumid = ToUtf8(!windowAumid.empty() ? windowAumid : process.packageAumid);
    app.launch.cwd = ToUtf8(process.cwd);

    if (process.haveCommandLine) {
        const std::vector<std::wstring> argv = SplitCommandLine(process.commandLine);
        std::vector<std::string> args;
        for (size_t i = 1; i < argv.size(); ++i) args.push_back(ToUtf8(argv[i]));
        SanitizedArgs sanitized = SanitizeArgs(args, config.denyArgs);
        app.launch.known = true;
        app.launch.args = std::move(sanitized.kept);
        app.launch.droppedArgs = sanitized.dropped;
    }
    return app;
}

}  // namespace

Snapshot CaptureSnapshot(bool quiet) {
    Snapshot snapshot;
    snapshot.capturedAt = NowIso8601Utc();
    snapshot.windowsBuild = WindowsBuildNumber();

    const LogonIdentity logon = CurrentLogonIdentity();
    snapshot.logonSession = LogonSession{logon.id, logon.time};

    const std::vector<MonitorInfo> monitors = EnumerateMonitors();
    for (const MonitorInfo& m : monitors) {
        MonitorRecord rec;
        rec.id = ToUtf8(m.id);
        rec.device = ToUtf8(m.device);
        rec.name = ToUtf8(m.name);
        rec.primary = m.primary;
        rec.bounds = ToRect(m.bounds);
        rec.work = ToRect(m.work);
        rec.dpi = static_cast<int>(m.dpi);
        snapshot.monitors.push_back(std::move(rec));
    }

    const std::shared_ptr<const Config> config = ActiveConfig();
    VirtualDesktopReader desktops;
    const HWND foreground = GetForegroundWindow();
    const std::vector<LiveWindow> all = EnumerateTopLevelWindows(desktops);

    // If the registry did not say which desktop is current, any uncloaked kept window tells us.
    for (const LiveWindow& w : all) {
        if (w.reject == Reject::None && w.desktop && !w.facts.cloakedByShell) {
            desktops.SetCurrentDesktopIfUnknown(*w.desktop);
            break;
        }
    }

    for (size_t i = 0; i < desktops.Desktops().size(); ++i) {
        const DesktopInfo& d = desktops.Desktops()[i];
        snapshot.desktops.push_back(
            DesktopRecord{ToUtf8(GuidToString(d.id)), static_cast<int>(i), ToUtf8(d.name)});
    }
    if (const auto current = desktops.CurrentDesktop()) {
        snapshot.currentDesktop = desktops.IndexOf(*current);
    }

    // One app record per process. Store-app frames all live in ApplicationFrameHost.exe, so
    // those are keyed by app user model ID instead.
    std::map<std::wstring, size_t> appIndexByKey;
    int z = 0;
    int skipped = 0;
    for (const LiveWindow& live : all) {
        if (live.reject != Reject::None) {
            if (live.facts.visible) ++skipped;
            continue;
        }

        const std::wstring windowAumid = WindowAumid(live.hwnd);
        const bool frameHost = live.facts.cls == L"ApplicationFrameWindow";
        const std::wstring key = (frameHost && !windowAumid.empty())
                                     ? L"aumid:" + windowAumid
                                     : L"pid:" + std::to_wstring(live.pid);

        auto it = appIndexByKey.find(key);
        if (it == appIndexByKey.end()) {
            const ProcessInfo process = QueryProcess(live.pid);
            snapshot.apps.push_back(MakeAppRecord(process, windowAumid, *config));
            it = appIndexByKey.emplace(key, snapshot.apps.size() - 1).first;
        }
        snapshot.apps[it->second].windows.push_back(
            MakeWindowRecord(live, monitors, desktops, foreground, z++, windowAumid));
    }

    // Apps the settings exclude are not kept at all, so they are never started or moved.
    const size_t before = snapshot.apps.size();
    std::erase_if(snapshot.apps, [&config](const AppRecord& app) {
        const AppRule* rule = FindRule(*config, app);
        return rule && rule->exclude;
    });
    const size_t excluded = before - snapshot.apps.size();

    // Each app's adapter adds what it needs to tell that app's windows apart and to reopen
    // them, and removes what must not be kept.
    for (AppRecord& app : snapshot.apps) {
        const AppAdapter& adapter = AdapterFor(app);
        app.adapter = adapter.Name();
        adapter.Capture(app);
    }

    if (!quiet) {
        log::Info("captured {} windows in {} apps on {} desktops, {} monitors ({} visible "
                  "windows filtered out)",
                  snapshot.WindowCount(), snapshot.apps.size(), snapshot.desktops.size(),
                  snapshot.monitors.size(), skipped);
        if (excluded > 0) log::Info("{} app(s) left out by config.json", excluded);
    }
    return snapshot;
}

}  // namespace reopener
