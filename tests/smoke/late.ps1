<#
.SYNOPSIS
  Checks that a window an app replaces after the restore has finished waiting for it is still
  found and placed.

.DESCRIPTION
  Two test windows are saved and closed. On restore, A shows a first window, closes it after
  4 s and opens its real one 12 s later; B is slow and shows its window after 10 s, as Unity
  does. So the restore's last look, once B is in, finds A's first window gone and must wait
  for its replacement. Seen at a real sign-in with Word and Chrome.
  Uses its own data folder and snapshot; nothing of yours is touched. Exits 0 on pass.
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
public static class LateSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
}
'@
[void][LateSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object LateSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][LateSmoke]::GetWindowPlacement($h, [ref]$p)
    @($p.normal.L, $p.normal.T, $p.normal.R, $p.normal.B)
}

function Get-TestProcesses([string]$Name = '*') {
    @(Get-Process powershell -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle -like "ReopenerLate $Name" })
}
function Get-AllTestProcesses {
    @(Get-CimInstance Win32_Process -Filter "Name = 'powershell.exe'" | Where-Object { $_.CommandLine -like '*late-window.ps1*ReopenerLate*' })
}

$dataDir = Join-Path $env:TEMP "ReopenerLate-$PID"
$snapshot = Join-Path $dataDir 'snapshot.json'
$child = Join-Path $PSScriptRoot 'late-window.ps1'
$failures = @()
$savedData = $env:REOPENER_DATA_DIR

try {
    New-Item -ItemType Directory -Path $dataDir -Force | Out-Null
    $env:REOPENER_DATA_DIR = $dataDir
    if ((Get-AllTestProcesses).Count -gt 0) { throw 'test windows from an earlier run are still open' }

    foreach ($name in 'A', 'B') {
        Start-Process powershell -ArgumentList @(
            '-NoProfile', '-WindowStyle', 'Hidden', '-File', "`"$child`"", '-Title', "`"ReopenerLate $name`"")
    }
    foreach ($name in 'A', 'B') {
        if (-not (Wait-Until { (Get-TestProcesses $name).Count -eq 1 } 20000)) { throw "test window $name did not appear" }
    }
    $a = (Get-TestProcesses 'A')[0].MainWindowHandle; $b = (Get-TestProcesses 'B')[0].MainWindowHandle
    [void][LateSmoke]::SetWindowPos($a, [IntPtr]::Zero, 250, 160, 900, 600, 0x14)
    [void][LateSmoke]::SetWindowPos($b, [IntPtr]::Zero, 560, 320, 800, 600, 0x14)
    Start-Sleep -Milliseconds 300
    $rects = @{ A = (Get-NormalRect $a); B = (Get-NormalRect $b) }

    & $Exe save --file $snapshot | Out-Null
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $json.apps = @($json.apps | Where-Object { @($_.windows | Where-Object { $_.title -like 'ReopenerLate *' }).Count -gt 0 })
    if ($json.apps.Count -ne 2) { throw "the snapshot holds $($json.apps.Count) test apps, expected 2" }
    foreach ($app in $json.apps) {
        if ($app.windows[0].title -eq 'ReopenerLate A') { $app.launch.args += @('-FirstFor', '4', '-Gap', '12') }
        else { $app.launch.args += @('-Delay', '10') }
    }
    [IO.File]::WriteAllText($snapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
    foreach ($p in Get-AllTestProcesses) { Stop-Process -Id $p.ProcessId -Force }
    if (-not (Wait-Until { (Get-AllTestProcesses).Count -eq 0 } 5000)) { throw 'test windows did not close' }

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $out = & $Exe restore --file $snapshot
    $code = $LASTEXITCODE
    $out | ForEach-Object { Write-Host "    $_" }
    Write-Host "  restore took $([math]::Round($timer.Elapsed.TotalSeconds, 1)) s, exit $code"
    if ($code -ne 0) { $failures += "restore exited with $code" }
    if (-not (($out -join "`n") -match '2 reopened')) { $failures += 'the restore did not report 2 windows reopened' }
    if (-not (($out -join "`n") -match 'Waiting up to \d+ s')) { $failures += 'the restore did not wait for the replaced window (the test timing may be off)' }
    foreach ($name in 'A', 'B') {
        $found = Get-TestProcesses $name
        if ($found.Count -ne 1) { $failures += "$($found.Count) windows named $name after the restore, expected 1"; continue }
        $diff = 0; $now = Get-NormalRect $found[0].MainWindowHandle
        for ($i = 0; $i -lt 4; $i++) { $diff = [math]::Max($diff, [math]::Abs($now[$i] - $rects[$name][$i])) }
        Write-Host "  $name back, off by $diff px"
        if ($diff -gt $tolerance) { $failures += "window $name came back $diff px off" }
    }
    $log = Get-Content (Join-Path $dataDir 'logs\reopener.log') -Raw
    if ($log -notmatch "taken for 'ReopenerLate A'") { $failures += 'the log does not say which window was taken' }
}
catch {
    $failures += "$_"
}
finally {
    foreach ($p in Get-AllTestProcesses) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
    $env:REOPENER_DATA_DIR = $savedData
    Start-Sleep -Milliseconds 300
    Remove-Item $dataDir -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
