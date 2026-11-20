<#
.SYNOPSIS
  End-to-end check of the Cursor adapter against the Cursor that is running.

.DESCRIPTION
  Needs Cursor to be running; it is not started or closed. Opens two extra Cursor windows on
  throwaway folders, saves, closes one of them and restores. The closed window has to come
  back once, on its folder, in place, while the other one stays as it is. A second restore
  has to open nothing.

  Your own Cursor windows are not touched, and the script checks that they did not move.
  Side effect: the two throwaway folders show up in Cursor's "recent" list.
  Exits 0 on pass, 1 on failure, 2 when Cursor is not running.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$tolerance = 8

Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class CursorSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    // Visible top-level windows of Cursor's window class whose title ends in "Cursor".
    public static Dictionary<IntPtr, string> CursorWindows() {
        var found = new Dictionary<IntPtr, string>();
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            var cls = new StringBuilder(64);
            GetClassName(h, cls, 64);
            if (cls.ToString() != "Chrome_WidgetWin_1") return true;
            var title = new StringBuilder(512);
            GetWindowText(h, title, 512);
            if (title.ToString().EndsWith("Cursor")) found[h] = title.ToString();
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@

[void][CursorSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10; $SW_MINIMIZE = 6; $SW_RESTORE = 9; $WM_CLOSE = 0x10

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object CursorSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][CursorSmoke]::GetWindowPlacement($h, [ref]$p)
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

function Get-TestWindows([string]$Name = '') {
    $all = [CursorSmoke]::CursorWindows()
    @($all.Keys | Where-Object { $all[$_] -like "*ReopenerCursor $Name*" })
}

function Get-OwnWindows {
    $all = [CursorSmoke]::CursorWindows()
    $state = @{}
    foreach ($h in @($all.Keys | Where-Object { $all[$_] -notlike '*ReopenerCursor*' })) { $state["$h"] = (Get-NormalRect $h) -join ',' }
    $state
}

function Close-Window([IntPtr]$h) {
    [void][CursorSmoke]::PostMessage($h, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not (Wait-Until { -not [CursorSmoke]::IsWindow($h) } 10000)) { throw 'a Cursor window did not close' }
}

$cursor = @(Get-Process Cursor -ErrorAction SilentlyContinue | Where-Object { $_.Path } | Select-Object -First 1)
if ($cursor.Count -eq 0) {
    Write-Host 'SKIPPED: Cursor is not running. Start it and run this again.'
    exit 2
}
$cursorExe = $cursor[0].Path

$root = Join-Path $env:TEMP "ReopenerCursor-$PID"
$folders = @{ A = (Join-Path $root 'ReopenerCursor Alpha'); B = (Join-Path $root 'ReopenerCursor Beta') }
$snapshot = Join-Path $env:TEMP "reopener-cursor-$PID.json"
$storage = Join-Path $env:APPDATA 'Cursor\User\globalStorage\storage.json'
$failures = @()

try {
    if ((Get-TestWindows).Count -gt 0) { throw 'test windows from an earlier run are still open' }
    $ownBefore = Get-OwnWindows

    # --- Arrange -----------------------------------------------------------------------------
    foreach ($key in 'A', 'B') {
        New-Item -ItemType Directory -Path $folders[$key] -Force | Out-Null
        Start-Process $cursorExe -ArgumentList @('--new-window', "`"$($folders[$key])`"")
    }
    if (-not (Wait-Until { (Get-TestWindows 'Alpha').Count -eq 1 -and (Get-TestWindows 'Beta').Count -eq 1 } 30000)) {
        throw 'the two test windows did not appear in Cursor'
    }
    Start-Sleep -Seconds 2   # let them finish loading before they are moved
    $a = (Get-TestWindows 'Alpha')[0]; $b = (Get-TestWindows 'Beta')[0]

    # Cursor writes its window list when a window loses focus. Minimising does that.
    foreach ($h in $a, $b) { [void][CursorSmoke]::ShowWindow($h, $SW_MINIMIZE) }
    Start-Sleep -Milliseconds 500
    foreach ($h in $a, $b) { [void][CursorSmoke]::ShowWindow($h, $SW_RESTORE) }
    [void][CursorSmoke]::SetWindowPos($a, [IntPtr]::Zero, 240, 170, 1100, 700, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][CursorSmoke]::SetWindowPos($b, [IntPtr]::Zero, 560, 330, 1000, 650, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    $listed = Wait-Until { $t = Get-Content $storage -Raw; $t -match 'ReopenerCursor%20Alpha' -and $t -match 'ReopenerCursor%20Beta' } 15000
    Write-Host "  Cursor's own window list names the test folders: $listed"
    if (-not $listed) { $failures += "Cursor did not write the new windows to its window list within 15 s" }
    Start-Sleep -Milliseconds 500
    $rects = @{ A = (Get-NormalRect $a); B = (Get-NormalRect $b) }

    Invoke-Reopener save --file $snapshot | Out-Null

    # --- The snapshot knows each window's folder ---------------------------------------------
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $app = @($json.apps | Where-Object { $_.adapter -eq 'cursor' })
    if ($app.Count -ne 1) { throw "the snapshot holds $($app.Count) Cursor apps, expected 1" }
    foreach ($key in 'A', 'B') {
        $record = @($app[0].windows | Where-Object { $_.adapterData.path -eq $folders[$key] })
        if ($record.Count -ne 1) { $failures += "the snapshot holds $($record.Count) windows on folder $key, expected 1" }
    }
    $known = @($app[0].windows | Where-Object { $_.adapterData.path }).Count
    Write-Host "  folders known for $known of $($app[0].windows.Count) Cursor windows"
    if ($app[0].launch.args.Count -ne 0) { $failures += "Cursor's own arguments were saved: $($app[0].launch.args -join ' ')" }

    # --- Close one window and bring it back ----------------------------------------------------
    Close-Window $a
    $dry = Invoke-Reopener restore --dry-run --only ReopenerCursor --file $snapshot
    if (-not ($dry -match 'to open 1 window\(s\)')) { $failures += "dry run did not report 1 window to open: $($dry | Select-Object -Last 4)" }
    if (-not ($dry -match '--new-window')) { $failures += 'dry run does not show the folder being opened in a new window' }
    Start-Sleep -Milliseconds 500
    if ((Get-TestWindows 'Alpha').Count -ne 0) { $failures += 'dry run opened something' }

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $out = & $Exe restore --only ReopenerCursor --file $snapshot
    $exit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    Write-Host "  restore took $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    if ($exit -ne 0) { $failures += "restore exited with $exit" }
    if (-not ($out -match '1 reopened')) { $failures += 'restore did not report 1 window reopened' }

    # A new Cursor window is called just "Cursor" until its folder has loaded.
    [void](Wait-Until { (Get-TestWindows 'Alpha').Count -ge 1 } 15000)
    $back = Get-TestWindows 'Alpha'
    if ($back.Count -ne 1) {
        $failures += "$($back.Count) windows on folder A after restore, expected 1"
    } else {
        Start-Sleep -Seconds 2   # Cursor may still be applying its own remembered position
        $diff = Get-MaxEdgeDiff (Get-NormalRect $back[0]) $rects.A
        Write-Host "  A  reopened, off by $diff px (checked 2 s after the restore finished)"
        if ($diff -gt $tolerance) { $failures += "window A came back $diff px off" }
    }
    $beta = Get-TestWindows 'Beta'
    if ($beta.Count -ne 1 -or $beta[0] -ne $b) { $failures += 'window B was replaced or doubled although it was open' }
    elseif ((Get-MaxEdgeDiff (Get-NormalRect $b) $rects.B) -gt $tolerance) { $failures += 'window B moved' }

    # --- A second restore opens nothing ------------------------------------------------------
    $again = Invoke-Reopener restore --only ReopenerCursor --file $snapshot
    if ($again -match 'Started') { $failures += 'second restore started something' }
    if ((Get-TestWindows).Count -ne 2) { $failures += "second restore left $((Get-TestWindows).Count) test windows, expected 2" }

    # --- Your own windows stayed put -----------------------------------------------------------
    $ownAfter = Get-OwnWindows
    foreach ($h in $ownBefore.Keys) {
        if (-not $ownAfter.ContainsKey($h)) { $failures += 'one of your own Cursor windows is gone' }
        elseif ($ownAfter[$h] -ne $ownBefore[$h]) { $failures += "one of your own Cursor windows moved: $($ownBefore[$h]) -> $($ownAfter[$h])" }
    }
    Write-Host "  your own Cursor windows: $($ownBefore.Count) before, $($ownAfter.Count) after"
}
catch {
    $failures += "$_"
}
finally {
    foreach ($h in Get-TestWindows) { try { Close-Window $h } catch { $failures += "cleanup: $_" } }
    Remove-Item $snapshot -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
    Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
