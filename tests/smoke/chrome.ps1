<#
.SYNOPSIS
  End-to-end check of the Chrome adapter, in a throwaway Chrome profile folder.

.DESCRIPTION
  Starts a second, separate Chrome with its own data folder under %TEMP% and opens three
  windows on local test pages, two in one profile and one in a second profile. Saves, ends
  that Chrome the way Windows does at shutdown (the end-session messages), and restores. All
  three windows have to come back with their pages, in place, from one start with
  --restore-last-session. A second restore has to open nothing.

  Your own Chrome is a different process with different profiles. Its windows are not
  touched, and the script checks that they did not move.
  Exits 0 on pass, 1 on failure, 2 when Chrome is not installed.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe'),
    # How the test Chrome is ended before the restore: 'endsession' as at shutdown, or 'kill'.
    [ValidateSet('endsession', 'kill')][string]$End = 'endsession',
    # Leave Chrome's profile picker set to show at start-up. Only one profile can then come
    # back: the two-window profile is reopened and the other window is reported.
    [switch]$Picker
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$tolerance = 8

Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class ChromeSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc proc, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    // Visible top-level Chrome windows: handle -> title.
    public static Dictionary<IntPtr, string> Windows() {
        var found = new Dictionary<IntPtr, string>();
        EnumWindows((h, l) => {
            if (!IsWindowVisible(h)) return true;
            var cls = new StringBuilder(64);
            GetClassName(h, cls, 64);
            if (cls.ToString() != "Chrome_WidgetWin_1") return true;
            var title = new StringBuilder(512);
            GetWindowText(h, title, 512);
            if (title.ToString().EndsWith("Google Chrome")) found[h] = title.ToString();
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static uint ProcessOf(IntPtr h) { uint pid; GetWindowThreadProcessId(h, out pid); return pid; }
    // What Windows sends every top-level window when the session ends.
    public static void EndSession(IntPtr h) {
        IntPtr result;
        SendMessageTimeout(h, 0x0011, IntPtr.Zero, IntPtr.Zero, 0x0002, 5000, out result);   // WM_QUERYENDSESSION
        SendMessageTimeout(h, 0x0016, (IntPtr)1, IntPtr.Zero, 0x0002, 5000, out result);     // WM_ENDSESSION
    }
}
'@

[void][ChromeSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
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
    $p = New-Object ChromeSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][ChromeSmoke]::GetWindowPlacement($h, [ref]$p)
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
    $all = [ChromeSmoke]::Windows()
    @($all.Keys | Where-Object { $all[$_] -like "ReopenerChrome $Name*" })
}

# Every process of the test Chrome: the ones started with our data folder.
function Get-TestProcesses {
    @(Get-CimInstance Win32_Process -Filter "Name = 'chrome.exe'" | Where-Object { $_.CommandLine -like "*$dataDir*" })
}

# The windows of your own Chrome, with where they are.
function Get-OwnWindows {
    $test = @(Get-TestProcesses | ForEach-Object { $_.ProcessId })
    $state = @{}
    foreach ($h in @([ChromeSmoke]::Windows().Keys | Where-Object { $test -notcontains [ChromeSmoke]::ProcessOf($_) })) {
        $state["$h"] = (Get-NormalRect $h) -join ','
    }
    $state
}

function Stop-TestChrome {
    foreach ($p in Get-TestProcesses) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
    [void](Wait-Until { (Get-TestProcesses).Count -eq 0 } 10000)
}

$chrome = @("$env:ProgramFiles\Google\Chrome\Application\chrome.exe",
            "${env:ProgramFiles(x86)}\Google\Chrome\Application\chrome.exe",
            "$env:LOCALAPPDATA\Google\Chrome\Application\chrome.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $chrome) {
    Write-Host 'SKIPPED: Chrome is not installed.'
    exit 2
}

$root = Join-Path $env:TEMP "ReopenerChrome-$PID"
$dataDir = Join-Path $root 'data'
$snapshot = Join-Path $env:TEMP "reopener-chrome-$PID.json"
$pages = @{}
$failures = @()

try {
    $ownBefore = Get-OwnWindows

    # --- Arrange -----------------------------------------------------------------------------
    New-Item -ItemType Directory -Path $dataDir -Force | Out-Null
    # A data folder with this file in it is past its first run. Without it the restore, which
    # starts Chrome with no test switches, would get the welcome window and no session.
    New-Item -ItemType File -Path (Join-Path $dataDir 'First Run') | Out-Null
    foreach ($name in 'Alpha', 'Beta', 'Gamma') {
        $pages[$name] = Join-Path $root "$name.html"
        Set-Content -Path $pages[$name] -Encoding UTF8 -Value "<!doctype html><title>ReopenerChrome $name</title><h1>ReopenerChrome $name</h1>"
    }
    $common = @("--user-data-dir=`"$dataDir`"", '--no-first-run', '--no-default-browser-check')
    Start-Process $chrome -ArgumentList ($common + @('--new-window', "`"$($pages.Alpha)`""))
    if (-not (Wait-Until { (Get-TestWindows 'Alpha').Count -eq 1 } 30000)) { throw 'the first test window did not appear' }
    Start-Process $chrome -ArgumentList ($common + @('--new-window', "`"$($pages.Beta)`""))
    if (-not (Wait-Until { (Get-TestWindows 'Beta').Count -eq 1 } 30000)) { throw 'the second test window did not appear' }
    # A window in a second profile of the same Chrome.
    Start-Process $chrome -ArgumentList ($common + @('--profile-directory="Profile 1"', '--new-window', "`"$($pages.Gamma)`""))
    if (-not (Wait-Until { (Get-TestWindows 'Gamma').Count -eq 1 } 30000)) { throw 'the window in the second profile did not appear' }
    Start-Sleep -Seconds 1
    $a = (Get-TestWindows 'Alpha')[0]; $b = (Get-TestWindows 'Beta')[0]; $c = (Get-TestWindows 'Gamma')[0]
    [void][ChromeSmoke]::SetWindowPos($c, [IntPtr]::Zero, 400, 240, 1050, 690, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][ChromeSmoke]::SetWindowPos($a, [IntPtr]::Zero, 230, 160, 1100, 720, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][ChromeSmoke]::SetWindowPos($b, [IntPtr]::Zero, 620, 340, 1000, 660, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Seconds 3   # Chrome writes its session a moment after a change
    $rects = @{ Alpha = (Get-NormalRect $a); Beta = (Get-NormalRect $b); Gamma = (Get-NormalRect $c) }
    $browser = [ChromeSmoke]::ProcessOf($a)

    Invoke-Reopener save --file $snapshot | Out-Null

    # --- The snapshot keeps the data folder and each window's profile -------------------------
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $app = @($json.apps | Where-Object { $_.pid -eq $browser })
    if ($app.Count -ne 1) { throw "the snapshot holds $($app.Count) records for the test Chrome, expected 1" }
    Write-Host "  saved by the '$($app[0].adapter)' adapter, arguments: $($app[0].launch.args -join ' ')"
    Write-Host "  window IDs: $(($app[0].windows | ForEach-Object { $_.aumid }) -join ', ')"
    if ($app[0].adapter -ne 'chrome') { $failures += "the test Chrome was saved by the '$($app[0].adapter)' adapter" }
    if ($app[0].launch.args.Count -ne 1 -or $app[0].launch.args[0] -ne "--user-data-dir=$dataDir") { $failures += "saved arguments are not just the data folder: $($app[0].launch.args -join ' ')" }
    if (@($app[0].windows | Where-Object { -not $_.aumid }).Count -gt 0) { $failures += 'a test window has no window ID, so its profile is not known' }
    if (@($app[0].windows | ForEach-Object { $_.aumid } | Select-Object -Unique).Count -ne 2) { $failures += 'the two profiles do not have different window IDs' }

    # --- End the test Chrome ---------------------------------------------------------------------
    if ($End -eq 'endsession') {
        foreach ($h in Get-TestWindows) { [ChromeSmoke]::EndSession($h) }
        $exited = Wait-Until { (Get-TestProcesses).Count -eq 0 } 15000
        Write-Host "  the test Chrome exited on the end-session messages: $exited"
        if (-not $exited) { $failures += 'the test Chrome did not exit on the end-session messages' }
    }
    Stop-TestChrome
    if ((Get-TestWindows).Count -ne 0) { throw 'test windows are still open' }

    # A new profile gets a "What's New" tab on its second start, which would hide one of the
    # test pages. Tell this profile it has seen it.
    $statePath = Join-Path $dataDir 'Local State'
    $state = Get-Content $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
    if (-not $state.browser) { $state | Add-Member -NotePropertyName browser -NotePropertyValue ([pscustomobject]@{}) }
    $state.browser | Add-Member -NotePropertyName last_whats_new_version -NotePropertyValue 9999 -Force
    # With more than one profile Chrome shows its profile picker at start-up and restores
    # nothing, until "Show on startup" is unticked there. -Picker leaves it on.
    if (-not $Picker) { $state.profile | Add-Member -NotePropertyName show_picker_on_startup -NotePropertyValue $false -Force }
    [IO.File]::WriteAllText($statePath, ($state | ConvertTo-Json -Depth 64 -Compress), (New-Object Text.UTF8Encoding $false))

    # --- Dry run must start nothing ----------------------------------------------------------
    $expected = if ($Picker) { @('Alpha', 'Beta') } else { @('Alpha', 'Beta', 'Gamma') }
    $dry = Invoke-Reopener restore --dry-run --only ReopenerChrome --file $snapshot
    if (-not ($dry -match "1 app\(s\) would be started, to open $($expected.Count) window\(s\)")) { $failures += "dry run: $($dry | Select-Object -Last 4)" }
    if ($Picker -and -not ($dry -match 'profile picker')) { $failures += 'dry run did not explain why one profile is left out' }
    if (-not ($dry -match '--restore-last-session')) { $failures += 'dry run does not show --restore-last-session' }
    if ((Get-TestProcesses).Count -ne 0) { $failures += 'dry run started something' }

    # --- Restore ---------------------------------------------------------------------------------
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $out = & $Exe restore --only ReopenerChrome --file $snapshot
    $exit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    Write-Host "  restore took $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s"
    if ($exit -ne 0) { $failures += "restore exited with $exit" }
    if (-not ($out -match 'Started 1 app\(s\)')) { $failures += 'restore did not start Chrome exactly once' }

    Start-Sleep -Seconds 2   # Chrome may still be applying its own remembered positions
    foreach ($name in $expected) {
        $found = Get-TestWindows $name
        if ($found.Count -ne 1) { $failures += "$($found.Count) windows on page $name after restore, expected 1"; continue }
        $diff = Get-MaxEdgeDiff (Get-NormalRect $found[0]) $rects[$name]
        Write-Host "  $name  back with its page, off by $diff px"
        if ($diff -gt $tolerance) { $failures += "window $name came back $diff px off" }
    }
    $all = [ChromeSmoke]::Windows()
    $testBrowser = @(Get-TestProcesses | ForEach-Object { $_.ProcessId })
    $extra = @($all.Keys | Where-Object { $testBrowser -contains [ChromeSmoke]::ProcessOf($_) -and $all[$_] -notlike 'ReopenerChrome*' })
    if ($extra.Count -ne 0) { $failures += "the test Chrome has $($extra.Count) extra window(s): $(($extra | ForEach-Object { $all[$_] }) -join '; ')" }

    # --- A second restore starts nothing -----------------------------------------------------
    $again = Invoke-Reopener restore --only ReopenerChrome --file $snapshot
    if ($again -match 'Started') { $failures += 'second restore started something' }
    if ((Get-TestWindows).Count -ne $expected.Count) { $failures += "second restore left $((Get-TestWindows).Count) test windows, expected $($expected.Count)" }

    # --- Your own windows stayed put -----------------------------------------------------------
    $ownAfter = Get-OwnWindows
    foreach ($h in $ownBefore.Keys) {
        if (-not $ownAfter.ContainsKey($h)) { $failures += 'one of your own Chrome windows is gone' }
        elseif ($ownAfter[$h] -ne $ownBefore[$h]) { $failures += "one of your own Chrome windows moved: $($ownBefore[$h]) -> $($ownAfter[$h])" }
    }
    Write-Host "  your own Chrome windows: $($ownBefore.Count) before, $($ownAfter.Count) after"
}
catch {
    $failures += "$_"
}
finally {
    Stop-TestChrome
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
