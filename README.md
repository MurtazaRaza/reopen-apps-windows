# Reopener

Brings back your open windows after a Windows 11 reboot: same apps, same virtual desktops, same
positions, same documents. See [docs/SPEC.md](docs/SPEC.md) for the design and
[docs/PLAN.md](docs/PLAN.md) for the build order.

Status: capture works, and `restore` starts the saved apps that are closed and puts every
window back in place, including onto the virtual desktop it was on (milestones M0 to M4).
Not built yet: restoring documents for File Explorer, Chrome, Cursor and Unity, and the reboot
flow. Explorer windows and Unity editors are placed when open but not reopened.

## Build

Needs Visual Studio with the "Desktop development with C++" workload. Nothing else has to be
installed or on PATH.

```powershell
.\build.ps1 -Test
```

Output is `build\debug\reopener.exe`. Use `-Config release` for an optimised build.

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

`restore` starts an app only when none of its saved windows is open, waits up to 30 s for its
first window (`--timeout <seconds>` changes that), and reports any window that did not come
back. `Ctrl+C` stops it. Apps running as administrator are never started.

An unfiltered `restore` also switches the screen to the desktop that was showing when the
layout was saved. With `--only` the screen stays where it is.

Moving windows between virtual desktops uses undocumented Windows interfaces, checked at start-up.
If a Windows update changes them, Reopener falls back to keyboard shortcuts, which can switch and
add desktops but cannot move a window that is already open. `--desktop-method keyboard` or
`none` forces that choice.

## Test

`.\build.ps1 -Test` runs the unit tests. Three end-to-end checks open throwaway windows,
scramble or close them and restore them; they touch no other window:

```powershell
.\tests\smoke\place-only.ps1
```

```powershell
.\tests\smoke\desktops.ps1
```

```powershell
.\tests\smoke\relaunch.ps1
```

The last two flip the screen to another desktop and back; `desktops.ps1` also adds and removes
a virtual desktop.

Data lives in `%LOCALAPPDATA%\Reopener\` (`snapshot.json`, `logs\`). Set `REOPENER_DATA_DIR` to
use another folder.

## Third-party code

Vendored single headers under `third_party/`:

- [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 (MIT)
- [doctest](https://github.com/doctest/doctest) 2.4.12 (MIT)
