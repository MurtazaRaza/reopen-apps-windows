<#
.SYNOPSIS
  End-to-end check of 'reopener restore --place-only' against real windows.

.DESCRIPTION
  Opens four throwaway windows (normal, normal, minimised, maximised), saves the layout,
  scrambles position, size, show state and stacking order, restores, and verifies each window
  is back within 8 px. Touches no other windows: the restore is filtered to the test windows.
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
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class SmokeNative {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
    // Windows only lets the process that received the last input change the foreground window;
    // a zero-distance mouse move makes that this process.
    public static bool Focus(IntPtr h) {
        SetForegroundWindow(h);
        if (GetForegroundWindow() == h) return true;
        mouse_event(0x0001, 0, 0, 0, UIntPtr.Zero);
        SetForegroundWindow(h);
        return GetForegroundWindow() == h;
    }
    public static List<IntPtr> ZOrder() {
        var list = new List<IntPtr>();
        EnumWindows((h, l) => { list.Add(h); return true; }, IntPtr.Zero);
        return list;
    }
}
'@

# Work in physical pixels, like reopener does.
[void][SmokeNative]::SetThreadDpiAwarenessContext([IntPtr](-4))

$SW_MAXIMIZE = 3; $SW_SHOWNOACTIVATE = 4; $SW_SHOWMINNOACTIVE = 7; $SW_RESTORE = 9
$SWP_NOSIZE = 0x1; $SWP_NOMOVE = 0x2; $SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10

function Get-State([IntPtr]$h) {
    $p = New-Object SmokeNative+WINDOWPLACEMENT
    $p.length = 44
    [void][SmokeNative]::GetWindowPlacement($h, [ref]$p)
    $r = New-Object SmokeNative+RECT
    [void][SmokeNative]::GetWindowRect($h, [ref]$r)
    $show = if ([SmokeNative]::IsIconic($h)) { 'minimized' } elseif ([SmokeNative]::IsZoomed($h)) { 'maximized' } else { 'normal' }
    [pscustomobject]@{
        Show   = $show
        Normal = @($p.normal.L, $p.normal.T, $p.normal.R, $p.normal.B)
        Rect   = @($r.L, $r.T, $r.R, $r.B)
    }
}

function Get-MaxEdgeDiff($a, $b) {
    $max = 0
    for ($i = 0; $i -lt 4; $i++) { $d = [math]::Abs($a[$i] - $b[$i]); if ($d -gt $max) { $max = $d } }
    $max
}

function Get-RelativeOrder($handles) {
    $z = [SmokeNative]::ZOrder()
    ($handles.GetEnumerator() | Sort-Object { $z.IndexOf($_.Value) } | ForEach-Object { $_.Key }) -join ''
}

# Name of the test window that has focus, or '' when focus is elsewhere.
function Get-FocusedName($handles) {
    $fg = [SmokeNative]::GetForegroundWindow()
    $hit = $handles.GetEnumerator() | Where-Object { $_.Value -eq $fg } | Select-Object -First 1
    if ($hit) { $hit.Key } else { '' }
}

$child = Join-Path $PSScriptRoot 'test-window.ps1'
$snapshot = Join-Path $env:TEMP "reopener-smoke-$PID.json"
$procs = @{}
$failures = @()

try {
    # --- Arrange -----------------------------------------------------------------------------
    foreach ($name in 'A', 'B', 'C', 'D') {
        # Hide the console through powershell's own switch. Start-Process -WindowStyle Hidden
        # would also hide the form, because the first window a process shows inherits it.
        $procs[$name] = Start-Process powershell -PassThru -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerSmoke $name`"")
    }
    $handles = [ordered]@{}
    $deadline = (Get-Date).AddSeconds(20)
    foreach ($name in 'A', 'B', 'C', 'D') {
        while ($true) {
            $procs[$name].Refresh()
            if ($procs[$name].MainWindowHandle -ne [IntPtr]::Zero) { break }
            if ((Get-Date) -gt $deadline) { throw "test window $name did not appear" }
            Start-Sleep -Milliseconds 100
        }
        $handles[$name] = $procs[$name].MainWindowHandle
    }

    [void][SmokeNative]::SetWindowPos($handles.A, [IntPtr]::Zero, 200, 150, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::SetWindowPos($handles.B, [IntPtr]::Zero, 1100, 300, 800, 700, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::SetWindowPos($handles.C, [IntPtr]::Zero, 300, 300, 700, 500, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::SetWindowPos($handles.D, [IntPtr]::Zero, 400, 200, 1000, 700, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::ShowWindow($handles.C, $SW_SHOWMINNOACTIVE)
    [void][SmokeNative]::ShowWindow($handles.D, $SW_MAXIMIZE)
    Start-Sleep -Milliseconds 300
    # Which window has focus after start-up depends on launch timing; pin it down.
    [void][SmokeNative]::Focus($handles.A)
    Start-Sleep -Milliseconds 300

    $before = @{}
    foreach ($name in $handles.Keys) { $before[$name] = Get-State $handles[$name] }
    $orderBefore = Get-RelativeOrder $handles
    $focusBefore = Get-FocusedName $handles

    & $Exe save --file $snapshot | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "save failed with exit code $LASTEXITCODE" }

    # --- Scramble ----------------------------------------------------------------------------
    [void][SmokeNative]::SetWindowPos($handles.A, [IntPtr]::Zero, 40, 40, 500, 400, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::ShowWindow($handles.C, $SW_SHOWNOACTIVATE)
    [void][SmokeNative]::SetWindowPos($handles.C, [IntPtr]::Zero, 900, 100, 640, 480, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::ShowWindow($handles.D, $SW_RESTORE)
    [void][SmokeNative]::SetWindowPos($handles.D, [IntPtr]::Zero, 60, 500, 600, 300, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SmokeNative]::ShowWindow($handles.B, $SW_MAXIMIZE)
    Start-Sleep -Milliseconds 300
    # Move focus to a window that did not have it.
    [void][SmokeNative]::Focus($handles.B)
    Start-Sleep -Milliseconds 200
    # Reverse the stacking order. A background process cannot raise windows, but it can place
    # one directly behind another, so walk from the back: each window goes behind the next.
    $names = (Get-RelativeOrder $handles).ToCharArray() | ForEach-Object { [string]$_ }
    for ($i = $names.Count - 2; $i -ge 0; $i--) {
        [void][SmokeNative]::SetWindowPos($handles[$names[$i]], $handles[$names[$i + 1]], 0, 0, 0, 0, $SWP_NOMOVE -bor $SWP_NOSIZE -bor $SWP_NOACTIVATE)
    }
    Start-Sleep -Milliseconds 500
    $orderScrambled = Get-RelativeOrder $handles
    $focusScrambled = Get-FocusedName $handles

    $scrambled = 0
    foreach ($name in $handles.Keys) {
        $s = Get-State $handles[$name]
        if ($s.Show -ne $before[$name].Show -or (Get-MaxEdgeDiff $s.Normal $before[$name].Normal) -gt $tolerance) { $scrambled++ }
    }
    if ($scrambled -ne 4) { $failures += "setup: only $scrambled of 4 windows were actually scrambled" }
    if ($orderScrambled -eq $orderBefore) { $failures += 'setup: stacking order was not scrambled' }

    # --- Dry run must change nothing ---------------------------------------------------------
    $dry = & $Exe restore --place-only --dry-run --only ReopenerSmoke --file $snapshot
    if (-not ($dry -match '4 would move')) { $failures += "dry run did not report 4 windows to move: $($dry | Select-Object -Last 1)" }
    foreach ($name in $handles.Keys) {
        $s = Get-State $handles[$name]
        if ($s.Show -eq $before[$name].Show -and (Get-MaxEdgeDiff $s.Normal $before[$name].Normal) -le $tolerance) {
            $failures += "dry run moved window $name"
        }
    }

    # --- Restore -----------------------------------------------------------------------------
    $out = & $Exe restore --place-only --only ReopenerSmoke --file $snapshot
    $restoreExit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    if ($restoreExit -ne 0) { $failures += "restore exited with $restoreExit" }
    Start-Sleep -Milliseconds 300

    foreach ($name in $handles.Keys) {
        $want = $before[$name]
        $have = Get-State $handles[$name]
        $normalDiff = Get-MaxEdgeDiff $have.Normal $want.Normal
        $rectDiff = if ($want.Show -eq 'minimized') { 0 } else { Get-MaxEdgeDiff $have.Rect $want.Rect }
        $ok = ($have.Show -eq $want.Show) -and ($normalDiff -le $tolerance) -and ($rectDiff -le $tolerance)
        Write-Host ("  {0}  {1,-9} -> {2,-9}  restore-rect off by {3} px, on-screen rect off by {4} px  {5}" -f `
            $name, $want.Show, $have.Show, $normalDiff, $rectDiff, $(if ($ok) { 'ok' } else { 'WRONG' }))
        if (-not $ok) { $failures += "window $name not restored (show $($have.Show), normal [$($have.Normal -join ',')], wanted $($want.Show) [$($want.Normal -join ',')])" }
    }

    $orderAfter = Get-RelativeOrder $handles
    Write-Host "  stacking order: saved $orderBefore, scrambled $orderScrambled, restored $orderAfter"
    if ($orderAfter -ne $orderBefore) { $failures += "stacking order is $orderAfter, wanted $orderBefore" }

    $focusAfter = Get-FocusedName $handles
    Write-Host "  focus: saved '$focusBefore', scrambled '$focusScrambled', restored '$focusAfter'"
    if ($focusBefore -ne 'A') {
        $failures += "setup: focus was on '$focusBefore' at save time, expected 'A'"
    } elseif ($focusScrambled -eq $focusBefore) {
        $failures += 'setup: the scramble did not move focus'
    } elseif ($focusAfter -ne $focusBefore) {
        $failures += "focus is on '$focusAfter', wanted '$focusBefore'"
    }

    # --- A second restore has nothing left to do ----------------------------------------------
    $again = & $Exe restore --place-only --only ReopenerSmoke --file $snapshot
    if (-not ($again -match '0 moved, 4 already in place')) {
        $failures += "second restore was not a no-op: $($again | Select-Object -Last 1)"
    }
}
finally {
    foreach ($p in $procs.Values) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    Remove-Item $snapshot -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
