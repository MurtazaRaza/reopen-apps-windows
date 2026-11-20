<#
.SYNOPSIS
  End-to-end check of the Unity adapter, using a stand-in program instead of Unity.

.DESCRIPTION
  A real editor takes minutes to open a project and needs a licence, so this copies the test
  helper to a file called Unity.exe. To Reopener it looks like an editor: same program name,
  same window class, a title that starts with the project name, and the same kind of command
  line the Unity Hub uses, including arguments that must never be stored.

  Checks that only -projectPath reaches the snapshot; that with project Beta open and project
  Alpha closed, Alpha is started and Beta is not taken for it; that both come back in place
  with only -projectPath; that a second restore starts nothing; and that a project whose
  folder is gone is reported and not started.

  Your real Unity editors are not touched, and the script checks that they did not move.
  Exits 0 on pass, 1 on failure.
#>
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\build\debug\reopener.exe')
)

$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$helper = Join-Path (Split-Path $Exe) 'fakeapp.exe'
$tolerance = 8

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class UnitySmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
}
'@

[void][UnitySmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))
$SWP_NOZORDER = 0x4; $SWP_NOACTIVATE = 0x10

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 3000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 50
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object UnitySmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][UnitySmoke]::GetWindowPlacement($h, [ref]$p)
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

$root = Join-Path $env:TEMP "ReopenerUnity-$PID"
$editor = Join-Path $root 'Editor\Unity.exe'
$projects = @{ A = (Join-Path $root 'Projects\ReopenerUnity Alpha'); B = (Join-Path $root 'Projects\ReopenerUnity Beta') }
$snapshot = Join-Path $env:TEMP "reopener-unity-$PID.json"
$failures = @()

# Stand-in editors, and separately the real ones.
function Get-Editors([string]$Name = '*') {
    @(Get-Process Unity -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $editor -and $_.MainWindowTitle -like "ReopenerUnity $Name - *" })
}
function Get-RealEditors {
    $state = @{}
    foreach ($p in @(Get-Process Unity -ErrorAction SilentlyContinue | Where-Object { $_.Path -ne $editor -and $_.MainWindowHandle -ne 0 })) {
        $state["$($p.Id)"] = (Get-NormalRect $p.MainWindowHandle) -join ','
    }
    $state
}
function Close-Editors([string]$Name = '*') {
    foreach ($p in Get-Editors $Name) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    if (-not (Wait-Until { (Get-Editors $Name).Count -eq 0 } 5000)) { throw "stand-in editor $Name did not close" }
}
function Get-CommandLine($process) { (Get-CimInstance Win32_Process -Filter "ProcessId = $($process.Id)").CommandLine }

function Test-Layout([string]$Label, [string[]]$Keys) {
    $problems = @()
    foreach ($key in $Keys) {
        $found = Get-Editors $(if ($key -eq 'A') { 'Alpha' } else { 'Beta' })
        if ($found.Count -ne 1) { $problems += "$Label`: $($found.Count) editors on project $key, expected 1"; continue }
        $diff = Get-MaxEdgeDiff (Get-NormalRect $found[0].MainWindowHandle) $script:rects[$key]
        $line = Get-CommandLine $found[0]
        $clean = $line -notmatch 'hub|licens|token|cloud'
        Write-Host ("  {0}  off by {1} px, arguments clean: {2}" -f $key, $diff, $clean)
        if ($diff -gt $tolerance) { $problems += "$Label`: editor $key is $diff px off" }
        if (-not $clean) { $problems += "$Label`: editor $key was started with Hub arguments: $line" }
        if ($line -notlike "*-projectPath*$($projects[$key])*") { $problems += "$Label`: editor $key was not started on its project: $line" }
    }
    $problems
}

try {
    if (-not (Test-Path $helper)) { throw "the test helper is not built: $helper" }
    $realBefore = Get-RealEditors

    # --- Arrange -----------------------------------------------------------------------------
    New-Item -ItemType Directory -Path (Split-Path $editor) -Force | Out-Null
    Copy-Item $helper $editor
    foreach ($key in 'A', 'B') { New-Item -ItemType Directory -Path (Join-Path $projects[$key] 'ProjectSettings') -Force | Out-Null }

    # The command line a Hub-started editor has, with a made-up secret in it.
    foreach ($key in 'A', 'B') {
        Start-Process $editor -ArgumentList @(
            '-projectpath', "`"$($projects[$key])`"", '-useHub', '-hubIPC', '-cloudEnvironment', 'production',
            '-licensingIpc', 'LicenseClient-test', '-accessToken', 'SECRET123')
    }
    if (-not (Wait-Until { (Get-Editors).Count -eq 2 } 15000)) { throw 'the stand-in editors did not appear' }
    $a = (Get-Editors 'Alpha')[0]; $b = (Get-Editors 'Beta')[0]
    [void][UnitySmoke]::SetWindowPos($a.MainWindowHandle, [IntPtr]::Zero, 220, 160, 1000, 700, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    [void][UnitySmoke]::SetWindowPos($b.MainWindowHandle, [IntPtr]::Zero, 520, 320, 900, 620, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    Start-Sleep -Milliseconds 300
    $rects = @{ A = (Get-NormalRect $a.MainWindowHandle); B = (Get-NormalRect $b.MainWindowHandle) }

    Invoke-Reopener save --file $snapshot | Out-Null

    # --- Nothing of the Hub reaches the snapshot ---------------------------------------------
    $text = Get-Content $snapshot -Raw -Encoding UTF8
    foreach ($word in 'SECRET123', 'licensingIpc', 'LicenseClient', 'hubIPC', 'cloudEnvironment', 'accessToken') {
        if ($text -match $word) { $failures += "the snapshot contains '$word'" }
    }
    $json = $text | ConvertFrom-Json
    $saved = @($json.apps | Where-Object { $_.exe -eq $editor })
    if ($saved.Count -ne 2) { $failures += "the snapshot holds $($saved.Count) stand-in editors, expected 2" }
    foreach ($app in $saved) {
        if ($app.adapter -ne 'unity') { $failures += "a stand-in editor was saved by the '$($app.adapter)' adapter" }
        if ($app.launch.args.Count -ne 2 -or $app.launch.args[0] -ne '-projectPath') { $failures += "saved arguments are not just the project: $($app.launch.args -join ' ')" }
    }

    # --- Project Beta open, project Alpha closed ----------------------------------------------
    Close-Editors 'Alpha'
    $betaId = (Get-Editors 'Beta')[0].Id
    [void][UnitySmoke]::SetWindowPos((Get-Editors 'Beta')[0].MainWindowHandle, [IntPtr]::Zero, 700, 400, 900, 620, $SWP_NOZORDER -bor $SWP_NOACTIVATE)
    $dry = Invoke-Reopener restore --dry-run --only ReopenerUnity --file $snapshot
    if (-not ($dry -match '1 app\(s\) would be started, to open 1 window\(s\)')) { $failures += "dry run with Beta open: $($dry | Select-Object -Last 4)" }

    $out = & $Exe restore --only ReopenerUnity --file $snapshot
    $exit = $LASTEXITCODE
    $out | ForEach-Object { Write-Host $_ }
    if ($exit -ne 0) { $failures += "restore with Beta open exited with $exit" }
    if (-not ($out -match '1 reopened, 1 moved')) { $failures += 'restore with Beta open did not reopen Alpha and move Beta back' }
    Write-Host '  with Beta open and Alpha closed:'
    $failures += Test-Layout 'Beta open' @('A')
    $beta = Get-Editors 'Beta'
    if ($beta.Count -ne 1 -or $beta[0].Id -ne $betaId) { $failures += 'the open Beta editor was replaced or doubled' }
    elseif ((Get-MaxEdgeDiff (Get-NormalRect $beta[0].MainWindowHandle) $rects.B) -gt $tolerance) { $failures += 'Beta was not put back in its own place' }

    # --- Both closed ----------------------------------------------------------------------------
    Close-Editors
    $out = & $Exe restore --only ReopenerUnity --file $snapshot
    if ($LASTEXITCODE -ne 0) { $failures += "restore of both editors exited with $LASTEXITCODE" }
    if (-not ($out -match 'Started 2 app\(s\)')) { $failures += "restore of both editors: $($out | Select-Object -Last 2)" }
    Write-Host '  with both closed:'
    $failures += Test-Layout 'both closed' @('A', 'B')

    $again = Invoke-Reopener restore --only ReopenerUnity --file $snapshot
    if ($again -match 'Started') { $failures += 'second restore started something' }
    if ((Get-Editors).Count -ne 2) { $failures += "second restore left $((Get-Editors).Count) stand-in editors, expected 2" }

    # --- A project whose folder is gone ---------------------------------------------------------
    Close-Editors 'Beta'
    Remove-Item $projects.B -Recurse -Force
    $gone = & $Exe restore --only ReopenerUnity --file $snapshot
    Write-Host "  project folder gone: exit $LASTEXITCODE"
    if (-not ($gone -match 'project folder is gone')) { $failures += "a missing project was not reported: $($gone | Select-Object -Last 3)" }
    Start-Sleep -Milliseconds 500
    if ((Get-Editors 'Beta').Count -ne 0) { $failures += 'an editor was started on a project that is gone' }

    # --- Your real editors stayed put ------------------------------------------------------------
    $realAfter = Get-RealEditors
    foreach ($id in $realBefore.Keys) {
        if (-not $realAfter.ContainsKey($id)) { $failures += 'one of your real Unity editors is gone' }
        elseif ($realAfter[$id] -ne $realBefore[$id]) { $failures += "one of your real Unity editors moved: $($realBefore[$id]) -> $($realAfter[$id])" }
    }
    Write-Host "  your real Unity editors: $($realBefore.Count) before, $($realAfter.Count) after"
}
catch {
    $failures += "$_"
}
finally {
    foreach ($p in @(Get-Process Unity -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $editor })) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 300
    Remove-Item $snapshot -ErrorAction SilentlyContinue
    Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
