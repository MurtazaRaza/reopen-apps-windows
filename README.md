# Reopener

Brings back your open windows after a Windows 11 reboot: same apps, same virtual desktops, same
positions, same documents. See [docs/SPEC.md](docs/SPEC.md) for the design and
[docs/PLAN.md](docs/PLAN.md) for the build order.

Status: milestones M0 to M7 are built, and part of M8: save the layout, reopen closed apps,
put every window back in place and on its virtual desktop, with special handling for File
Explorer (optionally with all its tabs), Chrome, Cursor and Unity; a tray icon, a confirm
dialog, a hotkey and a settings file. **Restarting,
shutting down and signing out have not been tried for real yet**; see the M6 and M7 checks
in [docs/PLAN.md](docs/PLAN.md).

## Build

Needs Visual Studio with the "Desktop development with C++" workload. Nothing else has to be
installed or on PATH.

```powershell
.\build.ps1 -Test
```

Output is `build\debug\reopener.exe`, the command line, and beside it `reopenerw.exe`, the
tray icon, which is also what runs at sign-in. Keep the two together. Use `-Config release`
for an optimised build.

## Use

### The tray icon

Run `reopenerw.exe`. Its menu, on the icon in the notification area:

- **Restart and reopen…**, **Shut down and reopen…**, **Sign out and reopen…**: a dialog
  shows what will come back and what will not; on **Restart** (or Shut down, Sign out) the
  layout is saved and Windows is asked to go.
- **Save layout now**, **Restore saved layout** (or **Cancel restore** while one runs).
- **Start with Windows**: keep the icon from every sign-in. Not needed for reopening.
- **Open settings file**, **Open log**, **Show last restore**, **Exit**.

While a restore runs, the icon fills as a ring; a notification sums up the result, and
clicking it shows the details. If a shutdown is cancelled, the icon says that nothing will be
reopened.

Start the tray from Explorer, the Start menu or **Start with Windows**, not from a terminal
inside another app such as Claude's: Windows can give such a terminal, and anything started
from it, a private copy of Reopener's data folder that the sign-in restore never reads.
`reopener status` says when that is the case, and `reopener restart` from there hands the
request to the running tray.

`reopenerw.exe restart` (or `shutdown`, `signout`) opens the same dialog, for a shortcut on
Start or the taskbar. With the tray running it is handed to the tray; without, a tray icon
appears for that one job.

### Settings

`%LOCALAPPDATA%\Reopener\config.json`, made from a template by **Open settings file**. Comments
are allowed. Changes take effect the next time the tray menu is opened.

```jsonc
{
  "hotkey": "Ctrl+Alt+R",          // opens the dialog from anywhere; empty: none (the default)
  "hotkeyAction": "restart",       // or "shutdown", "signout"
  "denyArgs": ["cookie"],          // more switches never to save, on top of tokens, passwords...
  "explorerTabs": true,            // reopen every Explorer tab, not only the one showing (off by default)
  "apps": [
    { "match": "Docker Desktop.exe", "exclude": true },  // never saved, started or moved
    { "match": "SourceTree.exe", "timeoutSeconds": 60, "settleSeconds": 5 },
    { "match": "myapp.exe", "launch": { "exe": "%LOCALAPPDATA%\\MyApp\\myapp.exe", "args": ["--restore"] } }
  ]
}
```

`match` is the program's file name, its full path or its app ID. A `launch` command replaces
what Reopener would start for that app; it is run once, when none of its windows are open.

### The command line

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
build\debug\reopener.exe restart --dry-run   # what would come back; changes nothing
build\debug\reopener.exe restart             # ask, save, restart Windows, reopen at sign-in
build\debug\reopener.exe restart --yes       # the same without asking
build\debug\reopener.exe shutdown            # the same, shutting down
build\debug\reopener.exe signout             # the same, signing out
build\debug\reopener.exe status              # is a layout waiting to be reopened?
```

These never force apps closed: an app with unsaved work holds the shutdown up as usual, and
if you cancel there, nothing is reopened later. The layout is reopened once, at the next
sign-in, and the result is written to `%LOCALAPPDATA%\Reopener\last-restore.txt`. No
standing autostart entry is needed; `reopener autostart on` (or **Start with Windows**) adds
one, to keep the tray icon.

`restore` starts an app only when none of its saved windows is open, waits up to 30 s for its
first window (`--timeout <seconds>` changes that), and reports any window that did not come
back. `Ctrl+C` stops it. Apps running as administrator are never started.

Four apps are handled specially:

- **File Explorer:** each missing window is opened on its folder, also while other Explorer
  windows are open. Only the tab that was showing comes back, unless `"explorerTabs": true`
  is set: then every tab comes back, with the one that was showing moved to the end, since
  Explorer always shows the tab added last. That uses an undocumented Explorer command.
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

`.\build.ps1 -Test` runs the unit tests. Eleven end-to-end checks open throwaway windows, close
or scramble them and restore them. None touches a window of yours, and each checks that.
Some need the screen unlocked: they send key presses or set focus.

| Script | What it uses |
|---|---|
| `tests\smoke\place-only.ps1` | plain test windows |
| `tests\smoke\desktops.ps1` | plain test windows; adds and removes a virtual desktop |
| `tests\smoke\relaunch.ps1` | plain test windows |
| `tests\smoke\late.ps1` | plain test windows, one slow and one that replaces its first window |
| `tests\smoke\explorer.ps1` | real Explorer windows on folders under `%TEMP%` |
| `tests\smoke\explorer-tabs.ps1` | one real Explorer window with three tabs on folders under `%TEMP%` |
| `tests\smoke\unity.ps1` | a stand-in program named `Unity.exe`, not Unity |
| `tests\smoke\cursor.ps1` | two extra windows in the Cursor that is running (they stay in its "recent" list) |
| `tests\smoke\chrome.ps1` | a second Chrome with its own data folder under `%TEMP%` |
| `tests\smoke\signin.ps1` | plain test windows; the restart flow with Windows not asked to restart |
| `tests\smoke\tray.ps1` | plain test windows and a test tray of its own; its menu, dialog, hotkey and cancel |

```powershell
.\tests\smoke\explorer.ps1
```

Each takes `-Exe build\release\reopener.exe` to test the release build. Several flip the screen
to another desktop and back.

Data lives in `%LOCALAPPDATA%\Reopener\` (`snapshot.json`, `config.json`, `last-restore.txt`,
`logs\`). Set `REOPENER_DATA_DIR` to use another folder; a tray started with it set is a
separate tray from the normal one.

## Third-party code

Vendored single headers under `third_party/`:

- [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 (MIT)
- [doctest](https://github.com/doctest/doctest) 2.4.12 (MIT)
