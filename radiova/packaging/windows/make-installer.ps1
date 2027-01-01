# ============================================================================
# make-installer.ps1 — end-to-end: configure, build, stage, NSIS compile
#
# Usage:
#   .\make-installer.ps1 -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" `
#                        -PgDir "C:\PostgreSQL\pgsql" `
#                        [-QtBin "C:\Qt\6.10.0\msvc2022_64\bin"] `
#                        [-Version 0.1.0] [-BuildDir ..\..\build-win]
#
# Requires: CMake, Qt 6 (windeployqt on PATH or -QtBin), VTK + GDCM Windows
# builds, PostgreSQL Windows binaries (extracted pgsql folder), NSIS 3.x
# (makensis on PATH or $env:NSIS_HOME).
# ============================================================================
param(
    [Parameter(Mandatory=$true)][string]$VtkBin,
    [Parameter(Mandatory=$true)][string]$GdcmBin,
    [Parameter(Mandatory=$true)][string]$PgDir,
    [string]$QtBin         = "",
    [string]$VcRuntimeDir  = "",
    [string]$Version       = "0.1.0",
    [string]$BuildDir      = "$PSScriptRoot\..\..\build-win",
    [string]$Generator     = ""        # e.g. "Visual Studio 17 2022" or "Ninja"
)

$ErrorActionPreference = "Stop"
$src = (Resolve-Path "$PSScriptRoot\..\..").Path

# 1. Configure if needed ------------------------------------------------------
if (!(Test-Path "$BuildDir\CMakeCache.txt")) {
    Write-Host "Configuring $BuildDir ..." -ForegroundColor Cyan
    $genArgs = @()
    if ($Generator -ne "") { $genArgs = @("-G", $Generator) }
    cmake -S "$src" -B "$BuildDir" $genArgs `
        -DCMAKE_BUILD_TYPE=Release `
        -DRADIOVA_DEPLOY_DIRS="$VtkBin;$GdcmBin;$QtBin" | Out-Host
}

# 2. Stage --------------------------------------------------------------------
& "$PSScriptRoot\collect-deps.ps1" -BuildDir $BuildDir `
    -VtkBin $VtkBin -GdcmBin $GdcmBin -PgDir $PgDir -QtBin $QtBin `
    -VcRuntimeDir $VcRuntimeDir | Out-Host

# 3. NSIS ---------------------------------------------------------------------
$makensis = "makensis"
if ($env:NSIS_HOME -and (Test-Path "$env:NSIS_HOME\makensis.exe")) {
    $makensis = "$env:NSIS_HOME\makensis.exe"
}
Write-Host "Compiling NSIS installer ..." -ForegroundColor Cyan
Push-Location $PSScriptRoot
try {
    & $makensis "/DAPP_VERSION=$Version" "radiova.nsi" | Out-Host
} finally { Pop-Location }

$out = "$PSScriptRoot\RadiovaSetup-$Version-x64.exe"
if (Test-Path $out) {
    Write-Host ""
    Write-Host "DONE: $out  ($([math]::Round((Get-Item $out).Length/1MB,1)) MB)" -ForegroundColor Green
} else {
    throw "NSIS did not produce $out"
}
