# Reopener

Brings back your open windows after a Windows 11 reboot: same apps, same virtual desktops, same
positions, same documents. See [docs/SPEC.md](docs/SPEC.md) for the design and
[docs/PLAN.md](docs/PLAN.md) for the build order.

Status: everything works from the command line (milestones M0 to M6): save the layout,
reopen closed apps, put every window back in place and on its virtual desktop, with special
handling for File Explorer, Chrome, Cursor and Unity. `reopener restart`, `shutdown` and
`signout` are built but **have not been tried for real yet**; see the M6 checks in
[docs/PLAN.md](docs/PLAN.md). Not built yet: the tray icon and the confirm dialog.

## Build

Needs Visual Studio with the "Desktop development with C++" workload. Nothing else has to be
installed or on PATH.

```powershell
.\build.ps1 -Test
```

Output is `build\debug\reopener.exe`, and beside it `reopenerw.exe`, the same program without
a console window, which is what runs at sign-in. Keep the two together. Use `-Config release`
for an optimised build.

## Use

```powershell
build\debug\reopener.exe save      # capture the current layout
build\debug\reopener.exe list      # show what was captured
build\debug\reopener.exe windows   # debug: every top-level window and why it was kept or dropped

build\debug\reopener.exe restore --dry-run        # show what would be started and moved
build\debug\reopener.exe restore                  # reopen closed apps, put every window back
build\debug\reopener.exe restore --only chrome    # only matching windows and their apps
build\debug\reopener.exe restore --place-only     # start nothing, only move open windows

build\debug\reopener.exe desktops  # debug: virtual desktops and the method used to change them
```

To take the layout through a restart:

```powershell
build\debug\reopener.exe restart --dry-run   # what would be saved; changes nothing
build\debug\reopener.exe restart             # save, restart Windows, reopen at sign-in
build\debug\reopener.exe shutdown            # the same, shutting down
build\debug\reopener.exe signout             # the same, signing out
build\debug\reopener.exe status              # is a layout waiting to be reopened?
```

These never force apps closed: an app with unsaved work holds the shutdown up as usual, and
if you cancel there, nothing is reopened later. The layout is reopened once, at the next
sign-in, and the result is written to `%LOCALAPPDATA%\Reopener\last-restore.txt`. No
standing autostart entry is needed; `reopener autostart on` adds one anyway.

`restore` starts an app only when none of its saved windows is open, waits up to 30 s for its
first window (`--timeout <seconds>` changes that), and reports any window that did not come
back. `Ctrl+C` stops it. Apps running as administrator are never started.

Four apps are handled specially:

- **File Explorer:** each missing window is opened on its folder, also while other Explorer
  windows are open. Only the active tab of a window comes back.
- **Chrome:** started once with `--restore-last-session`, which brings back its windows and
  tabs. Chrome can only do this when it is closed, and with several profiles only when its
  profile picker is not set to show at start-up.
- **Cursor:** a closed Cursor is started and reopens its own windows; a single missing window
  is opened on its folder in the running Cursor.
- **Unity:** each editor is started on its project, with none of the Unity Hub's arguments.
  The wait for an editor is 10 minutes.

An unfiltered `restore` also switches the screen to the desktop that was showing when the
layout was saved. With `--only` the screen stays where it is.

Moving windows between virtual desktops uses undocumented Windows interfaces, checked at start-up.
If a Windows update changes them, Reopener falls back to keyboard shortcuts, which can switch and
add desktops but cannot move a window that is already open. `--desktop-method keyboard` or
`none` forces that choice.

## Test

`.\build.ps1 -Test` runs the unit tests. Eight end-to-end checks open throwaway windows, close
or scramble them and restore them. None touches a window of yours, and each checks that.

| Script | What it uses |
|---|---|
| `tests\smoke\place-only.ps1` | plain test windows |
| `tests\smoke\desktops.ps1` | plain test windows; adds and removes a virtual desktop |
| `tests\smoke\relaunch.ps1` | plain test windows |
| `tests\smoke\explorer.ps1` | real Explorer windows on folders under `%TEMP%` |
| `tests\smoke\unity.ps1` | a stand-in program named `Unity.exe`, not Unity |
| `tests\smoke\cursor.ps1` | two extra windows in the Cursor that is running (they stay in its "recent" list) |
| `tests\smoke\chrome.ps1` | a second Chrome with its own data folder under `%TEMP%` |
| `tests\smoke\signin.ps1` | plain test windows; the restart flow with Windows not asked to restart |

```powershell
.\tests\smoke\explorer.ps1
```

Each takes `-Exe build\release\reopener.exe` to test the release build. Several flip the screen
to another desktop and back.

Data lives in `%LOCALAPPDATA%\Reopener\` (`snapshot.json`, `logs\`). Set `REOPENER_DATA_DIR` to
use another folder.

## Third-party code

Vendored single headers under `third_party/`:

- [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 (MIT)
- [doctest](https://github.com/doctest/doctest) 2.4.12 (MIT)
