<#
.SYNOPSIS
  End-to-end check of virtual desktop handling in 'reopener restore --place-only'.

.DESCRIPTION
  Opens three throwaway windows, spreads them over virtual desktops (adding one), saves, then
  moves them to the wrong desktops and removes the added desktop. The restore has to add a
  desktop again and put every window back on its own. Also checks that the keyboard method
  reports its limit instead of failing, and that an unfiltered restore switches the screen to
  the saved desktop.

  Which desktop a window is on is read here through the documented IVirtualDesktopManager and
  the registry, independently of reopener's own code.

  Your own windows are not touched. The screen does flip to another desktop and back once, and
  desktops this script adds are removed again. Exits 0 on pass, 1 on failure.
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
public interface IDeskSmokeManager {
    [PreserveSig] int IsWindowOnCurrentVirtualDesktop(IntPtr hwnd, out int onCurrent);
    [PreserveSig] int GetWindowDesktopId(IntPtr hwnd, out Guid id);
    [PreserveSig] int MoveWindowToDesktop(IntPtr hwnd, ref Guid id);
}
[ComImport, Guid("aa509086-5ca9-4c25-8f95-589d3c07b48a")]
public class DeskSmokeManagerClass { }
public static class DeskSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
    public static bool Focus(IntPtr h) {
        SetForegroundWindow(h);
        if (GetForegroundWindow() == h) return true;
        mouse_event(0x0001, 0, 0, 0, UIntPtr.Zero);
        SetForegroundWindow(h);
        return GetForegroundWindow() == h;
    }
    public static Guid DesktopOf(IntPtr h) {
        var manager = (IDeskSmokeManager)new DeskSmokeManagerClass();
        Guid id;
        int hr = manager.GetWindowDesktopId(h, out id);
        return hr < 0 ? Guid.Empty : id;
    }
}
'@

[void][DeskSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10

# Desktop IDs in Task View order and the one on screen, as the shell records them.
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
    $p = New-Object DeskSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][DeskSmoke]::GetWindowPlacement($h, [ref]$p)
    @($p.normal.L, $p.normal.T, $p.normal.R, $p.normal.B)
}

function Get-MaxEdgeDiff($a, $b) {
    $max = 0
    for ($i = 0; $i -lt 4; $i++) { $d = [math]::Abs($a[$i] - $b[$i]); if ($d -gt $max) { $max = $d } }
    $max
}

# Runs reopener and fails the script when it reports an error.
function Invoke-Reopener {
    $out = & $Exe @args
    if ($LASTEXITCODE -ne 0) { throw "reopener $($args -join ' ') exited with $LASTEXITCODE`n$($out -join "`n")" }
    $out
}

# 1-based position of a desktop, the way reopener's commands number them.
function Get-Number([guid]$id) { [array]::IndexOf([guid[]](Get-Desktops).Ids, $id) + 1 }

$child = Join-Path $PSScriptRoot 'test-window.ps1'
$snapshot = Join-Path $env:TEMP "reopener-desks-$PID.json"
$switchSnapshot = Join-Path $env:TEMP "reopener-desks-switch-$PID.json"
$procs = @{}
$failures = @()
$initial = Get-Desktops
$start = $initial.Current

try {
    if (-not $start) { throw 'Windows does not report which desktop is on screen' }
    $status = Invoke-Reopener desktops
    if (-not ($status -match '^Method: internal')) {
        throw "the internal desktop method is not in use, nothing to test: $($status | Select-Object -First 1)"
    }

    # --- Arrange -----------------------------------------------------------------------------
    # Need a second desktop to move things to, and add a third to be removed later.
    if ($initial.Ids.Count -lt 2) { Invoke-Reopener desktops create | Out-Null }
    $other = (Get-Desktops).Ids | Where-Object { $_ -ne $start } | Select-Object -First 1
    Invoke-Reopener desktops create | Out-Null
    $arranged = Get-Desktops
    $extra = $arranged.Ids[$arranged.Ids.Count - 1]

    foreach ($name in 'A', 'B', 'C') {
        $procs[$name] = Start-Process powershell -PassThru -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerDesk $name`"")
    }
    $handles = [ordered]@{}
    $deadline = (Get-Date).AddSeconds(20)
    foreach ($name in 'A', 'B', 'C') {
        while ($true) {
            $procs[$name].Refresh()
            if ($procs[$name].MainWindowHandle -ne [IntPtr]::Zero) { break }
            if ((Get-Date) -gt $deadline) { throw "test window $name did not appear" }
            Start-Sleep -Milliseconds 100
        }
        $handles[$name] = $procs[$name].MainWindowHandle
    }
    [void][DeskSmoke]::SetWindowPos($handles.A, [IntPtr]::Zero, 200, 150, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][DeskSmoke]::SetWindowPos($handles.B, [IntPtr]::Zero, 500, 300, 800, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][DeskSmoke]::SetWindowPos($handles.C, [IntPtr]::Zero, 300, 250, 700, 500, $SWP_NOZORDER -bor $SWP_NOACTIVATE)

    Invoke-Reopener desktops move 'ReopenerDesk B' (Get-Number $other) | Out-Null
    Invoke-Reopener desktops move 'ReopenerDesk C' (Get-Number $extra) | Out-Null
    [void][DeskSmoke]::Focus($handles.A)
    Start-Sleep -Milliseconds 300

    $want = @{ A = $start; B = $other; C = $extra }
    foreach ($name in $handles.Keys) {
        if ([DeskSmoke]::DesktopOf($handles[$name]) -ne $want[$name]) { throw "setup: window $name is not on its starting desktop" }
    }
    $rectA = Get-NormalRect $handles.A

    Invoke-Reopener save --file $snapshot | Out-Null

    # --- Scramble ----------------------------------------------------------------------------
    Invoke-Reopener desktops move 'ReopenerDesk A' (Get-Number $other) | Out-Null
    Invoke-Reopener desktops move 'ReopenerDesk B' (Get-Number $start) | Out-Null
    [void][DeskSmoke]::SetWindowPos($handles.A, [IntPtr]::Zero, 40, 40, 500, 400, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Invoke-Reopener desktops remove (Get-Number $extra) | Out-Null
    if (-not (Wait-Until { (Get-Desktops).Ids -notcontains $extra })) { throw 'setup: the extra desktop was not removed' }
    Start-Sleep -Milliseconds 300
    $countScrambled = (Get-Desktops).Ids.Count

    if ([DeskSmoke]::DesktopOf($handles.A) -ne $other) { $failures += 'setup: window A was not moved off its desktop' }
    if ([DeskSmoke]::DesktopOf($handles.B) -ne $start) { $failures += 'setup: window B was not moved off its desktop' }
    if ([DeskSmoke]::DesktopOf($handles.C) -eq $extra) { $failures += 'setup: window C is still on the removed desktop' }

    # --- Dry run must change nothing ---------------------------------------------------------
    $dry = Invoke-Reopener restore --place-only --dry-run --only ReopenerDesk --file $snapshot
    if (-not ($dry -match '3 would move')) { $failures += "dry run did not report 3 windows to move: $($dry | Select-Object -Last 3)" }
    if (-not ($dry -match '3 of them would change virtual desktop')) { $failures += 'dry run did not report 3 desktop changes' }
    if (-not ($dry -match '1 virtual desktop\(s\) would be added')) { $failures += 'dry run did not report a desktop to add' }
    if ((Get-Desktops).Ids.Count -ne $countScrambled) { $failures += 'dry run added a desktop' }
    if ([DeskSmoke]::DesktopOf($handles.A) -ne $other -or [DeskSmoke]::DesktopOf($handles.B) -ne $start) { $failures += 'dry run moved a window' }

    # --- Restore -----------------------------------------------------------------------------
    $out = & $Exe restore --place-only --only ReopenerDesk --file $snapshot
    $restoreExit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    if ($restoreExit -ne 0) { $failures += "restore exited with $restoreExit" }
    Start-Sleep -Milliseconds 300

    $after = Get-Desktops
    $added = @($after.Ids | Where-Object { $arranged.Ids -notcontains $_ })
    if ($after.Ids.Count -ne $countScrambled + 1 -or $added.Count -ne 1) {
        $failures += "expected one desktop to be added, have $($after.Ids.Count) (was $countScrambled)"
    }
    $want.C = if ($added.Count -eq 1) { $added[0] } else { [guid]::Empty }
    foreach ($name in $handles.Keys) {
        $have = [DeskSmoke]::DesktopOf($handles[$name])
        $ok = $have -eq $want[$name]
        Write-Host ("  {0}  on desktop {1}, wanted {2}  {3}" -f $name, (Get-Number $have), (Get-Number $want[$name]), $(if ($ok) { 'ok' } else { 'WRONG' }))
        if (-not $ok) { $failures += "window $name is on the wrong desktop after the restore" }
    }
    $diffA = Get-MaxEdgeDiff (Get-NormalRect $handles.A) $rectA
    Write-Host "  A  position off by $diffA px after changing desktop"
    if ($diffA -gt $tolerance) { $failures += "window A is $diffA px off after the restore" }
    if ($after.Current -ne $start) { $failures += 'a filtered restore switched the desktop on screen' }

    # --- A second restore has nothing left to do ----------------------------------------------
    $again = Invoke-Reopener restore --place-only --only ReopenerDesk --file $snapshot
    if (-not ($again -match '0 moved, 3 already in place')) {
        $failures += "second restore was not a no-op: $($again | Select-Object -Last 1)"
    }

    # --- The keyboard method cannot move open windows, and says so ---------------------------
    Invoke-Reopener desktops move 'ReopenerDesk B' (Get-Number $start) | Out-Null
    $kb = & $Exe restore --place-only --only ReopenerDesk --file $snapshot --desktop-method keyboard
    $kbExit = $LASTEXITCODE
    if ($kbExit -ne 0) { $failures += "keyboard-method restore exited with $kbExit" }
    if (-not ($kb -match 'were left there')) { $failures += "keyboard-method restore did not explain its limit: $($kb | Select-Object -Last 2)" }
    if ([DeskSmoke]::DesktopOf($handles.B) -ne $start) { $failures += 'keyboard-method restore moved a window it should not be able to' }
    Write-Host "  keyboard method: exit $kbExit, window B left where it was, limit reported"
    Invoke-Reopener restore --place-only --only ReopenerDesk --file $snapshot | Out-Null
    if ([DeskSmoke]::DesktopOf($handles.B) -ne $other) { $failures += 'window B did not return to its desktop after the keyboard check' }

    # --- An unfiltered restore puts the saved desktop back on screen ---------------------------
    # Cut the snapshot down to the test windows so that nothing else is touched, and say that
    # the other desktop was on screen when it was saved.
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $json.apps = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -like 'ReopenerDesk *' }).Count -gt 0 })
    $json.currentDesktop = [array]::IndexOf([guid[]]$arranged.Ids, $other)
    [IO.File]::WriteAllText($switchSnapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
    if ($json.apps.Count -ne 3) { throw "the cut-down snapshot has $($json.apps.Count) apps, expected 3" }

    $sw = & $Exe restore --place-only --file $switchSnapshot
    $swExit = $LASTEXITCODE
    $switched = Wait-Until { (Get-Desktops).Current -eq $other }
    Write-Host "  unfiltered restore: exit $swExit, screen on desktop $(Get-Number (Get-Desktops).Current), wanted $(Get-Number $other)"
    if ($swExit -ne 0) { $failures += "unfiltered restore exited with $swExit`: $($sw | Select-Object -Last 3)" }
    if (-not $switched) { $failures += 'unfiltered restore did not switch to the saved desktop' }
    if (-not ($sw -match 'Switched to desktop')) { $failures += 'unfiltered restore did not report the switch' }

    Invoke-Reopener desktops switch (Get-Number $start) | Out-Null
    if (-not (Wait-Until { (Get-Desktops).Current -eq $start })) { $failures += 'could not switch back to the starting desktop' }
}
catch {
    $failures += "$_"
}
finally {
    foreach ($p in $procs.Values) { if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue } }
    Remove-Item $snapshot, $switchSnapshot -ErrorAction SilentlyContinue

    # Leave the desktops as they were found: back on the starting one, added ones removed.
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
