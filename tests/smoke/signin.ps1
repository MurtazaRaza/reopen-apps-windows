<#
.SYNOPSIS
  Checks the "restart and reopen" flow without restarting anything.

.DESCRIPTION
  Windows is never asked to restart, shut down or sign out here: the test sets
  REOPENER_SIMULATE_EXIT and stops if Reopener does not confirm that it sees it. It also uses
  its own data folder and its own registry value name, so your saved layout and your real
  sign-in entries are not touched.

  Covered: the dry run saves nothing; "restart" saves the layout, marks it and sets a one-time
  sign-in entry; a sign-in in the same session reopens nothing; a cancelled shutdown clears
  the mark and the entry, a confirmed one leaves them; at the next sign-in (the snapshot is
  edited to look as if it came from an earlier one) the tray starts and the closed windows
  come back in place, once; and autostart on/off. The confirm dialog is skipped with --yes
  here; tests\smoke\tray.ps1 covers it.

  Not covered, because it needs the real thing: Windows actually ending the session, and
  Windows actually running the sign-in entry. See docs\PLAN.md, M6, for those checks.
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
public static class SignInSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    // The hidden window a waiting "reopener shutdown" listens on.
    public static IntPtr WatcherOf(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint owner; GetWindowThreadProcessId(h, out owner);
            if (owner != pid) return true;
            var cls = new StringBuilder(64);
            GetClassName(h, cls, 64);
            if (cls.ToString() != "ReopenerEndSessionWatcher") return true;
            found = h;
            return false;
        }, IntPtr.Zero);
        return found;
    }
    // What Windows sends a window when the session is about to end, and the verdict after.
    public static long Ask(IntPtr h) {
        IntPtr result;
        SendMessageTimeout(h, 0x0011, IntPtr.Zero, IntPtr.Zero, 0x0002, 5000, out result);
        return result.ToInt64();
    }
    public static void Tell(IntPtr h, bool ending) {
        IntPtr result;
        SendMessageTimeout(h, 0x0016, (IntPtr)(ending ? 1 : 0), IntPtr.Zero, 0x0002, 5000, out result);
    }
}
'@

[void][SignInSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object SignInSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][SignInSmoke]::GetWindowPlacement($h, [ref]$p)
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

function Get-TestProcesses([string]$Name = '*') {
    @(Get-Process powershell -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -like "ReopenerSignIn $Name" })
}

function Close-Test {
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    if (-not (Wait-Until { (Get-TestProcesses).Count -eq 0 } 5000)) { throw 'test windows did not close' }
}

$dataDir = Join-Path $env:TEMP "ReopenerSignIn-$PID"
$valueName = "ReopenerSmoke$PID"
$snapshot = Join-Path $dataDir 'snapshot.json'
$lastRestore = Join-Path $dataDir 'last-restore.txt'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runOnceKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\RunOnce'
$child = Join-Path $PSScriptRoot 'test-window.ps1'
$failures = @()

function Get-Entry([string]$Key) { (Get-ItemProperty $Key -ErrorAction SilentlyContinue).$valueName }
function Get-Pending { (Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json).pending }

# Runs the windowless program and waits for that one process. Start-Process -Wait would also
# wait for everything it starts, which here includes the reopened test windows.
function Invoke-Background([string]$Argument) {
    $p = Start-Process $ExeW -ArgumentList $Argument -PassThru
    $null = $p.Handle   # without this the exit code cannot be read later
    if (-not $p.WaitForExit(120000)) { Stop-Process -Id $p.Id -Force; throw "reopenerw $Argument did not exit" }
    $p.ExitCode
}

# Runs "reopener <verb>" so that it waits for Windows' verdict, and gives it one.
function Invoke-Waiting([string]$Verb, [bool]$Ending) {
    $env:REOPENER_SIMULATE_EXIT = 'wait'
    $outFile = Join-Path $dataDir 'waiting.txt'
    $p = Start-Process $Exe -ArgumentList $Verb, '--yes' -PassThru -WindowStyle Hidden -RedirectStandardOutput $outFile
    $null = $p.Handle   # without this the exit code cannot be read later
    $env:REOPENER_SIMULATE_EXIT = '1'
    $watcher = [IntPtr]::Zero
    if (-not (Wait-Until { $script:w = [SignInSmoke]::WatcherOf([uint32]$p.Id); $script:w -ne [IntPtr]::Zero } 15000)) {
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        throw "reopener $Verb did not start listening for the end of the session"
    }
    $watcher = $script:w
    Start-Sleep -Milliseconds 300
    $answer = [SignInSmoke]::Ask($watcher)
    [SignInSmoke]::Tell($watcher, $Ending)
    if (-not $p.WaitForExit(10000)) { Stop-Process -Id $p.Id -Force; throw "reopener $Verb did not exit after the verdict" }
    [pscustomobject]@{ Exit = $p.ExitCode; Answer = $answer; Output = (Get-Content $outFile -Raw) }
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
    if ((Get-TestProcesses).Count -gt 0) { throw 'test windows from an earlier run are still open' }

    # --- Arrange -----------------------------------------------------------------------------
    foreach ($name in 'A', 'B') {
        Start-Process powershell -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerSignIn $name`"")
    }
    foreach ($name in 'A', 'B') {
        if (-not (Wait-Until { (Get-TestProcesses $name).Count -eq 1 } 20000)) { throw "test window $name did not appear" }
    }
    $a = (Get-TestProcesses 'A')[0].MainWindowHandle; $b = (Get-TestProcesses 'B')[0].MainWindowHandle
    [void][SignInSmoke]::SetWindowPos($a, [IntPtr]::Zero, 210, 150, 900, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][SignInSmoke]::SetWindowPos($b, [IntPtr]::Zero, 520, 310, 800, 600, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Milliseconds 300
    $rects = @{ A = (Get-NormalRect $a); B = (Get-NormalRect $b) }

    # --- Dry run saves nothing ---------------------------------------------------------------
    $dry = Invoke-Reopener restart --dry-run
    if (-not ($dry -match 'Would save the layout')) { $failures += "dry run: $dry" }
    if (-not ($dry -match 'Reopen \d+ windows?')) { $failures += "the dry run did not show what would come back: $dry" }
    if (Test-Path $snapshot) { $failures += 'the dry run saved a snapshot' }
    if (Get-Entry $runOnceKey) { $failures += 'the dry run set a sign-in entry' }

    # --- "restart": saved, marked, and set to run once at sign-in -------------------------------
    $out = Invoke-Reopener restart --yes
    if (-not ($out -match 'will be reopened at the next sign-in')) { $failures += "restart: $out" }
    if (-not (Test-Path $snapshot) -or -not (Get-Pending)) { $failures += 'restart did not save a marked snapshot' }
    $entry = Get-Entry $runOnceKey
    if ($entry -ne "`"$ExeW`" --autostart") { $failures += "one-time sign-in entry is '$entry'" }
    if (Get-Entry $runKey) { $failures += 'restart set a standing autostart entry' }
    $status = Invoke-Reopener status
    if (-not ($status -match 'the saved layout will be reopened')) { $failures += "status after restart: $($status -join ' / ')" }
    if (-not ($status -match 'once, at the next sign-in')) { $failures += 'status does not show the one-time entry' }
    Write-Host '  restart (simulated): layout saved, marked, one-time sign-in entry set'

    # --- A sign-in in the same session reopens nothing ------------------------------------------
    [void](Invoke-Background '--sign-in-restore')
    if (-not (Get-Pending)) { $failures += 'a run in the same sign-in cleared the mark' }
    if (Test-Path $lastRestore) { $failures += 'a run in the same sign-in restored something' }
    Write-Host '  same sign-in: nothing reopened, mark kept'

    # --- A cancelled shutdown clears everything; a confirmed one does not ----------------------
    $cancelled = Invoke-Waiting 'shutdown' $false
    if ($cancelled.Answer -ne 1) { $failures += 'Reopener objected to the session ending' }
    if ($cancelled.Exit -ne 1) { $failures += "a cancelled shutdown gave exit $($cancelled.Exit), expected 1" }
    if ($cancelled.Output -notmatch 'cancelled') { $failures += "a cancelled shutdown was not reported: $($cancelled.Output)" }
    if (Get-Pending) { $failures += 'a cancelled shutdown left the mark' }
    if (Get-Entry $runOnceKey) { $failures += 'a cancelled shutdown left the sign-in entry' }
    $status = Invoke-Reopener status
    if (-not ($status -match 'nothing will be reopened')) { $failures += 'status after a cancel does not say nothing will be reopened' }
    Write-Host "  cancelled shutdown: exit $($cancelled.Exit), mark and sign-in entry cleared"

    $confirmed = Invoke-Waiting 'signout' $true
    if ($confirmed.Exit -ne 0) { $failures += "a confirmed sign-out gave exit $($confirmed.Exit), expected 0" }
    if (-not (Get-Pending)) { $failures += 'a confirmed sign-out lost the mark' }
    if (-not (Get-Entry $runOnceKey)) { $failures += 'a confirmed sign-out lost the sign-in entry' }
    Write-Host "  confirmed sign-out: exit $($confirmed.Exit), mark and sign-in entry kept"

    # --- The next sign-in: closed windows come back, once ---------------------------------------
    # Make the snapshot look as if an earlier sign-in saved it, and keep only the test windows
    # in it, so that nothing of yours is moved.
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $json.apps = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -like 'ReopenerSignIn *' }).Count -gt 0 })
    if ($json.apps.Count -ne 2) { throw "the snapshot holds $($json.apps.Count) test apps, expected 2" }
    $json.logonSession.id = '0:1'
    $json.logonSession.time = '2001-01-01T00:00:00Z'
    [IO.File]::WriteAllText($snapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
    Close-Test

    $before = @(Get-Process reopenerw -ErrorAction SilentlyContinue | ForEach-Object Id)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    [void](Invoke-Background '--autostart')   # hands over to the tray and returns at once
    $handover = $timer.Elapsed.TotalSeconds
    if (-not (Wait-Until { Test-Path $lastRestore } 60000)) { throw 'the sign-in restore did not finish' }
    $tray = @(Get-Process reopenerw -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id })
    if ($tray.Count -ne 1) { $failures += "$($tray.Count) tray processes after the sign-in, expected 1" }
    # Autostart is off, so the tray goes once its notification is gone; this saves the wait.
    [void](Invoke-Background '--exit')
    foreach ($t in $tray) {
        if (-not $t.WaitForExit(15000)) { $failures += 'the tray did not exit when asked'; Stop-Process -Id $t.Id -Force }
    }
    Write-Host "  next sign-in: hand-over took $([math]::Round($handover, 1)) s, restore done after $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    Get-Content $lastRestore | ForEach-Object { Write-Host "    $_" }
    if ($handover -gt 3) { $failures += 'the sign-in entry did not return at once' }
    if (Get-Pending) { $failures += 'the sign-in restore left the mark' }
    if (-not ((Get-Content $lastRestore -Raw) -match '2 reopened')) { $failures += 'the sign-in restore did not report 2 windows reopened' }
    foreach ($name in 'A', 'B') {
        $found = Get-TestProcesses $name
        if ($found.Count -ne 1) { $failures += "$($found.Count) windows named $name after the sign-in restore, expected 1"; continue }
        $diff = Get-MaxEdgeDiff (Get-NormalRect $found[0].MainWindowHandle) $rects[$name]
        Write-Host "  $name  back, off by $diff px"
        if ($diff -gt $tolerance) { $failures += "window $name came back $diff px off" }
    }

    # A second sign-in, with the windows closed again: nothing comes back.
    Close-Test
    $stamp = (Get-Item $lastRestore).LastWriteTimeUtc
    [void](Invoke-Background '--sign-in-restore')
    Start-Sleep -Milliseconds 500
    if ((Get-TestProcesses).Count -ne 0) { $failures += 'a second sign-in reopened the windows again' }
    if ((Get-Item $lastRestore).LastWriteTimeUtc -ne $stamp) { $failures += 'a second sign-in ran a restore' }
    Write-Host '  second sign-in: nothing reopened'

    # --- Autostart on and off ------------------------------------------------------------------
    Remove-ItemProperty $runOnceKey -Name $valueName -ErrorAction SilentlyContinue
    $on = Invoke-Reopener autostart on
    if ((Get-Entry $runKey) -ne "`"$ExeW`" --autostart") { $failures += "autostart on wrote '$(Get-Entry $runKey)'" }
    Invoke-Reopener restart --yes | Out-Null
    if (Get-Entry $runOnceKey) { $failures += 'with autostart on, restart still set a one-time entry' }
    $status = Invoke-Reopener status
    if (-not ($status -match 'always \(autostart is on\)')) { $failures += 'status does not show autostart on' }
    $off = Invoke-Reopener autostart off
    if (Get-Entry $runKey) { $failures += 'autostart off left the entry' }
    Write-Host "  autostart: $on / $off"
}
catch {
    $failures += "$_"
}
finally {
    Remove-ItemProperty $runKey -Name $valueName -ErrorAction SilentlyContinue
    Remove-ItemProperty $runOnceKey -Name $valueName -ErrorAction SilentlyContinue
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    $env:REOPENER_DATA_DIR = $savedEnv.Data
    $env:REOPENER_STARTUP_VALUE = $savedEnv.Value
    $env:REOPENER_SIMULATE_EXIT = $savedEnv.Exit
    Start-Sleep -Milliseconds 300
    Remove-Item $dataDir -Recurse -Force -ErrorAction SilentlyContinue
    if ((Get-ItemProperty $runKey).$valueName -or (Get-ItemProperty $runOnceKey -ErrorAction SilentlyContinue).$valueName) {
        $failures += 'cleanup: a test sign-in entry is still in the registry'
    }
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
