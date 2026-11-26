# Reopener — implementation plan

Companion to [SPEC.md](SPEC.md). Milestones are ordered so that everything up to M5 can be
tested without rebooting, and the riskiest unknowns are tried before much code depends on them.

Each milestone ends with a check that can be run by hand on this PC.

## Status

| Milestone | State |
|---|---|
| M0 Scaffolding | Done 2026-11-19, except the icon (moved to M7, where the tray needs it). |
| M1 Capture | Done 2026-11-19. 15 windows captured; all 15 matched an independent live reading. Not yet compared by eye against Alt-Tab and Task View. |
| M2 Placement | Done 2026-11-19. Smoke test (`tests\smoke\place-only.ps1`) restores four scrambled windows to 0 px, with show state, stacking order and focus. Not verified: a real monitor change (unit tests only), and a real unfiltered restore on a full desktop (dry run only). |
| M3 Virtual desktops | Done 2026-11-19. The spike passed: the internal interfaces work on build 26200. Smoke test (`tests\smoke\desktops.ps1`) moves three windows back to their desktops, re-adds a removed desktop, and switches the screen. Not verified: the automatic fall-back when the internal interfaces are missing (only the forced keyboard method was run), an Explorer restart mid-run, and a real unfiltered restore on a full desktop. |
| M4 Launch and generic adapter | Done 2026-11-19. Smoke test (`tests\smoke\relaunch.ps1`) closes three throwaway apps and `restore` starts each exactly once, in place, including one minimised and one on another desktop; it also covers a no-op second run, the keyboard method, an app that shows no window and a missing program. Calculator was reopened by app ID and Ctrl+C was checked, both by hand. Not verified: the check as written below, because it means closing your SourceTree, Docker Desktop, Unity Hub and Claude (their launch rules are unit-tested only); a launcher that hands over to another program; and an app that moves its own window after it appears. |
| M5 Dedicated adapters | Done 2026-11-19, each checked as far as it can be without closing your own apps. Explorer: real windows closed and reopened (`tests\smoke\explorer.ps1`). Cursor: two extra windows in the running Cursor, one closed and reopened (`cursor.ps1`). Chrome: a second Chrome in a throwaway data folder with two profiles, ended the way Windows ends it and restored (`chrome.ps1`). Unity: a stand-in program named `Unity.exe` (`unity.ps1`). Not verified: a real Unity editor started with only `-projectPath`; Cursor and your real Chrome started from fully closed; an Explorer window with several tabs; Chrome with a background process and no window. All of these need your apps closed and are re-checked in M6. |
| M6 Shutdown and sign-in | Built 2026-11-20; **the five checks below have not been run**, because each one signs you out or restarts the PC. What ran instead is `tests\smoke\signin.ps1`, with Windows not asked to do anything: the layout is saved and marked, a one-time sign-in entry is set, a cancelled shutdown clears both, a confirmed one keeps both, the next sign-in (faked by editing the snapshot) reopens the closed windows once, and a second sign-in reopens nothing. Not verified: Windows really ending the session on `reopener restart`, `shutdown` and `signout`; Windows really running the sign-in entry; the cancel message arriving from the real "apps are preventing shutdown" screen; and every adapter after a real shutdown. |
| M7 Tray and dialogs | Built 2026-11-20; **the acceptance test below has not been run**, since it restarts the PC. What ran instead is `tests\smoke\tray.ps1`, against a test tray of its own: Save layout now and Restore saved layout from the menu (2 windows back, 0 px off), the dialog's Restart (saved, marked, one-time entry set) and Cancel (nothing saved), a cancel from Windows clearing the mark whether the tray or `reopener restart` asked, Cancel restore (stopped in under a second), a second start handing over, and Exit. `signin.ps1` now goes through the tray. The hotkey press was checked too, once the screen was unlocked. Not verified: how the dialog, icon and notifications look; the tray icon at sign-in, before the taskbar exists. |
| M8 Hardening | In progress. Done 2026-11-20: Explorer tabs, behind `"explorerTabs": true` (`tests\smoke\explorer-tabs.ps1`: three tabs back in the planned order, the right one showing, 0 px off). 2026-11-26, from the first real restart from the tray: Claude, both Cursor windows and Unity came back, but Word and Chrome were reported as not reopened although they opened; now a window replaced after it was placed is waited for (`tests\smoke\late.ps1`), and the log says which window was taken for which. Also: commands in a packaged app's terminal no longer save where the sign-in cannot see. Left, and all needing you: the multi-monitor pass with an external display, per-app overrides found in use (the settings file now takes them), and a week of daily use. |

### Findings from M7 that later milestones must use

- **The tray is `reopenerw.exe` with no arguments**, one per sign-in. `--autostart` hands
  over to `--tray --sign-in`, which restores with progress on the icon and then stays only if
  autostart is on. `reopenerw restart` (and the others) is handed to the running tray, or
  starts a tray for that one job.
- **The tray listens for cancelled shutdowns all the time** and clears any mark from this
  sign-in, so the gap M6 left (a cancel after the command was killed) is closed while the
  tray runs.
- **The dialog is a task dialog** looked up at run time, so the unit tests, which have no
  common-controls manifest, still load. It shows the adapters' answer for "every window
  closed, nothing running", which is what the next sign-in will see.
- **`reopener restart` now asks first.** Scripts pass `--yes`; `--dry-run` prints the
  dialog's text.
- **`config.json` is read on every tray menu open** and by each command. Rules apply at three
  points: exclude at capture, launch commands and timeouts in planning, extra deny words when
  command lines are saved.
- **Smoke tests that send keys or set focus fail on a locked screen.** `tray.ps1` checks
  first and skips the hotkey press; `place-only.ps1` (focus at save time) and `relaunch.ps1`
  (the keyboard desktop method) do not, and failed that way during M7; both passed again once
  the screen was unlocked.

### Findings from M8 so far

- **Explorer has a new-tab command that needs no keys:** `WM_COMMAND` 0xA21B posted to the
  `CabinetWClass` window (not to its tab child). The new tab is listed by `IShellWindows`
  within about 200 ms and takes `Navigate2` with an item ID list.
- **The tab added last is the one shown,** and neither `Quit` on a tab nor `WM_CLOSE` closes
  a chosen tab: both close the tab on screen. So the tab that was showing is reopened last,
  which also keeps the window matching its saved folder.
- **Adapters gained an arrival hook** (`Arrived`), called once per reopened window when it
  first shows up and before it is placed, on the current desktop.
- **Unit tests now run with a data folder of their own,** so a `config.json` of yours cannot
  change their outcome.
- **The first real restart (2026-11-26, from the tray) worked,** with one wrong report. Word
  and Chrome showed a window within 4 s that was placed twice, then by the final look 90 s
  later (Unity's editor took 85 s) those windows were gone and were reported as not reopened,
  though the apps did open. The old log could not say more; it now names each window taken.
  The likely cause, a first window the app replaces, is now handled: the app is watched again.
  Not yet seen working at a real sign-in.
- **The display changed across that restart,** from 2880x1800 at 200% to 2560x1600 at 150%,
  so every window was scaled to fit ("resized to fit this display" in the report), correctly.
- **The Claude app's terminal sees a private copy of `%LOCALAPPDATA%\Reopener`**, although the
  shell itself has no package identity. Anything run from it (these smoke tests included,
  which is harmless since they use their own folders) reads and writes that copy, and a
  `reopener restart` from there would have saved where the sign-in never looks. The tray,
  started from Explorer, the Start menu or the sign-in entry, uses the real folder.

### Findings from M6 that later milestones must use

- **Restart-and-reopen needs no standing autostart.** `restart`, `shutdown` and `signout` set a
  one-time entry (the `RunOnce` key), which Windows runs at the next sign-in and removes.
  `autostart on` sets the standing entry (the `Run` key) that the tray will need in M7; with
  it on, no one-time entry is added.
- **There is a second program, `reopenerw.exe`,** the same code without a console, so that
  nothing flashes at sign-in. The sign-in entry runs `reopenerw --autostart`, which hands
  over to a second copy and returns at once; Windows may wait for a sign-in program to finish
  before starting the next one, and a restore can take minutes. The tray icon goes into this
  program in M7, which settles the question M1 left open.
- **The mark comes off before anything is started,** so a crash mid-restore cannot make the
  same layout reopen at a later sign-in.
- **A sign-in is identified by its ID and its time together.** Session IDs count up from each
  boot and can repeat; the sign-in time does not.
- **Cancel is detected by a hidden window.** `reopener restart` stays alive after asking
  Windows, answers "yes" to the end-of-session question, and clears the mark and the one-time
  entry if Windows then says the session is not ending. Checked with the messages sent by
  hand; not yet with a real cancelled shutdown. If the Reopener process is gone before a
  cancel (killed, or its console closed), the mark stays, and a later restart from the Start
  menu would reopen the old layout. The tray process in M7 closes most of that gap, since it
  is not tied to a console.
- **At sign-in the restore waits** for the taskbar, then 3 s (12 s when Windows' own "restart
  apps" or Explorer's "restore previous folder windows" is on) so that apps which start
  themselves are seen as running, and gives every app at least 120 s to show its first
  window. All three numbers are guesses until the real checks have run.
- **Both overlapping Windows settings are off on this PC**, and Fast Startup is on, so
  "shut down" takes the hybrid path.
- **The result of a sign-in restore is written to `last-restore.txt`** in the data folder,
  since there is no console to print it to. `reopener status` points at it.
- **Test hooks:** `REOPENER_SIMULATE_EXIT` (Windows is not asked; `wait` still waits for the
  verdict), `REOPENER_STARTUP_VALUE` (another registry value name) and the existing
  `REOPENER_DATA_DIR`.

### Findings from M5 that later milestones must use

- **The adapter interface grew three things.** A capture hook (runs on every capture, also the
  ones a restore takes of the current state, so both sides of a match carry the same data), a
  match hook that can veto a pairing or add to its score, and a launch plan that is given the
  list of missing and open windows and may name which windows each command brings back.
  "Start it only when none of its windows is open" is now the generic adapter's rule, not the
  restore's.
- **A window that is provably the same one skips the veto.** Same process, same sign-in, same
  handle: it is the saved window even if it has since moved to another folder. It is put back
  in place but not navigated back.
- **Commands that name their windows are waited for separately.** Three Explorer windows are
  three waits, so a slow or failed one does not hold the others, and with the keyboard desktop
  method each can be started on its own desktop.
- **Explorer.** `IShellWindows` gives one entry per tab; the folder is read as a parsing name,
  so This PC comes back as well as paths. `explorer.exe <folder>` opens a new window even for
  a folder that is already open. Such a window gets a process of its own, while one opened by
  hand belongs to the shell process; both are saved and matched the same way. A folder that
  no longer exists is not opened (Explorer would show its default folder instead) and is
  reported. explorer.exe splits its command line on commas, so arguments with a comma or
  semicolon are now quoted. Three windows were back in 3.6 to 4 s.
- **Explorer's own "restore previous folder windows" setting is off on this PC** and is not
  read yet. M6 has to: at sign-in it would open the same folders a moment after Reopener.
- **Unity.** Only the project path is kept at capture; the Hub's licensing and session
  arguments never reach the snapshot (checked with a made-up secret). An editor on another
  project is no longer taken for the saved one. The wait for the first window is 10 minutes.
- **Cursor writes its window list when a window loses focus**, not only at exit, so
  `storage.json` is current enough to read at capture (assumption 3 holds). Each window gets
  the folder whose name its title carries. A new Cursor window is titled just "Cursor" for a
  second or two before its folder name appears; it is placed on sight anyway.
- **Cursor has two launch paths.** Everything closed and everything wanted: one start with no
  arguments, and Cursor reopens its own windows (not run yet). Otherwise each missing folder
  is opened with `--new-window <folder>`, which works in the running Cursor (run).
- **Chrome restores a session only at start-up.** Found by trying, in a throwaway data folder
  with two profiles and Chrome's default "open the New Tab page" setting:
  - `--restore-last-session` brings back the windows and tabs of the last exit (assumption 2
    holds for a Chrome that is closed);
  - with a profile named, only that profile comes back;
  - with no profile named, every profile that was open comes back, unless the profile picker
    is set to show at start-up, in which case the picker shows and nothing is restored;
  - a profile opened in a Chrome that is already running gets a New Tab window, never its
    session, whatever switches are passed.
  So: one start with no profile named when the picker is off (it is off on this PC), one
  profile only when it is on (the others are reported, with the fix), and nothing at all when
  Chrome is already running.
- **Chrome exits cleanly on the end-session messages** (`WM_QUERYENDSESSION`, `WM_ENDSESSION`)
  sent to its windows, which is how the smoke test stands in for a shutdown.
- **Chrome windows carry their profile.** The app user model ID is now saved per window
  (`Chrome.UserData.Profile1`); windows of different profiles, or of a Chrome running from
  another data folder, are never paired.
- **Still open for Chrome:** a Chrome that stays in the background with no window (the start
  would land in the running process and restore nothing), and an unclean exit. If the first
  matters in practice, the choices are to end the background process before starting Chrome,
  or the companion extension; that decision comes back to you after M6 shows what a real
  shutdown leaves behind.
- **A stand-in app exists for tests** (`fakeapp.exe`, built with the project). Copied to a
  file called `Unity.exe` it has Unity's window class and a title that starts with the project
  name.

### Findings from M4 that later milestones must use

- **"Already open" is judged by program and window class, nothing more.** Any open window of
  the same program with the same class counts as the saved one, whatever its title or
  arguments. That is right for single-process apps whose titles change (Chrome, Claude) and
  wrong for apps that run one process per document: with Unity project B open and project A
  saved, the generic rule would move B's window to A's place and not start A. The Unity
  adapter (M5) needs a match key (the project path), and the adapter interface needs a way to
  veto a pairing, not only a bonus.
- **The adapter interface is smaller than in the spec.** It has `Claims`, `PlanLaunch` and
  `GetTimeouts`. The capture and match hooks are added with the first adapter that uses them.
- **Explorer and Unity editors are refused by the generic adapter** until their adapters exist;
  their windows are still placed when open. Chrome and Cursor go through the generic adapter
  for now: one launch, then wait for every saved window, giving up 8 s after the last one
  arrived.
- **An app is started only when none of its saved windows is open.** If some are open and
  others are not, it is not started again and the missing windows are reported.
- **Started apps get the user's standard environment, not Reopener's.** Checked: a child
  started from a shell with 30 session variables saw none of them. Without this, apps
  restored from a terminal would inherit whatever that terminal had set.
- **New windows are placed twice:** on sight, so a window for another desktop leaves the screen
  at once, and again after a 1 s settle. No test window has ever drifted, so the second pass
  has still not corrected anything real.
- **Windows Forms class names differ per process** (`WindowsForms10.Window.8.app.0.<hash>`).
  The matcher now ignores the hash.
- **Squirrel apps and Docker Desktop have launch rules** in the generic adapter (the launcher
  beside the `app-x.y.z` folders; the entry point above `frontend\`). Both files exist on this
  PC; neither rule has started the real app yet.
- **Packaged apps start by app ID** (`IApplicationActivationManager`). Worked for Calculator.
  The second route through `shell:AppsFolder` has not run.
- **Timing:** three apps were back in place 3.3 s after `restore` began.
- **The display mode changed during the session** (2880x1800 at 200% to 2560x1600 at 150%). A
  dry run against a snapshot from before the change scaled every window to fit. That is the
  first sighting of M2's monitor remapping on a real change, though still only as a dry run.

### Findings from M3 that later milestones must use

- **The internal interfaces work here.** `IVirtualDesktopManagerInternal`
  (`53F5CA0B-158F-4124-900C-057158060B27`) and `IApplicationViewCollection` answer on build
  26200 with the 24H2 method order. Moving another process's window, switching (about 0.35 s),
  adding and removing a desktop all work from a background process.
- **The interface ID is the version check.** Microsoft changes the ID when the method table
  changes, so the module asks for the one ID it knows and treats a refusal as "unknown build".
  There is no build-number table. A new Windows build means adding a second set of
  declarations in `vdesk_interfaces.h` and trying each in turn.
- **The keyboard method cannot move a window that is already open.** `Win+Ctrl+Arrow` and
  `Win+Ctrl+D` switch and add desktops (about 0.6 s per step), but hiding and re-showing a
  window on another desktop leaves it where it was. So the fallback only helps M4, where the
  screen is switched to a desktop before the apps that belong there are launched. With it,
  `restore --place-only` leaves misplaced windows alone and says so.
- **The shortcuts are ignored while an administrator window has focus.** The keyboard method
  reports that as an error after a 2 s wait; it is not worked around.
- **The registry trails the shell slightly.** After a desktop is added through the internal
  interface, the controller waits for `VirtualDesktopIDs` to list it, because capture reads
  desktops from the registry.
- **A silent switch leaves focus behind.** After `SwitchDesktop`, keyboard focus stays with a
  window on the desktop that was left. The restore gives focus to the saved foreground window
  when it is on the new desktop, and to the shell otherwise. M4's orchestrator must do the
  same after every switch.
- **Removing a desktop moves its windows to the neighbour.** Used only by the debug command
  and the smoke test's clean-up; a restore never removes a desktop.

### Findings from M2 that later milestones must use

- **A background process cannot raise windows the obvious way.** `SetWindowPos(HWND_TOP)` from
  a process that is not in the foreground returns success and does nothing, with or without
  activation. Measured on build 26200. Two calls are honoured: placing a window directly
  behind another, and toggling always-on-top on and off. `RestoreZOrder` uses only those.
  Reopener is never the foreground process at sign-in, so M4 and M6 depend on this.
- **Giving focus back works from the background.** `ActivateWindow` falls back to injecting a
  zero-distance mouse move, which satisfies the rule that only the process with the most
  recent input may change the foreground window. The smoke test confirms focus returns; it
  does not show whether the fallback was needed.
- **Maximising a window from another process does not activate it.** Placement therefore does
  not disturb focus by itself; the focus step at the end is the only thing that changes it.
- **The settle-and-reapply pass exists but has not been exercised.** Every test window landed
  exactly on the first attempt. It will matter for freshly launched apps in M4.
- **The elevated-window skip path has not run live.** Task Manager was already in place in
  every run, so it was reported as such before the elevation check.
- **`Start-Process -WindowStyle Hidden` hides the child's first window too.** Test scripts that
  spawn windows must hide the console with powershell's own `-WindowStyle Hidden` argument.

### Findings from M1 that later milestones must use

- **Chrome profile is visible per window.** Each Chrome window carries an app user model ID
  such as `Chrome.UserData.Profile2`. The Chrome adapter (M5) should read the profile from
  there, per window, instead of guessing from `Local State`. The snapshot currently keeps one
  ID per app; move it to the window record when the adapter is built.
- **Docker Desktop's window belongs to a child process.** It is
  `...\DockerDesktop\frontend\Docker Desktop.exe`, started by the Docker backend with internal
  arguments (`--reason=open-tray --name=dashboard ...`). Replaying that command line is wrong;
  the generic adapter (M4) needs a per-app launch rule that starts the real Docker Desktop
  entry point.
- **Unity command lines are as predicted.** A Hub-launched editor has `-projectpath <path>`
  plus Hub and licensing switches. The secret filter removed four arguments per editor and
  nothing token-like reached the snapshot. The Unity adapter (M5) must still keep only
  `-projectPath`.
- **Windows on the other desktop carry stale geometry.** Two windows on desktop 1 reported
  rectangles about 2880 px wide on a 2560 px display, left over from an earlier display
  configuration. Placement (M2) has to clamp to the current monitor even when the monitor ID
  matches.
- **Task Manager's arguments are readable but its working directory is not.** Elevated
  processes are detected as designed.
- **The exe is a console program for now.** A tray app must not flash a console at sign-in, so
  M7 has to choose between a second GUI-subsystem exe sharing `reopener_core`, or one
  GUI-subsystem exe that attaches to the parent console for CLI verbs.

## M0 — Scaffolding

- `git init`, `.gitignore`, `README.md`.
- `CMakeLists.txt` and `CMakePresets.json` (x64 Debug and Release, static CRT, `/W4 /permissive-`,
  C++20).
- `build.ps1`: find Visual Studio with `vswhere`, enter its developer shell, configure and build
  with the VS-bundled CMake and Ninja. Nothing needs to be on PATH.
- App manifest (per-monitor-v2 DPI, `asInvoker`, common controls v6), version resource, icon.
- Vendor `nlohmann/json` and `doctest` single headers.
- Logging to `%LOCALAPPDATA%\Reopener\logs\`, CLI verb dispatch, single-instance mutex.

**Check:** `.\build.ps1` produces `reopener.exe`; `reopener --version` prints; the test binary
runs and passes one placeholder test.

## M1 — Capture

- Monitor enumeration with stable display IDs and DPI.
- Window enumeration with the Alt-Tab filter, including windows on other virtual desktops.
- Process info: image path, command line, working directory, elevation, app user model ID.
- Virtual desktop reader: desktop list and names from the registry, per-window desktop through
  `IVirtualDesktopManager`.
- Snapshot model, JSON round trip, atomic write.
- Verbs: `save`, `list`.
- Unit tests: JSON round trip, filter predicates on synthetic window data.

**Check:** with the current layout open, `reopener save` then `reopener list` shows the same set
of windows as Alt-Tab plus Task View on both desktops, with correct rectangles, show states and
desktop numbers. Task Manager is listed and flagged elevated.

## M2 — Placement on existing windows

- Matcher (class, title, normalised title, rectangle proximity, order).
- Placer: show state, normal rectangle, snapped rectangle, maximise-on-correct-monitor,
  minimise without activation, settle-and-reapply.
- Monitor remapping and off-screen clamping.
- Z-order and foreground restore.
- Verbs: `restore --place-only`, `restore --dry-run`.
- Unit tests: matcher scoring and assignment, geometry remap and clamp.

**Check:** save, drag every window somewhere else and change a few show states, run
`restore --place-only`. Everything on the current desktop returns to within 8 px. Unplugging or
adding a monitor between save and restore leaves no window off-screen.

## M3 — Virtual desktops (spike first)

1. **Spike, half a day at most:** take the internal interface definitions for the 26100/26200
   servicing line from maintained references (MScholtes/VirtualDesktop,
   Ciantic/VirtualDesktopAccessor), and prove on this PC: get a view for a foreign window, move
   it to desktop 2, switch desktop, create a desktop.
2. If the spike works: build the `vdesk` module with the per-build table and startup self-test.
3. Either way: build the keyboard fallback (`Win+Ctrl+Arrow`, `Win+Ctrl+D`) and the
   current-desktop-only last resort.
4. Wire desktop moves into `restore --place-only`.

**Check:** save with windows on both desktops, drag them all onto desktop 1, run
`restore --place-only`. They return to their desktops. Force the fallback with a config flag and
confirm it also works, more slowly.

## M4 — Launch and the generic adapter

- Adapter interface and registry.
- Generic adapter: command-line sanitising, packaged-app activation by app user model ID.
- Launcher with staggered parallel starts and already-running detection.
- Window watcher (`SetWinEventHook` for show events, with a polling backstop), descendant and
  same-executable candidate rules, per-app timeouts.
- Orchestrator: plan, launch, match, move, place, finalise, summary.
- Cancel support.
- Verb: `restore` (full).

**Check:** save; close SourceTree, Docker Desktop's window, Unity Hub and Claude; run `restore`.
Each relaunches once and lands in place on the right desktop. Running `restore` again launches
nothing new. (Still to be run by hand; see the status table. `restore --dry-run` shows what
would be started without starting it.)

## M5 — Dedicated adapters

In order of increasing uncertainty, each checked the same way: save, close the app, `restore`.
First extend the adapter interface with the capture hook and a match hook that can veto a
pairing (see the M4 findings), and move the per-app refusals out of the generic adapter as each
dedicated adapter lands.

1. **Explorer** (windows only): `IShellWindows` capture with parsing names; one window per saved
   window at the active tab's folder. Check with a normal folder, a network or removable path
   that is missing at restore, and This PC.
2. **Unity:** project path and editor executable capture, argument stripping, long timeout.
   Check with both editors; confirm no token-like argument reaches `snapshot.json`.
3. **Cursor:** read `storage.json`, no-argument launch, explicit-folder path when
   `window.restoreWindows` is not `all`. Check with two windows on different folders.
4. **Chrome:** profile detection, `--restore-last-session`, rectangle-proximity matching. Check
   with three windows over two desktops, with and without a background Chrome process, and with
   Chrome's startup setting on "open the new tab page".

Adapter checks here close each app normally. That is close to, but not the same as, the app
being closed by Windows at shutdown, so every adapter is re-checked in M6.

As run, the checks did not close your own apps. They used throwaway windows of the real
Explorer, Cursor and Chrome, and a stand-in for Unity; see the status table for what that
leaves unverified. To run the checks as written above, by hand:

```powershell
build\debug\reopener.exe save
```

Close Cursor, Chrome, one Unity editor and an Explorer window, then:

```powershell
build\debug\reopener.exe restore --dry-run
```

```powershell
build\debug\reopener.exe restore
```

## M6 — Shutdown and sign-in

- Pending mark, logon-session identity, one-shot consumption.
- `ExitWindowsEx` wrappers for restart, hybrid shutdown and sign-out, with privilege handling.
- Cancel detection through `WM_ENDSESSION`.
- Autostart registration and the `--autostart` path.
- Detection of Windows' restart-apps setting and Explorer's restore-folders setting.
- Verbs: `restart`, `shutdown`, `signout`.

**Check, in this order.** None of these has been run. Each ends your session, so save your
work first; Claude and everything else will close. Start with the dry run, which changes
nothing:

```powershell
build\release\reopener.exe signout --dry-run
```

1. Sign-out is the cheap stand-in for a reboot. Run this, sign in, touch nothing:

   ```powershell
   build\release\reopener.exe signout
   ```

   Expected: a full restore. Afterwards this shows what happened:

   ```powershell
   Get-Content $env:LOCALAPPDATA\Reopener\last-restore.txt
   ```

2. `reopener restart`: full restore.
3. `reopener shutdown`, power on: full restore through the Fast Startup path.
4. `reopener restart` with an unsaved Notepad document, cancel at the blocking screen:
   `reopener status` must say nothing will be reopened. Later restart from the Start menu:
   nothing restores.
5. Sign out and in again after a successful restore: nothing restores.

If a check goes wrong, `%LOCALAPPDATA%\Reopener\logs\reopener.log` has the detail, and
`reopener restore` reopens the saved layout by hand.

## M7 — Tray and dialogs

- Tray icon and menu (the three reopen actions, save, restore, autostart toggle, open log, exit).
- Confirm dialog with the will-reopen, position-only and can't-reopen groups.
- Progress on the tray icon during restore, cancel item, summary notification.
- Global hotkey.
- `config.json` loading, with per-app rules.

**Check:** the full acceptance test in SPEC section 11, driven entirely from the tray. Not run
yet. Before it, with the screen unlocked, these take a minute and end nothing:

1. Start the tray and look at it: the icon fits the taskbar, the menu opens on a click.

   ```powershell
   build\release\reopenerw.exe
   ```

2. **Restart and reopen…**, then **Cancel** in the dialog: the groups name your apps as
   expected, and nothing is saved.
3. Put `"hotkey": "Ctrl+Alt+R"` in the settings file (**Open settings file**), open the menu
   once, press the keys: the dialog opens.
4. **Restore saved layout** with a window or two closed: the icon fills, a notification sums
   up, and clicking it shows the details.

Then the acceptance test, which also covers M6's checks: **Sign out and reopen…** first, as
the cheap stand-in, then **Restart and reopen…**, **Shut down and reopen…**, and a restart
cancelled at the "apps are preventing shutdown" screen.

## M8 — Hardening

- Explorer tabs, behind a config flag until proven. **Done**, through Explorer's new-tab
  command rather than `Ctrl+T`; `"explorerTabs": true` turns it on.
- Multi-monitor pass with an external display: save docked, restore undocked, and the reverse.
- Per-app overrides discovered during use (custom launch commands, longer settle periods).
- A week of daily use; fix what the logs show.

## Sequencing notes

- M1 to M5 need no reboot and no tray UI; the CLI is the whole test surface.
- The M3 spike is the largest single unknown. Its result changes only the `vdesk` module, so a
  failed spike costs the fallback's flicker, not the schedule.
- Chrome is last among adapters because it has the most unverified behaviour and the least
  external visibility. If `--restore-last-session` falls short, the decision between requiring a
  Chrome setting and writing a companion extension comes back to you.
- Rough size: M0 to M2 are a few sessions; M3 and M4 a few more; M5 is one session per adapter;
  M6 is mostly rebooting; M7 is plain Win32 UI work.
