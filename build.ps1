<#
.SYNOPSIS
  Configure, build and (optionally) test Reopener.

.DESCRIPTION
  Finds Visual Studio through vswhere, enters its developer shell, and drives the
  VS-bundled CMake and Ninja. Nothing needs to be on PATH beforehand.

.EXAMPLE
  .\build.ps1                 # debug build
  .\build.ps1 -Config release
  .\build.ps1 -Test           # build, then run unit tests
#>
param(
    [ValidateSet('debug', 'release')]
    [string]$Config = 'debug',
    [switch]$Test,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

$installerDir = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
$vswhere = Join-Path $installerDir 'vswhere.exe'
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found at $vswhere. Is Visual Studio installed?" }

$vs = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'No Visual Studio installation with the C++ toolset was found.' }

if (-not $env:VSCMD_VER) {
    # The developer shell calls vswhere by bare name.
    $env:PATH = "$installerDir;$env:PATH"
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation `
        -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}

if ($Clean -and (Test-Path "build\$Config")) { Remove-Item -Recurse -Force "build\$Config" }

cmake --preset $Config
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build --preset $Config
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    ctest --preset $Config
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Built build\$Config\reopener.exe"
