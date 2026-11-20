<#
.SYNOPSIS
  End-to-end check of the File Explorer adapter: closed folder windows are reopened.

.DESCRIPTION
  Makes four throwaway folders and opens an Explorer window on each (one normal, one on
  another virtual desktop, one minimised with a comma in its name, one whose folder is deleted
  after the save). Saves, closes them, and restores. Each window has to come back once, on
  its folder, in place; the deleted folder has to be reported and not opened; a second restore
  has to open nothing; a single closed window has to come back alone. Then does the same for
  This PC, a location that is not a path.

  Your own Explorer windows are not touched, and the script checks that they did not move.
  The screen flips to another desktop and back, and a desktop this script adds is removed.
  Exits 0 on pass, 1 on failure.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$tolerance = 8
$thisPc = '::{20D04FE0-3AEA-1069-A2D8-08002B30309D}'

Add-Type @'
using System;
using System.Runtime.InteropServices;
[ComImport, Guid("a5cd92ff-29be-454c-8d04-d82879fb3f1b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IExplorerSmokeManager {
    [PreserveSig] int IsWindowOnCurrentVirtualDesktop(IntPtr hwnd, out int onCurrent);
    [PreserveSig] int GetWindowDesktopId(IntPtr hwnd, out Guid id);
    [PreserveSig] int MoveWindowToDesktop(IntPtr hwnd, ref Guid id);
}
[ComImport, Guid("aa509086-5ca9-4c25-8f95-589d3c07b48a")]
public class ExplorerSmokeManagerClass { }
public static class ExplorerSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public static Guid DesktopOf(IntPtr h) {
        var manager = (IExplorerSmokeManager)new ExplorerSmokeManagerClass();
        Guid id;
        int hr = manager.GetWindowDesktopId(h, out id);
        return hr < 0 ? Guid.Empty : id;
    }
}
'@

[void][ExplorerSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10; $SW_SHOWMINNOACTIVE = 7; $WM_CLOSE = 0x10

function Get-Desktops {
    $key = Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops'
    $ids = @()
    $bytes = [byte[]]$key.VirtualDesktopIDs
    for ($i = 0; $i + 16 -le $bytes.Length; $i += 16) { $ids += [guid]::new([byte[]]$bytes[$i..($i + 15)]) }
    $current = if ($key.CurrentVirtualDesktop) { [guid]::new([byte[]]$key.CurrentVirtualDesktop) } else { $null }
    if ($ids.Count -eq 0 -and $current) { $ids = @($current) }
    [pscustomobject]@{ Ids = $ids; Current = $current }
}

function Get-Number([guid]$id) { [array]::IndexOf([guid[]](Get-Desktops).Ids, $id) + 1 }

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object ExplorerSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][ExplorerSmoke]::GetWindowPlacement($h, [ref]$p)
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

# Every Explorer tab the shell knows: which window it is in and which folder it shows.
function Get-ExplorerTabs {
    $shell = New-Object -ComObject Shell.Application
    $result = @()
    foreach ($w in @($shell.Windows())) {
        try { $result += [pscustomobject]@{ Hwnd = [IntPtr][long]$w.HWND; Path = [string]$w.Document.Folder.Self.Path } } catch { }
    }
    $result
}

function Get-WindowsOn([string]$Path) { @(Get-ExplorerTabs | Where-Object { $_.Path -eq $Path } | ForEach-Object { $_.Hwnd } | Select-Object -Unique) }

# Opened by path, the window belongs to the shell process, as one opened by hand does. Opened
# through explorer.exe it gets a process of its own. Both have to work.
function Open-Folder([string]$Path, [switch]$OwnProcess) {
    if ($OwnProcess) { Start-Process explorer.exe -ArgumentList "`"$Path`"" } else { Start-Process -FilePath $Path }
    if (-not (Wait-Until { (Get-WindowsOn $Path).Count -eq 1 } 15000)) { throw "no Explorer window appeared on $Path" }
    (Get-WindowsOn $Path)[0]
}

function Close-Window([IntPtr]$h) {
    [void][ExplorerSmoke]::PostMessage($h, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not (Wait-Until { -not [ExplorerSmoke]::IsWindow($h) } 5000)) { throw "an Explorer window did not close" }
}

function Close-TestWindows {
    foreach ($tab in @(Get-ExplorerTabs | Where-Object { $_.Path -like "$root*" })) {
        if ([ExplorerSmoke]::IsWindow($tab.Hwnd)) { Close-Window $tab.Hwnd }
    }
}

# The Explorer windows that are not ours, with where they are.
function Get-OtherWindows {
    $state = @{}
    foreach ($tab in @(Get-ExplorerTabs | Where-Object { $_.Path -notlike "$root*" -and $_.Path -ne $thisPc })) {
        $state["$($tab.Hwnd)"] = (Get-NormalRect $tab.Hwnd) -join ','
    }
    $state
}

$root = Join-Path $env:TEMP "ReopenerExplorer-$PID"
$names = [ordered]@{ A = 'ReopenerExplorer Alpha'; B = 'ReopenerExplorer Beta'; C = 'ReopenerExplorer Gamma, with comma'; D = 'ReopenerExplorer Delta' }
$paths = @{}
foreach ($key in $names.Keys) { $paths[$key] = Join-Path $root $names[$key] }
$snapshot = Join-Path $env:TEMP "reopener-explorer-$PID.json"
$failures = @()
$initial = Get-Desktops
$start = $initial.Current

# Compares the reopened windows with what was saved.
function Test-Layout([string]$Label) {
    $problems = @()
    foreach ($key in 'A', 'B', 'C') {
        $found = Get-WindowsOn $paths[$key]
        if ($found.Count -ne 1) { $problems += "$Label`: $($found.Count) windows on folder $key, expected 1"; continue }
        $h = $found[0]
        $diff = Get-MaxEdgeDiff (Get-NormalRect $h) $script:rects[$key]
        $desk = [ExplorerSmoke]::DesktopOf($h)
        $minimized = [ExplorerSmoke]::IsIconic($h)
        $ok = $diff -le $tolerance -and $desk -eq $script:want[$key] -and $minimized -eq ($key -eq 'C')
        Write-Host ("  {0}  off by {1} px, desktop {2} (wanted {3}), minimised {4}  {5}" -f $key, $diff, (Get-Number $desk), (Get-Number $script:want[$key]), $minimized, $(if ($ok) { 'ok' } else { 'WRONG' }))
        if ($diff -gt $tolerance) { $problems += "$Label`: window $key is $diff px off" }
        if ($desk -ne $script:want[$key]) { $problems += "$Label`: window $key is on the wrong desktop" }
        if ($minimized -ne ($key -eq 'C')) { $problems += "$Label`: window $key has the wrong show state" }
    }
    $problems
}

try {
    if (-not $start) { throw 'Windows does not report which desktop is on screen' }
    $status = Invoke-Reopener desktops
    if (-not ($status -match '^Method: internal')) {
        throw "the internal desktop method is not in use, nothing to test: $($status | Select-Object -First 1)"
    }
    $othersBefore = Get-OtherWindows
    $hadThisPc = (Get-WindowsOn $thisPc).Count -gt 0

    # --- Arrange -----------------------------------------------------------------------------
    foreach ($key in $names.Keys) { New-Item -ItemType Directory -Path $paths[$key] -Force | Out-Null }
    if ($initial.Ids.Count -lt 2) { Invoke-Reopener desktops create | Out-Null }
    $other = (Get-Desktops).Ids | Where-Object { $_ -ne $start } | Select-Object -First 1

    $handles = @{}
    foreach ($key in $names.Keys) { $handles[$key] = Open-Folder $paths[$key] -OwnProcess:($key -eq 'C') }
    [void][ExplorerSmoke]::SetWindowPos($handles.A, [IntPtr]::Zero, 200, 150, 1000, 700, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][ExplorerSmoke]::SetWindowPos($handles.B, [IntPtr]::Zero, 500, 300, 900, 650, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][ExplorerSmoke]::SetWindowPos($handles.C, [IntPtr]::Zero, 300, 250, 950, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][ExplorerSmoke]::SetWindowPos($handles.D, [IntPtr]::Zero, 350, 200, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Milliseconds 300
    [void][ExplorerSmoke]::ShowWindow($handles.C, $SW_SHOWMINNOACTIVE)
    Invoke-Reopener desktops move $names.B (Get-Number $other) | Out-Null
    Start-Sleep -Milliseconds 400

    $want = @{ A = $start; B = $other; C = $start }
    $rects = @{}
    foreach ($key in 'A', 'B', 'C') { $rects[$key] = Get-NormalRect $handles[$key] }
    if ([ExplorerSmoke]::DesktopOf($handles.B) -ne $other) { throw 'setup: window B is not on the other desktop' }

    Invoke-Reopener save --file $snapshot | Out-Null

    # The snapshot has to hold each window's folder.
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $saved = @($json.apps | Where-Object { $_.adapter -eq 'explorer' } | ForEach-Object { $_.windows })
    foreach ($key in $names.Keys) {
        $record = @($saved | Where-Object { $_.adapterData.tabs -contains $paths[$key] })
        if ($record.Count -ne 1) { $failures += "the snapshot holds $($record.Count) windows on folder $key, expected 1" }
    }

    Close-TestWindows
    Remove-Item $paths.D -Recurse -Force

    # --- Dry run must open nothing -----------------------------------------------------------
    $dry = Invoke-Reopener restore --dry-run --only ReopenerExplorer --file $snapshot
    if (-not ($dry -match 'to open 3 window\(s\)')) { $failures += "dry run did not report 3 windows to open: $($dry | Select-Object -Last 6)" }
    if (-not ($dry -match 'folder is not available')) { $failures += 'dry run did not report the deleted folder' }
    Start-Sleep -Milliseconds 500
    if (@(Get-ExplorerTabs | Where-Object { $_.Path -like "$root*" }).Count -ne 0) { $failures += 'dry run opened something' }

    # --- Restore: each folder comes back once, in place --------------------------------------
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $out = & $Exe restore --only ReopenerExplorer --file $snapshot
    $exit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    Write-Host "  restore took $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    if ($exit -ne 0) { $failures += "restore exited with $exit" }
    if (-not ($out -match '3 reopened')) { $failures += 'restore did not report 3 windows reopened' }
    if (-not ($out -match 'folder is not available')) { $failures += 'restore did not report the deleted folder' }
    $failures += Test-Layout 'restore'
    if ((Get-WindowsOn $paths.D).Count -ne 0) { $failures += 'a window was opened for the deleted folder' }
    $stray = @(Get-ExplorerTabs | Where-Object { $_.Path -notlike "$root*" -and $_.Path -ne $thisPc -and -not $othersBefore.ContainsKey("$($_.Hwnd)") })
    if ($stray.Count -ne 0) { $failures += "restore opened $($stray.Count) window(s) on other folders: $($stray.Path -join ', ')" }
    if ((Get-Desktops).Current -ne $start) { $failures += 'a filtered restore left the screen on another desktop' }

    # --- A second restore opens nothing ------------------------------------------------------
    $again = Invoke-Reopener restore --only ReopenerExplorer --file $snapshot
    if ($again -match 'Started') { $failures += 'second restore started something' }
    if (-not ($again -match '0 moved, 3 already in place')) { $failures += "second restore was not a no-op: $($again | Select-Object -Last 1)" }

    # --- One closed window comes back alone ---------------------------------------------------
    $keepB = (Get-WindowsOn $paths.B)[0]
    Close-Window (Get-WindowsOn $paths.A)[0]
    $one = Invoke-Reopener restore --only ReopenerExplorer --file $snapshot
    if (-not ($one -match '1 reopened')) { $failures += "restore after closing one window: $($one | Select-Object -Last 2)" }
    Write-Host '  after closing A alone:'
    $failures += Test-Layout 'single reopen'
    if ((Get-WindowsOn $paths.B)[0] -ne $keepB) { $failures += 'window B was replaced although it was open' }

    # --- A location that is not a path --------------------------------------------------------
    if ($hadThisPc) {
        Write-Host '  This PC: skipped, you have a This PC window open'
    } else {
        Start-Process explorer.exe -ArgumentList 'shell:MyComputerFolder'
        if (-not (Wait-Until { (Get-WindowsOn $thisPc).Count -eq 1 } 15000)) { throw 'no This PC window appeared' }
        $pc = (Get-WindowsOn $thisPc)[0]
        [void][ExplorerSmoke]::SetWindowPos($pc, [IntPtr]::Zero, 260, 180, 980, 640, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
        Start-Sleep -Milliseconds 300
        $pcRect = Get-NormalRect $pc
        Invoke-Reopener save --file $snapshot | Out-Null
        Close-Window $pc
        $pcOut = Invoke-Reopener restore --only 'This PC' --file $snapshot
        $back = Get-WindowsOn $thisPc
        if ($back.Count -ne 1) {
            $failures += "This PC: $($back.Count) windows after restore, expected 1: $($pcOut | Select-Object -Last 2)"
        } else {
            $diff = Get-MaxEdgeDiff (Get-NormalRect $back[0]) $pcRect
            Write-Host "  This PC: reopened, off by $diff px"
            if ($diff -gt $tolerance) { $failures += "This PC came back $diff px off" }
        }
    }

    # --- Your own windows stayed put -----------------------------------------------------------
    $othersAfter = Get-OtherWindows
    foreach ($h in $othersBefore.Keys) {
        if (-not $othersAfter.ContainsKey($h)) { $failures += 'one of your own Explorer windows is gone' }
        elseif ($othersAfter[$h] -ne $othersBefore[$h]) { $failures += "one of your own Explorer windows moved: $($othersBefore[$h]) -> $($othersAfter[$h])" }
    }
    Write-Host "  your own Explorer windows: $($othersBefore.Count) before, $($othersAfter.Count) after"
}
catch {
    $failures += "$_"
}
finally {
    try {
        Close-TestWindows
        if (-not $hadThisPc) { foreach ($h in @(Get-WindowsOn $thisPc)) { Close-Window $h } }
    } catch { $failures += "cleanup: $_" }
    Remove-Item $snapshot -ErrorAction SilentlyContinue
    Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue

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
