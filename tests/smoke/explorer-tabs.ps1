<#
.SYNOPSIS
  Checks that an Explorer window comes back with all its tabs when config.json has
  "explorerTabs": true.

.DESCRIPTION
  Opens one Explorer window on three folders under %TEMP% (the extra tabs are added with the
  same Explorer command Reopener uses), saves it, marks its middle tab as the one that was
  showing, closes it and restores it with --only, so no other Explorer window is touched.
  Expected: three tabs, in the order the others first and the one that was showing last,
  showing that one, in place. Uses its own data folder for the settings.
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
public static class TabSmoke {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct WINDOWPLACEMENT {
        public int length, flags, showCmd, minX, minY, maxX, maxY; public RECT normal;
    }
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr h, ref WINDOWPLACEMENT p);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
}
'@
[void][TabSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4))

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 5000) {
    $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
    while (-not (& $Condition)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 100
    }
    $true
}

function Get-NormalRect([IntPtr]$h) {
    $p = New-Object TabSmoke+WINDOWPLACEMENT
    $p.length = 44
    [void][TabSmoke]::GetWindowPlacement($h, [ref]$p)
    @($p.normal.L, $p.normal.T, $p.normal.R, $p.normal.B)
}

function Invoke-Reopener {
    $out = & $Exe @args
    if ($LASTEXITCODE -ne 0) { throw "reopener $($args -join ' ') exited with $LASTEXITCODE`n$($out -join "`n")" }
    $out
}

$shell = New-Object -ComObject Shell.Application
function Get-Tabs([long]$Hwnd) { @($shell.Windows() | Where-Object { $_.HWND -eq $Hwnd }) }
function Get-TestHwnds { @($shell.Windows() | Where-Object { $_.LocationURL -like '*ReopenerTabs-*' } | ForEach-Object { $_.HWND } | Select-Object -Unique) }
function Close-TestWindows {
    # Closing a window with tabs closes one tab at a time.
    for ($i = 0; $i -lt 10 -and (Get-TestHwnds).Count -gt 0; $i++) {
        foreach ($h in Get-TestHwnds) { [void][TabSmoke]::PostMessage([IntPtr]$h, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
        Start-Sleep -Milliseconds 600
    }
    if ((Get-TestHwnds).Count -gt 0) { throw 'the test Explorer window did not close' }
}

$root = Join-Path $env:TEMP "ReopenerTabs-$PID"
$folders = 'ReopenerTabs One', 'ReopenerTabs Two', 'ReopenerTabs Three' | ForEach-Object { Join-Path $root $_ }
$dataDir = Join-Path $env:TEMP "ReopenerTabsData-$PID"
$snapshot = Join-Path $dataDir 'snapshot.json'
$failures = @()
$savedData = $env:REOPENER_DATA_DIR

try {
    foreach ($f in $folders) { New-Item -ItemType Directory -Path $f -Force | Out-Null }
    New-Item -ItemType Directory -Path $dataDir -Force | Out-Null
    $env:REOPENER_DATA_DIR = $dataDir
    [IO.File]::WriteAllText((Join-Path $dataDir 'config.json'), '{ "explorerTabs": true }', (New-Object Text.UTF8Encoding $false))

    # --- One window, three tabs ------------------------------------------------------------------
    Start-Process explorer.exe "`"$($folders[0])`""
    if (-not (Wait-Until { (Get-TestHwnds).Count -eq 1 } 10000)) { throw 'the test Explorer window did not open' }
    $hwnd = (Get-TestHwnds)[0]
    Start-Sleep -Milliseconds 500
    foreach ($f in $folders[1..2]) {
        $count = (Get-Tabs $hwnd).Count
        [void][TabSmoke]::PostMessage([IntPtr]$hwnd, 0x0111, [IntPtr]0xA21B, [IntPtr]::Zero)
        if (-not (Wait-Until { (Get-Tabs $hwnd).Count -gt $count } 5000)) { throw 'Explorer did not add a tab' }
        (Get-Tabs $hwnd | Where-Object { $_.LocationURL -eq '' } | Select-Object -First 1).Navigate2($f)
        Start-Sleep -Milliseconds 700
    }
    [void][TabSmoke]::SetWindowPos([IntPtr]$hwnd, [IntPtr]::Zero, 260, 180, 1000, 650, 0x14)
    Start-Sleep -Milliseconds 500
    $rect = Get-NormalRect ([IntPtr]$hwnd)

    # --- Save; say the middle tab was showing ----------------------------------------------------
    Invoke-Reopener save | Out-Null
    $json = Get-Content $snapshot -Raw -Encoding UTF8 | ConvertFrom-Json
    $app = $json.apps | Where-Object { $_.adapter -eq 'explorer' } | Select-Object -First 1
    $window = $app.windows | Where-Object { [long]$_.hwnd -eq [long]$hwnd }
    if (-not $window) { throw 'the test window was not saved' }
    $saved = @($window.adapterData.tabs)
    if ($saved.Count -ne 3) { throw "saved $($saved.Count) tabs, expected 3" }
    $window.adapterData.active = 1
    $window.title = 'ReopenerTabs Two - File Explorer'
    [IO.File]::WriteAllText($snapshot, ($json | ConvertTo-Json -Depth 32), (New-Object Text.UTF8Encoding $false))
    Write-Host "  saved: $(($saved | ForEach-Object { Split-Path $_ -Leaf }) -join ', '); marked 'Two' as showing"

    # --- Close and restore ------------------------------------------------------------------------
    Close-TestWindows
    $out = Invoke-Reopener restore --only 'ReopenerTabs Two'
    $out | Where-Object { $_ -match 'ReopenerTabs|reopened' } | ForEach-Object { Write-Host "    $_" }
    if (-not (Wait-Until { (Get-TestHwnds).Count -eq 1 -and (Get-Tabs (Get-TestHwnds)[0]).Count -eq 3 } 10000)) {
        $failures += "after the restore: $((Get-TestHwnds).Count) windows, $(if ((Get-TestHwnds).Count) { (Get-Tabs (Get-TestHwnds)[0]).Count }) tabs; expected 1 window with 3 tabs"
    } else {
        $back = (Get-TestHwnds)[0]
        Start-Sleep -Milliseconds 800
        $tabs = Get-Tabs $back | ForEach-Object { Split-Path ([uri]$_.LocationURL).LocalPath -Leaf }
        $expected = 'ReopenerTabs One', 'ReopenerTabs Three', 'ReopenerTabs Two'
        Write-Host "  restored tabs: $($tabs -join ', ')"
        if (($tabs -join '|') -ne ($expected -join '|')) { $failures += "tabs came back as $($tabs -join ', '), expected $($expected -join ', ')" }
        $check = Join-Path $dataDir 'check.json'
        Invoke-Reopener save --file $check | Out-Null
        $live = (Get-Content $check -Raw -Encoding UTF8 | ConvertFrom-Json).apps.windows | Where-Object { [long]$_.hwnd -eq [long]$back }
        if ($live.adapterData.active -ne 2) { $failures += "the tab showing is number $($live.adapterData.active + 1), expected 3 (Two)" }
        $now = Get-NormalRect ([IntPtr]$back)
        $diff = 0; for ($i = 0; $i -lt 4; $i++) { $diff = [math]::Max($diff, [math]::Abs($now[$i] - $rect[$i])) }
        Write-Host "  showing: $(Split-Path $live.adapterData.tabs[$live.adapterData.active] -Leaf); off by $diff px"
        if ($diff -gt $tolerance) { $failures += "the window came back $diff px off" }
    }
}
catch {
    $failures += "$_"
}
finally {
    try { Close-TestWindows } catch { $failures += "cleanup: $_" }
    $env:REOPENER_DATA_DIR = $savedData
    Remove-Item $root -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item $dataDir -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    Write-Host "`nFAIL" -ForegroundColor Red
    $failures | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "`nPASS" -ForegroundColor Green
exit 0
