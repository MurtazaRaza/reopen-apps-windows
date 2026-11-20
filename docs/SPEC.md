# Reopener — specification

A Windows 11 utility that brings back your open windows after a reboot: the same apps, on the
same virtual desktops, in the same positions, showing the same documents. It is the Windows
counterpart of the macOS "Reopen windows when logging back in" checkbox.

Status: draft v1, agreed scope. Implementation order is in [PLAN.md](PLAN.md).

## 1. Decisions already made

| Topic | Decision |
|---|---|
| Trigger | Manual. Nothing is saved unless you choose "Restart and reopen" or "Shut down and reopen". A normal Start-menu shutdown restores nothing. |
| Restore | Automatic and unprompted at the next sign-in, once, when a pending snapshot exists. |
| Language | C++20, Win32 and COM, MSVC (Visual Studio 2026), CMake. One native x64 exe, no runtime. |
| Deep restore (documents) | File Explorer, Chrome, Cursor, Unity and Unity Hub. Everything else gets generic relaunch and placement. |
| Target | This PC first: Windows 11 Home build 26200, one 2560x1600 display at 150%, two virtual desktops. |

## 2. Target machine

Surveyed on 2026-11-19. The design has to work here before anywhere else.

- Windows 11 Home 10.0.26200, Fast Startup on.
- One display, 2560x1600 at 150% scaling. Twinkle Tray is installed, so external monitors are
  likely at times; multi-monitor is in scope but tested second.
- Two virtual desktops.
- Windows' own "restart apps" setting and Explorer's "restore previous folder windows" are both
  off, so nothing else is competing to reopen windows.
- Apps with windows at survey time: Chrome, Claude, Cursor, Docker Desktop, File Explorer,
  SourceTree, Task Manager, Twinkle Tray, Unity (two editors), Unity Hub.
- Toolchain: MSVC 14.50 with VS-bundled CMake, Windows SDK 10.0.26100. No CMake, Ninja or vcpkg
  on PATH, so the build script has to locate them through `vswhere`.

## 3. User experience

### 3.1 Saving and shutting down

Three equivalent entry points:

1. Tray icon menu: **Restart and reopen**, **Shut down and reopen**, **Sign out and reopen**.
2. A global hotkey (configurable, off by default) that opens the confirm dialog.
3. Command line: `reopener restart`, `reopener shutdown`, `reopener signout`. These can be pinned
   to Start or the taskbar as shortcuts.

Each one opens a confirm dialog before anything happens:

```
Reopen 14 windows on 2 desktops when you sign back in?

  Will be reopened      Chrome (3), Cursor (2), Unity (2), File Explorer (4), ...
  Position only         Unity Hub, SourceTree, Docker Desktop
  Can't be reopened     Task Manager (runs as administrator)

                                   [ Restart ]  [ Cancel ]
```

On confirm the app captures the snapshot, marks it pending, and asks Windows to shut down the
normal way. It never forces apps closed: an app with unsaved work blocks shutdown exactly as it
does from the Start menu. If the shutdown is cancelled, the pending mark is cleared and a
notification says nothing will be reopened.

### 3.2 Restoring

At the next sign-in the app starts from its autostart entry. If a pending snapshot exists and it
was taken in a different logon session, the app restores it and clears the pending mark so it
can never run twice. While it works, the tray icon shows progress; at the end one notification
summarises the result ("12 of 14 windows reopened. Not reopened: ..."). There is no prompt.

Restore can be cancelled from the tray menu at any point. Windows already placed stay where
they are.

### 3.3 Other commands

| Command | Purpose |
|---|---|
| `reopener save` | Capture a snapshot without shutting down. |
| `reopener list` | Print the saved snapshot as a table. |
| `reopener restore` | Restore the saved snapshot now. |
| `reopener restore --place-only` | Only move windows that already exist; launch nothing. |
| `reopener restore --dry-run` | Print the restore plan and do nothing. |
| `reopener restore --only <text>` | Restore only windows whose title or app name contains the text. |
| `reopener restore --timeout <s>` | Seconds to wait for a started app's first window. |

`Ctrl+C` cancels a running `restore`: nothing more is started or waited for, and windows stay
where they are.

These exist mainly so every stage can be tested without rebooting. The tray menu also offers
**Save layout now** and **Restore saved layout**.

## 4. What gets captured

### 4.1 Which windows

The set Alt-Tab shows, across all virtual desktops:

- top-level, visible, with a title;
- unowned, or carrying `WS_EX_APPWINDOW`;
- not `WS_EX_TOOLWINDOW`;
- not shell surfaces (`Progman`, `Shell_TrayWnd`, and similar);
- DWM-cloaked windows are kept when the cloak is the shell's (a window on another virtual
  desktop) and dropped otherwise (a suspended store app with no real window).

Tray-only apps with no window are not captured. Most of them start themselves at sign-in.

### 4.2 Per window

| Field | Source |
|---|---|
| Title, window class | `GetWindowText`, `GetClassName` |
| Executable path | `QueryFullProcessImageName` |
| Command line, working directory | `NtQueryInformationProcess` and the process parameters block |
| App user model ID (packaged apps) | `SHGetPropertyStoreForWindow` |
| Show state and normal rectangle | `GetWindowPlacement` |
| Actual rectangle when snapped | `GetWindowRect`, stored when it differs from the normal rectangle |
| Monitor | stable display ID from `QueryDisplayConfig`, plus bounds, work area and DPI |
| Virtual desktop | `IVirtualDesktopManager::GetWindowDesktopId`, plus the desktop's index |
| Z-order | position in `EnumWindows` order |
| Foreground | whether it was the active window |
| Integrity | whether the process is elevated |

The process is per-monitor-v2 DPI aware, so all coordinates are physical pixels.

### 4.3 Environment

Monitor list (ID, bounds, work area, DPI, primary), virtual desktop list (GUID, index, name),
the current desktop, the logon session ID and time, the Windows build, and the capture time.

### 4.4 Snapshot file

`%LOCALAPPDATA%\Reopener\snapshot.json`, written to a temp file and swapped in atomically.

Rectangles are `[left, top, right, bottom]` in physical pixels. `normalRect` is in workspace
coordinates, exactly as `GetWindowPlacement` reports it; `snapRect` is in screen coordinates.
`hwnd` and `pid` are recorded for debugging and mean nothing after a reboot.

Shape, abbreviated:

```json
{
  "schema": 1,
  "capturedAt": "2026-11-19T21:04:11Z",
  "pending": true,
  "logonSession": { "id": "0x3e7a1", "time": "2026-11-19T08:12:40Z" },
  "windowsBuild": 26200,
  "monitors": [
    { "id": "...", "primary": true, "bounds": [0, 0, 2560, 1600], "work": [0, 0, 2560, 1528], "dpi": 144 }
  ],
  "desktops": [
    { "guid": "{...}", "index": 0, "name": "" },
    { "guid": "{...}", "index": 1, "name": "Unity" }
  ],
  "currentDesktop": 0,
  "apps": [
    {
      "adapter": "unity",
      "exe": "C:\\Program Files\\Unity\\Hub\\Editor\\6000.2.1f1\\Editor\\Unity.exe",
      "aumid": "",
      "launch": {
        "known": true,
        "args": ["-projectPath", "E:\\Projs\\Unity\\Example"],
        "droppedArgs": 4,
        "cwd": "E:\\Projs\\Unity\\Example"
      },
      "elevated": false,
      "pid": 57084,
      "adapterData": { "projectPath": "E:\\Projs\\Unity\\Example" },
      "windows": [
        {
          "title": "Example - SampleScene - Windows, Mac, Linux - Unity 6",
          "class": "UnityContainerWndClass",
          "show": "maximized",
          "restoreToMaximized": false,
          "normalRect": [120, 80, 2200, 1400],
          "snapRect": null,
          "monitor": 0,
          "desktop": 1,
          "desktopGuid": "{...}",
          "z": 3,
          "foreground": false,
          "hwnd": 1706796
        }
      ]
    }
  ]
}
```

## 5. How restore works

### 5.1 Sequence

1. Load the snapshot. Stop unless it is pending and from an earlier logon session (the
   `restore` command skips this check).
2. Map saved monitors onto the current ones (5.4).
3. Make sure enough virtual desktops exist (5.5).
4. Build a launch plan: one entry per app, produced by its adapter.
5. For each entry, skip the launch if the app is already running (it auto-started, or Windows
   restarted it); otherwise launch it. "Running" means at least one of its saved windows is
   open: an app that sits in the tray with no window is started, which makes it show its
   window, and an app with some windows open and others missing is not started again.
   Launches run in parallel with a small stagger.
6. Watch for new top-level windows. Match each to a saved window (5.2), move it to its
   desktop and apply its placement (5.3) at once, and apply it again after the settle period.
7. When every window is matched or has timed out, rebuild Z-order from back to front, switch to
   the saved current desktop, activate the saved foreground window, and show the summary.

### 5.2 Matching new windows to saved ones

A new window is a candidate for a saved app when it belongs to the launched process, one of its
descendants, any process with the same executable path (launchers that hand off to an
existing process make the launched PID useless), or any process with the same app user model
ID (the install folder of a packaged or self-updating app changes with its version).

Among candidates, score against each unmatched saved window:

1. same window class (required);
2. exact title match;
3. normalised title match (case, whitespace, trailing unsaved markers);
4. adapter-specific key, for example the folder name inside a Cursor title;
5. rectangle proximity, for apps that restore their own positions;
6. creation order.

Assignment is greedy by best score. Windows that match nothing are left alone.

### 5.3 Applying placement

- `SetWindowPlacement` with the saved show state and normal rectangle.
- For a maximised window, set the normal rectangle on the right monitor first, then maximise.
- For a snapped window, follow with `SetWindowPos` to the saved actual rectangle. This restores
  the look of a snap, not membership in a snap group.
- Minimised windows are restored minimised without activation.
- Many apps reposition themselves shortly after appearing (splash screen, then main window, then
  their own saved bounds). Placement is re-applied if the window drifts within a settle period
  (default 3 s, per-app override).

### 5.4 Monitor remapping

Match saved monitors to current ones by display ID, then by position and size. A window whose
monitor is gone goes to the primary monitor with its rectangle scaled proportionally and clamped
to the work area. A window is never left off-screen.

### 5.5 Virtual desktops

Reading which desktop a window is on uses the documented `IVirtualDesktopManager`. Moving another
process's window does not: the documented `MoveWindowToDesktop` only works on windows owned by
the calling process. So:

- **Primary path:** the undocumented shell interfaces (`IVirtualDesktopManagerInternal`,
  `IApplicationViewCollection`). Their interface IDs and method tables change between Windows
  builds, and the ID changes whenever the table does, so the module asks the shell for the IDs
  it has declarations for, isolated in one module. At startup it self-tests read-only: the
  shell must answer to a known ID, and the desktop list it returns must be self-consistent and
  match the registry. If either fails, the module disables itself.
- **Fallback:** switch to the target desktop with synthesised `Win+Ctrl+Arrow` before launching
  the apps that belong there, so their windows are created on it. Slower and visibly flickery,
  but uses only documented behaviour. It cannot move a window that is already open (measured in
  M3), so such a window stays where it is and the summary says so.
- **Last resort:** restore everything on the current desktop and say so in the summary.

Desktops persist across reboots on Windows 11, so creating them is rarely needed. When it is,
the primary path creates them; the fallback synthesises `Win+Ctrl+D`.

Windows pinned to all desktops are not handled in v1.

### 5.6 Timeouts

Each app has a window-appearance timeout: 30 s by default, 10 minutes for Unity. Once an app's
first window is there, the wait for its remaining windows ends 8 s after the latest one
arrived. A timed-out window is reported in the summary and logged. One slow app never holds up
the others, except with the keyboard fallback, where apps are started one desktop at a time.

## 6. Adapters

An adapter decides, per application, what extra state to capture, how to launch, and how to
match windows. The interface:

```cpp
struct IAppAdapter {
    virtual bool Claims(const ProcessInfo&) const = 0;
    virtual void Capture(const ProcessInfo&, std::span<WindowInfo>, AppRecord& out) = 0;
    virtual std::vector<LaunchStep> PlanLaunch(const AppRecord&) = 0;
    virtual int  MatchBonus(const WindowRecord& saved, const WindowInfo& live) const { return 0; }
    virtual Timeouts GetTimeouts() const { return {}; }
};
```

As built in M4 the interface has only `Claims`, `PlanLaunch` and `GetTimeouts`, all taking the
saved `AppRecord`. `Capture` and the match hook join it with the first dedicated adapter; the
match hook must be able to reject a pairing, not only add a bonus (two Unity editors on
different projects are the same program with the same window class).

### 6.1 Generic (everything without a dedicated adapter)

Relaunch with the saved executable, command line and working directory; packaged apps are
activated by app user model ID instead. Arguments on a secret denylist (token, password and
session switches) are dropped. Covers SourceTree, Docker Desktop, Claude and anything new.
Document restore is whatever the app does by itself when started that way.

- The app is started with the user's standard environment, as from the Start menu, not with a
  copy of Reopener's.
- A Squirrel-installed app (`...\app-1.2.3\App.exe`) is started through the launcher beside
  its version folders, so an update between save and restore does not bring back the old
  version.
- Docker Desktop's window belongs to a helper under `frontend\`; the entry point one folder up
  is started instead, with no arguments.
- An app running as administrator is not started. A program file that no longer exists is
  reported as a failure.
- Any open window of the same program and class counts as the saved window, whatever its
  title. Apps that run one process per document need a dedicated adapter to be told apart.

### 6.2 File Explorer

- **Capture:** enumerate `IShellWindows`; for each entry read the top-level window and the
  current folder as a parsing name, so virtual locations (This PC, Quick access) survive as well
  as paths. Entries sharing a top-level window are tabs of one window; record them in order and
  mark the active one.
- **Restore:** open one window per saved window at its active tab's folder, match it through
  `IShellWindows` registration, place it.
- **Tabs:** there is no documented way to open a folder as a tab in a given window. The known
  workaround is to send `Ctrl+T` to the window and navigate the new tab through its
  `IWebBrowser2`. This ships after the rest (see the plan); until then extra tabs are not
  reopened and the summary says so.
- If Explorer's own "restore previous folder windows" setting is on, the adapter launches nothing
  and only places windows.

### 6.3 Chrome

Tabs cannot be read from outside Chrome without an extension, so this adapter leans on Chrome's
own session restore.

- **Capture:** window titles and rectangles; the profiles in use, from Chrome's `Local State`.
- **Restore:** launch Chrome per profile with `--restore-last-session`, which reopens the
  previous windows and tabs regardless of the "on startup" setting. Chrome restores its own
  window bounds and virtual desktops; the adapter then matches windows by active-tab title and
  rectangle proximity and corrects any that are off.
- **Limits:** incognito windows never come back. Tabs come back as Chrome saved them at
  shutdown, which is the state at shutdown, not at capture (normally identical).

### 6.4 Cursor

Cursor is a VS Code fork and, by default, reopens all its windows with their folders and editor
tabs when started with no arguments.

- **Capture:** window titles and rectangles.
- **Restore:** read the window list Cursor wrote at shutdown
  (`%APPDATA%\Cursor\User\globalStorage\storage.json`). Launch Cursor once with no arguments and
  wait for that many windows. If Cursor's `window.restoreWindows` setting is not `all`, launch
  each saved folder explicitly with `--new-window <folder>` instead.
- **Matching:** the folder or workspace name inside the title.

### 6.5 Unity and Unity Hub

- **Capture:** for each `Unity.exe`, the editor executable (which pins the editor version) and
  the `-projectPath` argument. Everything else on the command line is dropped: Hub-launched
  editors carry session and access-token arguments that must not be stored or replayed.
- **Restore:** launch each editor directly with `-projectPath "<path>"`. Unity restores its own
  scene and editor layout. The main window is matched by class and project name in the title.
- **Timeout:** 10 minutes, since a project import can take that long. Startup dialogs (safe
  mode, version upgrade) are left for the user.
- **Unity Hub:** generic relaunch and placement. If the Hub was only in the tray at capture, it
  is not relaunched.

## 7. Shutdown and startup integration

- **Shutdown:** enable `SeShutdownPrivilege`, then `ExitWindowsEx` with the planned-shutdown
  reason and no force flag. "Shut down" uses the hybrid flag so Fast Startup behaves as it does
  from the Start menu.
- **Cancel detection:** the tray process receives `WM_ENDSESSION` with `FALSE` when a shutdown
  is abandoned, and clears the pending mark. As a second guard, restore refuses a snapshot whose
  logon session is the current one.
- **Fast Startup:** a hybrid shutdown still ends the user session, so apps close and the next
  sign-in is a new logon session. Boot time is not used for anything, because it does not reset.
- **Autostart:** `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` with `--autostart`.
  Toggled from the tray menu. If the startup delay Windows applies to Run entries proves
  annoying, switch to a logon-triggered scheduled task.
- **Windows' own restart-apps feature:** if it is on, some apps will already be running when
  restore begins. Step 5 of the sequence handles that; the app also warns once that the two
  features overlap.

## 8. Architecture

```
src/
  core/       snapshot model, JSON, config, logging, geometry
  capture/    window enumeration, process info, monitors
  vdesk/      virtual desktops: documented reader, per-build internal mover, fallback
  restore/    launch planner, launcher, window watcher, matcher, placer, orchestrator
  adapters/   generic, explorer, chrome, cursor, unity
  shell/      CLI verbs, tray icon, confirm dialog, notifications, autostart, power
  main.cpp
tests/        unit tests for pure logic
third_party/  nlohmann/json, doctest (single headers, vendored)
```

- One process, single instance (named mutex). CLI verbs run in their own short-lived process and
  take a second mutex so two captures or restores never overlap.
- Manifest: `asInvoker`, per-monitor-v2 DPI aware, common controls v6.
- Static CRT, no installer. Copy the exe anywhere and run it.
- Files under `%LOCALAPPDATA%\Reopener\`: `snapshot.json`, `config.json`, `logs\` (rotating).
- `config.json` holds the hotkey, autostart flag, per-app rules (exclude, timeout, settle
  period, custom launch command) and the argument denylist.

## 9. Not in v1

- Unsaved document contents. Apps prompt to save at shutdown as usual.
- Apps running as administrator. A normal process cannot move their windows, and relaunching
  them means a UAC prompt at every sign-in. They are listed in the confirm dialog and summary.
- Tray-only and background apps.
- State inside an app beyond what it restores itself (scroll position, selection, undo history).
- Snap groups, and windows pinned to all desktops.
- Incognito windows, terminal sessions and their running commands.
- Intercepting the Start menu's own Restart and Shut down.
- Other PCs, other Windows versions, multiple users, an installer, auto-update.

## 10. Privacy

The snapshot holds window titles, file paths and command lines. It stays in the user profile and
the app makes no network connections. Dedicated adapters keep only the arguments they need; the
generic adapter drops arguments on the secret denylist.

## 11. Acceptance test (this PC)

Set up: Chrome with three windows split across both desktops, two Cursor windows on different
folders, two Unity editors on different projects, Unity Hub, four Explorer windows (one
maximised, one snapped left, one minimised, one on desktop 2), SourceTree, Docker Desktop, Task
Manager.

Choose **Restart and reopen**, sign in, touch nothing. Pass when:

1. Every window except Task Manager reappears with no prompt from Reopener.
2. Each is on its original virtual desktop, in its original show state, within 8 px of its
   original rectangle.
3. Explorer windows show the same folders; Cursor windows the same folders; Unity editors the
   same projects; Chrome windows the same tabs.
4. No app is running twice.
5. The summary names Task Manager as not reopened, and nothing else.
6. Everything except Unity is in place within 60 s of the desktop appearing.
7. Signing out and in again afterwards restores nothing.

Then repeat with **Shut down and reopen** (Fast Startup path), and once more cancelling the
shutdown at the "apps are preventing shutdown" screen: the next sign-in must restore nothing.

## 12. Unverified assumptions

Each of these is believed true but has not been tested on this PC. The plan front-loads a spike
for the risky ones.

| # | Assumption | If wrong |
|---|---|---|
| 1 | **Confirmed 2026-11-19 (M3).** The internal virtual-desktop interfaces for build 26200 can be taken from maintained open-source references and work here. | Use the keyboard fallback (5.5). |
| 2 | `chrome.exe --restore-last-session` restores all windows per profile after a clean shutdown, including when a background Chrome process is already running. | Require Chrome's "continue where you left off" setting, or ship a small companion extension. |
| 3 | Cursor's `storage.json` has the VS Code `windowsState` shape. | Parse folders from titles and recent-workspaces data instead. |
| 4 | A Hub-launched Unity editor relaunched directly with only `-projectPath` opens licensed and normally. | Launch through the Hub's command line. |
| 5 | The `Ctrl+T` plus navigate trick works for Explorer tabs on this build. | Reopen extra tabs as separate windows, or not at all (configurable). |
| 6 | Run-key autostart begins soon enough after sign-in to feel immediate. | Use a logon-triggered scheduled task. |
