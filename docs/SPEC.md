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
3. Command line: `reopener restart`, `reopener shutdown`, `reopener signout`, and the same
   words after `reopenerw.exe`, which has no console and so suits a shortcut pinned to Start
   or the taskbar.

Each one opens a confirm dialog before anything happens (on the command line, `--yes` skips
it and `--dry-run` prints it instead):

```
Reopen 14 windows on 2 desktops when you sign back in?

  Reopened as they were:     Google Chrome (3), Cursor (2), Unity (2), File Explorer (4), ...
  Started again and placed:  Unity Hub, Sourcetree, Docker Desktop
  Not reopened:
      Task Manager: it runs as administrator

                                   [ Restart ]  [ Cancel ]
```

The groups come from asking each app's adapter what it would do at the next sign-in, with
every window closed: "as they were" is an adapter that brings back folders, projects or tabs
(or a launch command from `config.json`); "started again" is the generic relaunch, where what
the window shows is up to the app.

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
| `reopener restart`, `shutdown`, `signout` | Ask in the dialog, then save, mark the layout for reopening, and ask Windows to go. `--yes` skips the dialog; `--dry-run` prints what would come back and does nothing. |
| `reopenerw` | The tray icon. `reopenerw restart` (and so on) opens its dialog; `reopenerw --exit` closes it. |
| `reopener status` | Whether a layout is waiting to be reopened, what runs at sign-in, and overlapping Windows settings. |
| `reopener autostart on`, `off` | Start Reopener at every sign-in, or stop that. |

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
| App user model ID (packaged apps; per window, which is how Chrome profiles are told apart) | `SHGetPropertyStoreForWindow` |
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
        // A window may also carry "aumid" (its own app user model ID) and "adapterData"
        // (an Explorer window's folders, a Cursor window's folder); both are left out when empty.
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
4. Work out, per saved app, which of its windows are open and which are missing, and hand
   both lists to its adapter, which answers with the commands to run, the windows each
   command brings back, and the windows it cannot bring back with the reason.
5. Run the commands, in parallel with a small stagger. What "already running" means is the
   adapter's call. The generic rule: an app with at least one saved window open is not started
   again (an app that sits in the tray with no window is started, which makes it show its
   window). Explorer and Cursor open single missing windows in the running app; Chrome can
   only restore when it is closed.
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
4. the adapter's say: a bonus when the window holds the same folder, project or profile, and
   a veto when it holds another one (an Explorer window on another folder is not the saved
   window). A window that is provably the same one, by handle within one sign-in, is not
   put to the adapter;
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
arrived. A timed-out window is reported in the summary and logged. Some apps replace the
first window they show (a start-up window, a session being restored): when a window that was
taken for a saved one is gone by the end, its app is watched again for its replacement, 30 s
(60 s at sign-in). Every window taken is logged with its title, class and handle, and for a
window that did not come back the log lists what its program has open and why each of those
was not taken. One slow app never holds up
the others, except with the keyboard fallback, where apps are started one desktop at a time.

## 6. Adapters

An adapter decides, per application, what extra state to capture, which open window is which
saved one, and how to bring missing windows back. The interface, as built:

```cpp
class AppAdapter {
    virtual const char* Name() const = 0;
    virtual bool Claims(const AppRecord&) const = 0;
    // Adds what the other hooks need and removes what must not be stored. Runs on every
    // capture, including the ones a restore takes of the current state.
    virtual void Capture(AppRecord&) const {}
    // May veto a pairing or add to its score.
    virtual MatchOpinion Match(const AppRecord& savedApp, const WindowRecord& saved,
                               const AppRecord& liveApp, const WindowRecord& live) const;
    // Given the missing and the open windows: commands, the windows each brings back,
    // and the windows that cannot come back with the reason.
    virtual LaunchPlan PlanLaunch(const AppRecord&, const LaunchRequest&, const Probe&) const = 0;
    virtual Timeouts GetTimeouts(const AppRecord&) const;
};
```

Everything an adapter needs from the machine at planning time (does this folder exist, what
does this settings file say) goes through `Probe`, so the plans are unit-tested with made-up
machines.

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
  as paths. Entries sharing a top-level window are tabs of one window; they are recorded with
  the active one marked (the tab whose own child window comes first).
- **Matching:** by the active tab's folder. A window on another folder is never the saved one.
- **Restore:** `explorer.exe <folder>` once per missing window, whether or not other Explorer
  windows are open. A folder that no longer exists (a network or removable path) is not
  opened, because Explorer would show its default folder instead; the summary names it.
- **Tabs:** there is no documented way to open a folder as a tab in a given window. With
  `"explorerTabs": true` in `config.json` (off by default), when a reopened window first
  shows up, before it is placed, the adapter posts Explorer's own new-tab command
  (`WM_COMMAND` 0xA21B to the window; no keys, no focus needed) and points each new tab at
  its folder through the tab's `IWebBrowser2`. The tab Explorer shows is always the one added
  last, and no command was found that selects another, so the tab that was showing goes last
  and the others keep their order; the summary says so when that changes anything. Tabs
  whose folder is gone are left out. If Explorer does not add a tab, the tab on screen is
  pointed back at the folder that was showing. With the setting off, only the tab that was
  showing comes back, and the summary says how many were lost.
- Closing a window that has tabs (`WM_CLOSE`, or the shell's `Quit`) closes only the tab on
  screen; that matters to tests, not to Reopener, which closes nothing.
- If Explorer's own "restore previous folder windows" setting is on, the adapter should launch
  nothing at sign-in and only place windows. Not built yet (M6); the setting is off on this PC.

### 6.3 Chrome

Tabs cannot be read from outside Chrome without an extension, so this adapter leans on Chrome's
own session restore.

- **Capture:** window titles and rectangles, and per window the profile it belongs to, from
  the window's app user model ID (`Chrome.UserData.Profile1`). Of Chrome's own arguments only
  `--user-data-dir` is kept.
- **Matching:** windows of different profiles are never paired; within a profile, by title and
  rectangle.
- **Restore:** Chrome restores a session only when it starts, so:
  - Chrome closed, one profile's windows wanted: start it with that profile named and
    `--restore-last-session`;
  - Chrome closed, several profiles: one start with `--restore-last-session` and no profile
    named, which brings back every profile that was open. This needs Chrome's profile picker
    not to show at start-up; when it does, only the profile with the most windows is started
    and the summary says how to get the rest ("Show on startup" in the picker);
  - Chrome running: nothing is started. A profile opened in a running Chrome gets a New Tab
    window, not its session.
  Chrome restores its own window bounds; the adapter then corrects any that are off.
- **Limits:** incognito windows and windows of installed web apps never come back. Tabs come
  back as Chrome saved them at shutdown, which is the state at shutdown, not at capture
  (normally identical). A Chrome left running in the background with no window has not been
  tried.

### 6.4 Cursor

Cursor is a VS Code fork and, by default, reopens all its windows with their folders and editor
tabs when started with no arguments.

- **Capture:** window titles and rectangles, and per window its folder: Cursor's own window
  list (`%APPDATA%\Cursor\User\globalStorage\storage.json`, which it rewrites whenever a
  window loses focus) is read, and each window gets the entry whose folder name its title
  carries. Two open folders with the same name cannot be told apart and stay unassigned.
  Cursor's own arguments are not kept.
- **Matching:** by folder. A window on another folder is never the saved one.
- **Restore:** when every Cursor window is missing and wanted, and `window.restoreWindows` is
  `all` or `preserve` (the default), start Cursor once with no arguments and wait for the
  windows. Otherwise open each missing folder with `--new-window <folder>` (or
  `--folder-uri` for a remote folder), which also works in a running Cursor. A window whose
  folder is unknown or gone is reported.

### 6.5 Unity and Unity Hub

- **Capture:** for each `Unity.exe`, the editor executable (which pins the editor version) and
  the `-projectPath` argument, or the working folder when it is a Unity project. Everything
  else on the command line is dropped at capture: Hub-launched editors carry session and
  licensing arguments that must not be stored or replayed.
- **Matching:** by project path. An editor on another project is never the saved one.
- **Restore:** launch each editor directly with `-projectPath "<path>"`. Unity restores its own
  scene and editor layout. A project whose folder is gone is reported and not started.
- **Timeout:** 10 minutes, since a project import can take that long. Startup dialogs (safe
  mode, version upgrade) are left for the user.
- **Unity Hub:** generic relaunch and placement. If the Hub was only in the tray at capture, it
  is not relaunched.

## 7. Shutdown and startup integration

- **Shutdown:** enable `SeShutdownPrivilege`, then `ExitWindowsEx` with the planned-shutdown
  reason and no force flag. "Shut down" uses the hybrid flag so Fast Startup behaves as it does
  from the Start menu.
- **Running at sign-in:** `restart`, `shutdown` and `signout` set a one-time entry under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\RunOnce`, which Windows runs at the next
  sign-in and removes. The standing entry under `...\Run` (`reopener autostart on`, and later
  the tray menu's **Start with Windows**) is for the tray; when it is on, no one-time entry is
  added. Both run `reopenerw.exe --autostart`, a build of the same program with no console,
  which hands over to a second copy of itself, the tray, and returns at once. The tray does
  the sign-in restore with its icon showing progress, and stays for the session only when
  autostart is on; otherwise it goes once its summary notification is gone.
- **One shot:** at sign-in the snapshot is reopened only if it is marked pending and was saved
  in another sign-in (the sign-in's ID and time together). The mark is cleared before anything
  is started.
- **Cancel detection:** the process that asked Windows to shut down owns a hidden top-level
  window. Windows asks every window whether the session may end and then tells it the
  verdict; on "not ending" the mark and the one-time entry are cleared. Both the command that
  asked and the tray, when it runs, listen; the tray clears a mark from this sign-in whoever
  asked, so a cancel goes unnoticed only when neither is running. As a second guard, restore
  refuses a snapshot whose sign-in is the current one.
- **Fast Startup:** a hybrid shutdown still ends the user session, so apps close and the next
  sign-in is a new logon session. Boot time is not used for anything, because it does not reset.
- **At sign-in:** wait for the taskbar, then a few seconds for apps that start themselves,
  and allow each app at least two minutes for its first window. The outcome is written to
  `last-restore.txt` in the data folder.
- **Windows' own restart-apps feature, and Explorer's "restore previous folder windows":** if
  either is on, some windows will already be open when restore begins. Reopener waits longer
  before looking, then treats them as already running; `reopener status` says that the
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
  main.cpp    reopener.exe, the command line
  mainw.cpp   reopenerw.exe, no console: the tray icon, and what runs at sign-in
tests/        unit tests for pure logic
third_party/  nlohmann/json, doctest (single headers, vendored)
```

- One process, single instance (named mutex). CLI verbs run in their own short-lived process and
  take a second mutex so two captures or restores never overlap.
- Manifest: `asInvoker`, per-monitor-v2 DPI aware, common controls v6.
- Static CRT, no installer. Copy the exe anywhere and run it.
- Files under `%LOCALAPPDATA%\Reopener\`: `snapshot.json`, `last-restore.txt`, `config.json`,
  `logs\` (rotating).
- A process started from a packaged (MSIX) app, such as a terminal inside the Claude app, can
  have its AppData writes redirected to that package's private copy, even without the
  package's identity. Commands check for this (a parent with a package identity, then a marker
  file written to see where it lands). `restart`, `shutdown` and `signout` then hand the
  request to the tray, which runs outside, or refuse; `save`, `list`, `restore` and
  `autostart` warn; `status` says so.
- `config.json` holds the hotkey and the dialog it opens, per-app rules (exclude, timeout,
  settle period, custom launch command) and more switch names for the argument denylist. It
  allows comments; a problem in it is logged and shown once by the tray, and the rest is
  still used. Autostart is not in it: the registry entry is the only record of that.
- One tray per sign-in (per data folder, so a test's tray never meets the real one). Its
  hidden top-level window takes requests from other Reopener processes and Windows'
  end-of-session messages. Saves and restores run on a worker thread, which can be cancelled.
- The tray glyph is drawn at the taskbar's icon size and theme, with no image files.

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
| 2 | **Partly confirmed 2026-11-19 (M5),** in a throwaway data folder: after an end-of-session exit, one start with `--restore-last-session` restores every window of every open profile, provided the profile picker does not show at start-up. **Found false** for a Chrome that is already running: a profile opened in it gets a New Tab window. Not tried: your real profiles, and a background Chrome with no window. | End the background process first, require Chrome's "continue where you left off" setting, or ship a small companion extension. |
| 3 | **Confirmed 2026-11-19 (M5).** Cursor's `storage.json` has the VS Code `windowsState` shape, and is rewritten whenever a window loses focus. | Parse folders from titles and recent-workspaces data instead. |
| 4 | A Hub-launched Unity editor relaunched directly with only `-projectPath` opens licensed and normally. Still untested: M5 used a stand-in program, not a real editor. | Launch through the Hub's command line. |
| 5 | **Confirmed 2026-11-20 (M8),** without `Ctrl+T`: Explorer's new-tab command posted to the window adds a tab on build 26200, and the tab can then be navigated. The command ID is undocumented and may change with a Windows update. | Leave `explorerTabs` off: only the tab that was showing is reopened. |
| 6 | The sign-in entry (`RunOnce`, or `Run` with autostart on) begins soon enough after sign-in to feel immediate. Untested until M6's checks are run. | Use a logon-triggered scheduled task. |
| 7 | Windows tells a hidden top-level window (of the command, or of the tray) that a shutdown was cancelled (`WM_ENDSESSION` with `FALSE`). Checked only with the message sent by hand. | Clear the mark when the tray or command is still running some minutes after the request, as the ten-minute limit already does. |
