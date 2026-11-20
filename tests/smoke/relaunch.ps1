<#
.SYNOPSIS
  End-to-end check of the full 'reopener restore': closed apps are started again.

.DESCRIPTION
  Opens three throwaway windows, each its own process (one normal, one minimised, one on
  another virtual desktop), saves the layout and closes them. The restore has to start each
  one exactly once and put it back in place. Then checks that a second restore starts nothing,
  that a single closed app is started alone, that the keyboard method starts an app on its own
  desktop, and that an app which shows no window, or whose program is gone, is reported as a
  failure.

  Your own windows are not touched: every restore is filtered to the test windows. The screen
  flips to another desktop and back once, and a desktop this script adds is removed again.
  Exits 0 on pass, 1 on failure.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$tolerance = 8

Add-Type @'
using System;
using System.Runtime.InteropServices;
[ComImport, Guid("a5cd92ff-29be-454c-8d04-d82879fb3f1b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface ILaunchSmokeManager {
    [PreserveSig] int IsWindowOnCurrentVirtualDesktop(IntPtr hwnd, out int onCurrent);
    [PreserveSig] int GetWindowDesktopId(IntPtr hwnd, out Guid id);
    [PreserveSig] int MoveWindowToDesktop(IntPtr hwnd, ref Guid id);
}
[ComImport, Guid("aa509086-5ca9-4c25-8f95-589d3c07b48a")]
public class LaunchSmokeManagerClass { }
public static class LaunchSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    public static Guid DesktopOf(IntPtr h) {
        var manager = (ILaunchSmokeManager)new LaunchSmokeManagerClass();
        Guid id;
        int hr = manager.GetWindowDesktopId(h, out id);
        return hr < 0 ? Guid.Empty : id;
    }
}
'@

[void][LaunchSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10; $SW_SHOWMINNOACTIVE = 7

function Get-Desktops {
    $key = Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops'
    $ids = @()
    $bytes = [byte[]]$key.VirtualDesktopIDs
    for ($i = 0; $i + 16 -le $bytes.Length; $i += 16) { $ids += [guid]::new([byte[]]$bytes[$i..($i + 15)]) }
    $current = if ($key.CurrentVirtualDesktop) { [guid]::new([byte[]]$key.CurrentVirtualDesktop) } else { $null }
    if ($ids.Count -eq 0 -and $current) { $ids = @($current) }
    [pscustomobject]@{ Ids = $ids; Current = $current }
}

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 50
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object LaunchSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][LaunchSmoke]::GetWindowPlacement($h, [ref]$p)
    @($p.normal.L, $p.normal.T, $p.normal.R, $p.normal.B)
}

function Get-MaxEdgeDiff($a, $b) {
    $max = 0
    for ($i = 0; $i -lt 4; $i++) { $d = [math]::Abs($a[$i] - $b[$i]); if ($d -gt $max) { $max = $d } }
    $max
}

function Invoke-Reopener {
    $out = & $Exe @args
    if ($LASTEXITCODE -ne 0) { throw "reopener $($args -join ' ') exited with $LASTEXITCODE`n$($out -join "`n")" }
    $out
}

function Get-Number([guid]$id) { [array]::IndexOf([guid[]](Get-Desktops).Ids, $id) + 1 }

# The test processes that are showing a window right now, whoever started them.
function Get-TestProcesses([string]$Name = '*') {
    @(Get-Process powershell -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -like "ReopenerLaunch $Name" })
}

function Close-Test([string]$Name = '*') {
    foreach ($p in Get-TestProcesses $Name) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    if (-not (Wait-Until { (Get-TestProcesses $Name).Count -eq 0 } 5000)) { throw "test window $Name did not close" }
}

$child = Join-Path $PSScriptRoot 'test-window.ps1'
$snapshot = Join-Path $env:TEMP "reopener-launch-$PID.json"
$ghostSnapshot = Join-Path $env:TEMP "reopener-launch-ghost-$PID.json"
$failures = @()
$initial = Get-Desktops
$start = $initial.Current

# Compares the live test windows with what was saved.
function Test-Layout([string]$Label) {
    $problems = @()
    foreach ($name in 'A', 'B', 'C') {
        $found = Get-TestProcesses $name
        if ($found.Count -ne 1) { $problems += "$Label`: $($found.Count) windows named $name, expected 1"; continue }
        $h = $found[0].MainWindowHandle
        $diff = Get-MaxEdgeDiff (Get-NormalRect $h) $script:rects[$name]
        $desk = [LaunchSmoke]::DesktopOf($h)
        $minimized = [LaunchSmoke]::IsIconic($h)
        $ok = $diff -le $tolerance -and $desk -eq $script:want[$name] -and $minimized -eq ($name -eq 'B')
        Write-Host ("  {0}  off by {1} px, desktop {2} (wanted {3}), minimised {4}  {5}" -f $name, $diff, (Get-Number $desk), (Get-Number $script:want[$name]), $minimized, $(if ($ok) { 'ok' } else { 'WRONG' }))
        if ($diff -gt $tolerance) { $problems += "$Label`: window $name is $diff px off" }
        if ($desk -ne $script:want[$name]) { $problems += "$Label`: window $name is on the wrong desktop" }
        if ($minimized -ne ($name -eq 'B')) { $problems += "$Label`: window $name has the wrong show state" }
    }
    $problems
}

try {
    if (-not $start) { throw 'Windows does not report which desktop is on screen' }
    $status = Invoke-Reopener desktops
    if (-not ($status -match '^Method: internal')) {
        throw "the internal desktop method is not in use, nothing to test: $($status | Select-Object -First 1)"
    }
    if ((Get-TestProcesses).Count -gt 0) { throw 'test windows from an earlier run are still open' }

    # --- Arrange -----------------------------------------------------------------------------
    if ($initial.Ids.Count -lt 2) { Invoke-Reopener desktops create | Out-Null }
    $other = (Get-Desktops).Ids | Where-Object { $_ -ne $start } | Select-Object -First 1

    foreach ($name in 'A', 'B', 'C') {
        Start-Process powershell -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerLaunch $name`"")
    }
    foreach ($name in 'A', 'B', 'C') {
        if (-not (Wait-Until { (Get-TestProcesses $name).Count -eq 1 } 20000)) { throw "test window $name did not appear" }
    }
    $handles = @{}
    foreach ($name in 'A', 'B', 'C') { $handles[$name] = (Get-TestProcesses $name)[0].MainWindowHandle }
    [void][LaunchSmoke]::SetWindowPos($handles.A, [IntPtr]::Zero, 200, 150, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][LaunchSmoke]::SetWindowPos($handles.B, [IntPtr]::Zero, 500, 300, 800, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][LaunchSmoke]::SetWindowPos($handles.C, [IntPtr]::Zero, 300, 250, 700, 500, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Milliseconds 200
    [void][LaunchSmoke]::ShowWindow($handles.B, $SW_SHOWMINNOACTIVE)
    Invoke-Reopener desktops move 'ReopenerLaunch C' (Get-Number $other) | Out-Null
    Start-Sleep -Milliseconds 300

    $want = @{ A = $start; B = $start; C = $other }
    $rects = @{}
    foreach ($name in 'A', 'B', 'C') { $rects[$name] = Get-NormalRect $handles[$name] }
    if ([LaunchSmoke]::DesktopOf($handles.C) -ne $other) { throw 'setup: window C is not on the other desktop' }

    Invoke-Reopener save --file $snapshot | Out-Null
    Close-Test

    # --- Dry run must start nothing ----------------------------------------------------------
    $dry = Invoke-Reopener restore --dry-run --only ReopenerLaunch --file $snapshot
    if (-not ($dry -match '3 app\(s\) would be started, to open 3 window\(s\)')) { $failures += "dry run did not report 3 apps to start: $($dry | Select-Object -Last 5)" }
    Start-Sleep -Milliseconds 500
    if ((Get-TestProcesses).Count -ne 0) { $failures += 'dry run started something' }

    # --- Restore: each app comes back once, in place -----------------------------------------
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $out = & $Exe restore --only ReopenerLaunch --file $snapshot
    $exit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    Write-Host "  restore took $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    if ($exit -ne 0) { $failures += "restore exited with $exit" }
    if (-not ($out -match 'Started 3 app\(s\)')) { $failures += 'restore did not report 3 apps started' }
    if (-not ($out -match '3 reopened')) { $failures += 'restore did not report 3 windows reopened' }
    $failures += Test-Layout 'restore'
    if ((Get-Desktops).Current -ne $start) { $failures += 'a filtered restore left the screen on another desktop' }

    # --- A second restore starts nothing -----------------------------------------------------
    $again = Invoke-Reopener restore --only ReopenerLaunch --file $snapshot
    if ($again -match 'Started') { $failures += 'second restore started something' }
    if (-not ($again -match '0 moved, 3 already in place')) { $failures += "second restore was not a no-op: $($again | Select-Object -Last 1)" }
    if ((Get-TestProcesses).Count -ne 3) { $failures += "second restore left $((Get-TestProcesses).Count) test windows, expected 3" }

    # --- One closed app is started alone ------------------------------------------------------
    Close-Test 'A'
    $one = Invoke-Reopener restore --only ReopenerLaunch --file $snapshot
    if (-not ($one -match 'Started 1 app\(s\)')) { $failures += "restore after closing one app: $($one | Select-Object -Last 2)" }
    Write-Host '  after closing A alone:'
    $failures += Test-Layout 'single relaunch'

    # --- Keyboard method: the app is started with its desktop on screen ------------------------
    Close-Test 'C'
    $kb = & $Exe restore --only ReopenerLaunch --file $snapshot --desktop-method keyboard
    $kbExit = $LASTEXITCODE
    if ($kbExit -ne 0) { $failures += "keyboard-method restore exited with $kbExit`: $($kb | Select-Object -Last 3)" }
    Write-Host '  keyboard method, after closing C:'
    $failures += Test-Layout 'keyboard method'
    if (-not (Wait-Until { (Get-Desktops).Current -eq $start })) { $failures += 'keyboard-method restore did not return the screen to the starting desktop' }

    # --- An app that shows no window, and one whose program is gone ----------------------------
    # Any open window of the same program counts as that app being open, so close them first.
    Close-Test
    $json =Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $ghost = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -eq 'ReopenerLaunch A' }).Count -gt 0 })[0]
    $ghost.windows[0].title = 'ReopenerLaunch Ghost'
    $ghost.launch.args = @('-NoProfile', '-Command', 'exit')
    $json.apps = @($ghost)
    [IO.File]::WriteAllText($ghostSnapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $gone = & $Exe restore --only 'ReopenerLaunch Ghost' --file $ghostSnapshot --timeout 3
    $goneExit = $LASTEXITCODE
    Write-Host "  app with no window: exit $goneExit after $([int]$timer.Elapsed.TotalSeconds) s"
    if ($goneExit -ne 1) { $failures += "an app that showed no window gave exit $goneExit, expected 1" }
    if (-not ($gone -match 'did not appear')) { $failures += "an app that showed no window was not reported: $($gone | Select-Object -Last 3)" }
    if ($timer.Elapsed.TotalSeconds -gt 15) { $failures += '--timeout 3 was not honoured' }

    $ghost.exe = 'C:\ReopenerNoSuchFolder\ghost.exe'
    [IO.File]::WriteAllText($ghostSnapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
    $missing = & $Exe restore --only 'ReopenerLaunch Ghost' --file $ghostSnapshot --timeout 3
    $missingExit = $LASTEXITCODE
    Write-Host "  app whose program is gone: exit $missingExit"
    if ($missingExit -ne 1) { $failures += "a missing program gave exit $missingExit, expected 1" }
    if (-not ($missing -match 'program file is gone')) { $failures += "a missing program was not reported: $($missing | Select-Object -Last 3)" }
}
catch {
    $failures += "$_"
}
finally {
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Remove-Item $snapshot, $ghostSnapshot -ErrorAction SilentlyContinue

    try {
        if ($start -and (Get-Desktops).Current -ne $start) { & $Exe desktops switch (Get-Number $start) | Out-Null }
        foreach ($id in @((Get-Desktops).Ids | Where-Object { $initial.Ids -notcontains $_ })) {
            & $Exe desktops remove (Get-Number $id) | Out-Null
            [void](Wait-Until { (Get-Desktops).Ids -notcontains $id })
        }
    } catch { $failures += "cleanup: $_" }
    $final = Get-Desktops
    if ($final.Ids.Count -ne $initial.Ids.Count) { $failures += "cleanup: $($final.Ids.Count) desktops remain, started with $($initial.Ids.Count)" }
    if ($final.Current -ne $start) { $failures += 'cleanup: the screen is not on the starting desktop' }
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
