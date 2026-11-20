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
| M5 onward | Not started. |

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

## M6 — Shutdown and sign-in

- Pending mark, logon-session identity, one-shot consumption.
- `ExitWindowsEx` wrappers for restart, hybrid shutdown and sign-out, with privilege handling.
- Cancel detection through `WM_ENDSESSION`.
- Autostart registration and the `--autostart` path.
- Detection of Windows' restart-apps setting and Explorer's restore-folders setting.
- Verbs: `restart`, `shutdown`, `signout`.

**Check, in this order:**

1. `reopener signout`, sign in: full restore. Sign-out is the cheap stand-in for a reboot.
2. `reopener restart`: full restore.
3. `reopener shutdown`, power on: full restore through the Fast Startup path.
4. `reopener restart` with an unsaved Notepad document, cancel at the blocking screen, later
   restart from the Start menu: nothing restores.
5. Sign out and in again after a successful restore: nothing restores.

## M7 — Tray and dialogs

- Tray icon and menu (the three reopen actions, save, restore, autostart toggle, open log, exit).
- Confirm dialog with the will-reopen, position-only and can't-reopen groups.
- Progress on the tray icon during restore, cancel item, summary notification.
- Global hotkey.
- `config.json` loading, with per-app rules.

**Check:** the full acceptance test in SPEC section 11, driven entirely from the tray.

## M8 — Hardening

- Explorer tabs through the `Ctrl+T` and navigate workaround, behind a config flag until proven.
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
