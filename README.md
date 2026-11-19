# Reopener

Brings back your open windows after a Windows 11 reboot: same apps, same virtual desktops, same
positions, same documents. See [docs/SPEC.md](docs/SPEC.md) for the design and
[docs/PLAN.md](docs/PLAN.md) for the build order.

Status: capture works (milestones M0 and M1). Restore is not built yet.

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
```

Data lives in `%LOCALAPPDATA%\Reopener\` (`snapshot.json`, `logs\`). Set `REOPENER_DATA_DIR` to
use another folder.

## Third-party code

Vendored single headers under `third_party/`:

- [nlohmann/json](https://github.com/nlohmann/json) 3.12.0 (MIT)
- [doctest](https://github.com/doctest/doctest) 2.4.12 (MIT)
