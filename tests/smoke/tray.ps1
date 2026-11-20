<#
.SYNOPSIS
  Checks the tray program: its menu commands, the confirm dialog, the hotkey, cancel
  detection, and cancelling a restore.

.DESCRIPTION
  Windows is never asked to restart, shut down or sign out: the test sets
  REOPENER_SIMULATE_EXIT and stops if Reopener does not confirm that it sees it. It uses its
  own data folder, its own registry value name and so its own tray, which runs beside yours
  if you have one. Two plain test windows are opened, saved, closed and restored; nothing of
  yours is moved. A few notifications from the test tray will pop up.

  Menu commands are sent to the tray's hidden window as the menu would send them; the dialog's
  buttons are pressed by message; the hotkey (Ctrl+Alt+Shift+F11, set in the test's
  config.json) is pressed with synthesised keys.
  Exits 0 on pass, 1 on failure.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$ExeW = Join-Path (Split-Path $Exe) 'reopenerw.exe'
$tolerance = 8

Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class TraySmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);

    // The first top-level window of the process whose class starts with the prefix.
    public static IntPtr Find(uint pid, string classPrefix, bool visibleOnly) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint owner; GetWindowThreadProcessId(h, out owner);
            if (owner != pid) return true;
            if (visibleOnly && !IsWindowVisible(h)) return true;
            var cls = new StringBuilder(128);
            GetClassName(h, cls, 128);
            if (!cls.ToString().StartsWith(classPrefix)) return true;
            found = h;
            return false;
        }, IntPtr.Zero);
        return found;
    }
    [StructLayout(LayoutKind.Sequential)] public struct MSG { public IntPtr h; public uint m; public IntPtr w; public IntPtr l; public uint t; public int x, y; }
    [DllImport("user32.dll")] static extern bool RegisterHotKey(IntPtr h, int id, uint mods, uint vk);
    [DllImport("user32.dll")] static extern bool UnregisterHotKey(IntPtr h, int id);
    [DllImport("user32.dll")] static extern bool PeekMessage(out MSG m, IntPtr h, uint first, uint last, uint remove);

    // Ctrl+Alt+Shift and the key, pressed and let go.
    public static void Press(byte key) {
        byte[] keys = { 0x11, 0x12, 0x10, key };
        foreach (byte k in keys) keybd_event(k, 0, 0, UIntPtr.Zero);
        Array.Reverse(keys);
        foreach (byte k in keys) keybd_event(k, 0, 2, UIntPtr.Zero);
    }
    // Whether a synthesised hotkey press reaches anyone here: not on a locked screen.
    public static bool KeysArrive() {
        if (!RegisterHotKey(IntPtr.Zero, 0x5EED, 0x4007, 0x79)) return false;   // Ctrl+Alt+Shift+F10
        Press(0x79);
        System.Threading.Thread.Sleep(300);
        MSG m;
        bool got = PeekMessage(out m, IntPtr.Zero, 0x0312, 0x0312, 1);
        UnregisterHotKey(IntPtr.Zero, 0x5EED);
        return got;
    }
    public static long Send(IntPtr h, uint msg, long w) {
        IntPtr result;
        SendMessageTimeout(h, msg, (IntPtr)w, IntPtr.Zero, 0x0002, 5000, out result);
        return result.ToInt64();
    }
}
'@

[void][TraySmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10
$WM_COMMAND = 0x0111; $WM_QUERYENDSESSION = 0x0011; $WM_ENDSESSION = 0x0016
$TDM_CLICK_BUTTON = 0x0466; $GoAhead = 100; $IDCANCEL = 2
$Cmd = @{ Restart = 1; Shutdown = 2; Save = 10; Restore = 11; CancelRestore = 12 }

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object TraySmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][TraySmoke]::GetWindowPlacement($h, [ref]$p)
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

# Runs the windowless program and waits for that one process only.
function Invoke-Background([string[]]$Arguments) {
    $p = if ($Arguments) { Start-Process $ExeW -ArgumentList $Arguments -PassThru } else { Start-Process $ExeW -PassThru }
    $null = $p.Handle
    if (-not $p.WaitForExit(30000)) { Stop-Process -Id $p.Id -Force; throw "reopenerw $Arguments did not exit" }
    $p.ExitCode
}

function Get-TestProcesses([string]$Name = '*') {
    @(Get-Process powershell -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -like "ReopenerTray $Name" })
}

function Get-Sleepers {
    @(Get-CimInstance Win32_Process -Filter "Name = 'powershell.exe'" | Where-Object { $_.CommandLine -like '*ReopenerTrayNever*' })
}

$dataDir = Join-Path $env:TEMP "ReopenerTray-$PID"
$valueName = "ReopenerTraySmoke$PID"
$snapshot = Join-Path $dataDir 'snapshot.json'
$lastRestore = Join-Path $dataDir 'last-restore.txt'
$logFile = Join-Path $dataDir 'logs\reopener.log'
$runOnceKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\RunOnce'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$child = Join-Path $PSScriptRoot 'test-window.ps1'
$failures = @()
$trayProcess = $null

function Get-Entry([string]$Key) { (Get-ItemProperty $Key -ErrorAction SilentlyContinue).$valueName }
function Get-Snapshot { Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json }
function Set-Snapshot($json) {
    [IO.File]::WriteAllText($snapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
}
function Get-Pending { (Get-Snapshot).pending }

# The tray's confirm dialog, once it is on screen.
function Wait-Dialog {
    $script:dialog = [IntPtr]::Zero
    if (-not (Wait-Until { $script:dialog = [TraySmoke]::Find([uint32]$trayProcess.Id, '#32770', $true); $script:dialog -ne [IntPtr]::Zero } 15000)) {
        throw 'the confirm dialog did not appear'
    }
    Start-Sleep -Milliseconds 300
    $script:dialog
}

function Send-Command([int]$Id) { [void][TraySmoke]::PostMessage($trayWindow, $WM_COMMAND, [IntPtr]$Id, [IntPtr]::Zero) }

# What Windows sends every top-level window when a shutdown is cancelled.
function Send-Cancelled {
    $answer = [TraySmoke]::Send($trayWindow, $WM_QUERYENDSESSION, 0)
    [void][TraySmoke]::Send($trayWindow, $WM_ENDSESSION, 0)
    $answer
}

$savedEnv = @{ Data = $env:REOPENER_DATA_DIR; Value = $env:REOPENER_STARTUP_VALUE; Exit = $env:REOPENER_SIMULATE_EXIT }
try {
    if (-not (Test-Path $ExeW)) { throw "reopenerw.exe is not built: $ExeW" }
    New-Item -ItemType Directory -Path $dataDir -Force | Out-Null
    $env:REOPENER_DATA_DIR = $dataDir
    $env:REOPENER_STARTUP_VALUE = $valueName
    $env:REOPENER_SIMULATE_EXIT = '1'

    # --- Safety: no further unless Reopener says it will not really ask Windows --------------
    $status = Invoke-Reopener status
    if (-not ($status -match 'restart, shutdown and signout are simulated')) {
        throw 'Reopener does not report test mode; stopping before anything could end the session'
    }
    if (-not ($status -match 'Tray icon:\s+not running')) { throw "a test tray is already running: $($status -join ' / ')" }
    if ((Get-TestProcesses).Count -gt 0) { throw 'test windows from an earlier run are still open' }

    [IO.File]::WriteAllText((Join-Path $dataDir 'config.json'),
        '{ "hotkey": "Ctrl+Alt+Shift+F11", "hotkeyAction": "restart" }', (New-Object Text.UTF8Encoding $false))

    # --- Arrange -----------------------------------------------------------------------------
    foreach ($name in 'A', 'B') {
        Start-Process powershell -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerTray $name`"")
    }
    foreach ($name in 'A', 'B') {
        if (-not (Wait-Until { (Get-TestProcesses $name).Count -eq 1 } 20000)) { throw "test window $name did not appear" }
    }
    $a = (Get-TestProcesses 'A')[0].MainWindowHandle; $b = (Get-TestProcesses 'B')[0].MainWindowHandle
    [void][TraySmoke]::SetWindowPos($a, [IntPtr]::Zero, 230, 170, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][TraySmoke]::SetWindowPos($b, [IntPtr]::Zero, 540, 330, 800, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Milliseconds 300
    $rects = @{ A = (Get-NormalRect $a); B = (Get-NormalRect $b) }

    # --- The tray starts, once -------------------------------------------------------------------
    $before = @(Get-Process reopenerw -ErrorAction SilentlyContinue | ForEach-Object Id)
    $trayProcess = Start-Process $ExeW -PassThru
    $null = $trayProcess.Handle
    if (-not (Wait-Until { $script:trayWindow = [TraySmoke]::Find([uint32]$trayProcess.Id, 'ReopenerTray', $false); $script:trayWindow -ne [IntPtr]::Zero } 15000)) {
        throw 'the tray window did not appear'
    }
    $trayWindow = $script:trayWindow
    $status = Invoke-Reopener status
    if (-not ($status -match 'Tray icon:\s+running')) { $failures += 'status does not see the tray' }
    $second = Invoke-Background @()
    $trays = @(Get-Process reopenerw -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id })
    if ($second -ne 0 -or $trays.Count -ne 1) { $failures += "a second start gave exit $second and $($trays.Count) trays" }
    Write-Host "  tray: running, a second start handed over (exit $second)"

    # --- Save layout now, then Restore saved layout ------------------------------------------
    Send-Command $Cmd.Save
    if (-not (Wait-Until { Test-Path $snapshot } 20000)) { throw 'Save layout now saved nothing' }
    Start-Sleep -Milliseconds 300
    $json = Get-Snapshot
    $json.apps = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -like 'ReopenerTray *' }).Count -gt 0 })
    if ($json.apps.Count -ne 2) { throw "the saved layout holds $($json.apps.Count) test apps, expected 2" }
    Set-Snapshot $json   # only the test windows, so a restore moves nothing of yours
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force }
    if (-not (Wait-Until { (Get-TestProcesses).Count -eq 0 } 5000)) { throw 'test windows did not close' }

    $timer = [Diagnostics.Stopwatch]::StartNew()
    Send-Command $Cmd.Restore
    if (-not (Wait-Until { (Test-Path $lastRestore) -and ((Get-Content $lastRestore -Raw) -match 'Restored from the tray') } 60000)) {
        throw 'Restore saved layout did not finish'
    }
    Write-Host "  save and restore from the menu: done after $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    if (-not ((Get-Content $lastRestore -Raw) -match '2 reopened')) { $failures += "the tray restore did not reopen 2 windows:`n$(Get-Content $lastRestore -Raw)" }
    foreach ($name in 'A', 'B') {
        $found = Get-TestProcesses $name
        if ($found.Count -ne 1) { $failures += "$($found.Count) windows named $name after the restore, expected 1"; continue }
        $diff = Get-MaxEdgeDiff (Get-NormalRect $found[0].MainWindowHandle) $rects[$name]
        Write-Host "    $name back, off by $diff px"
        if ($diff -gt $tolerance) { $failures += "window $name came back $diff px off" }
    }

    # --- "reopenerw restart": the dialog, go ahead, then Windows says it was cancelled --------
    [void](Invoke-Background @('restart'))
    $dialog = Wait-Dialog
    [void][TraySmoke]::Send($dialog, $TDM_CLICK_BUTTON, $GoAhead)
    if (-not (Wait-Until { (Get-Pending) -eq $true } 20000)) { $failures += 'Restart in the dialog did not mark the layout' }
    if (-not (Get-Entry $runOnceKey)) { $failures += 'Restart in the dialog did not set the one-time sign-in entry' }
    $answer = Send-Cancelled
    if ($answer -ne 1) { $failures += 'the tray objected to the session ending' }
    if (-not (Wait-Until { (Get-Pending) -eq $false } 5000)) { $failures += 'a cancelled restart left the mark' }
    if (Get-Entry $runOnceKey) { $failures += 'a cancelled restart left the sign-in entry' }
    Write-Host '  dialog, Restart: saved and marked; cancelled by Windows: mark and entry cleared'

    # --- The dialog's Cancel saves nothing ----------------------------------------------------
    $stamp = (Get-Item $snapshot).LastWriteTimeUtc
    Send-Command $Cmd.Shutdown
    $dialog = Wait-Dialog
    [void][TraySmoke]::Send($dialog, $TDM_CLICK_BUTTON, $IDCANCEL)
    Start-Sleep -Milliseconds 800
    if ((Get-Item $snapshot).LastWriteTimeUtc -ne $stamp) { $failures += 'Cancel in the dialog saved the layout' }
    if (Get-Entry $runOnceKey) { $failures += 'Cancel in the dialog set a sign-in entry' }
    Write-Host '  dialog, Cancel: nothing saved'

    # --- A cancelled "reopener restart" from the command line is caught by the tray too ------
    Invoke-Reopener restart --yes | Out-Null
    if (-not (Get-Pending)) { $failures += 'reopener restart --yes did not mark the layout' }
    [void](Send-Cancelled)
    if (-not (Wait-Until { (Get-Pending) -eq $false } 5000)) { $failures += 'the tray did not clear the mark after a cancel it did not ask for' }
    if (Get-Entry $runOnceKey) { $failures += 'the tray left the sign-in entry after a cancel it did not ask for' }
    Write-Host '  command-line restart, cancelled: the tray cleared the mark'

    # --- The hotkey opens the dialog -------------------------------------------------------------
    if (-not ((Get-Content $logFile -Raw) -match 'hotkey Ctrl\+Alt\+Shift\+F11 opens the restart dialog')) {
        $failures += 'the hotkey from config.json was not registered'
    } elseif (-not [TraySmoke]::KeysArrive()) {
        # The screen is locked, say: synthesised keys go nowhere.
        Write-Host '  hotkey: registered; pressing it not checked, because synthesised keys do not arrive here' -ForegroundColor Yellow
    } else {
        [TraySmoke]::Press(0x7A)   # Ctrl+Alt+Shift+F11
        try {
            $dialog = Wait-Dialog
            [void][TraySmoke]::Send($dialog, $TDM_CLICK_BUTTON, $IDCANCEL)
            Write-Host '  hotkey: opened the dialog'
        } catch {
            $failures += 'the hotkey did not open the dialog'
        }
    }

    # --- Cancel restore stops the wait for a window that never comes --------------------------
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force }
    $json = Get-Snapshot
    $json.pending = $false
    $json.apps = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -eq 'ReopenerTray A' }).Count -gt 0 } | Select-Object -First 1)
    if ($json.apps.Count -ne 1) { throw 'the saved layout lost test window A' }
    $json.apps[0].launch.args = @('-NoProfile', '-WindowStyle', 'Hidden', '-Command', 'Start-Sleep 40 # ReopenerTrayNever')
    $json.apps[0].windows[0].title = 'ReopenerTray Never'
    Set-Snapshot $json
    Remove-Item $lastRestore
    Send-Command $Cmd.Restore
    if (-not (Wait-Until { (Get-Content $logFile -Raw) -match 'launched .*ReopenerTrayNever' } 15000)) {
        throw 'the restore did not start the stand-in app'
    }
    Start-Sleep -Seconds 2
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Send-Command $Cmd.CancelRestore
    if (-not (Wait-Until { (Test-Path $lastRestore) -and ((Get-Content $lastRestore -Raw) -match 'Cancelled') } 15000)) {
        $failures += 'Cancel restore did not stop the restore'
    } else {
        Write-Host "  cancel restore: stopped after $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    }

    # --- Exit --------------------------------------------------------------------------------------
    $code = Invoke-Background @('--exit')
    if ($code -ne 0 -or -not $trayProcess.WaitForExit(15000)) { $failures += 'the tray did not exit when asked' }
    $status = Invoke-Reopener status
    if (-not ($status -match 'Tray icon:\s+not running')) { $failures += 'status still sees the tray after it exited' }
    Write-Host '  exit: the tray is gone'
}
catch {
    $failures += "$_"
}
finally {
    if ($trayProcess -and -not $trayProcess.HasExited) { Stop-Process -Id $trayProcess.Id -Force -ErrorAction SilentlyContinue }
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    foreach ($p in Get-Sleepers) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
    Remove-ItemProperty $runOnceKey -Name $valueName -ErrorAction SilentlyContinue
    Remove-ItemProperty $runKey -Name $valueName -ErrorAction SilentlyContinue
    $env:REOPENER_DATA_DIR = $savedEnv.Data
    $env:REOPENER_STARTUP_VALUE = $savedEnv.Value
    $env:REOPENER_SIMULATE_EXIT = $savedEnv.Exit
    Start-Sleep -Milliseconds 300
    if ($failures.Count -eq 0) {
        Remove-Item $dataDir -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Write-Host "Kept for a look: $dataDir"
    }
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
