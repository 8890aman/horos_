# ============================================================================
# collect-deps.ps1 — stage Radiova + all runtime DLLs for the NSIS installer
#
# Usage (PowerShell, x64 Native Tools / normal shell both fine):
#   .\collect-deps.ps1 -BuildDir ..\..\build-win `
#                      -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" `
#                      [-QtBin "C:\Qt\6.10.0\msvc2022_64\bin"]
#
# Result: packaging\windows\staging\  with radiova.exe, all DLLs, Qt plugins.
# ============================================================================
param(
    [Parameter(Mandatory=$true)][string]$BuildDir,
    [string]$VtkBin  = "",
    [string]$GdcmBin = "",
    [string]$QtBin   = "",
    [string]$Config  = "Release",
    [string]$Out     = "$PSScriptRoot\staging"
)

$ErrorActionPreference = "Stop"
$src = Resolve-Path "$PSScriptRoot\.."

Write-Host "== Radiova dependency staging ==" -ForegroundColor Cyan

# --- 1. Configure deploy dirs so cmake --install resolves VTK/GDCM DLLs -----
$deployDirs = @($VtkBin, $GdcmBin, $QtBin) | Where-Object { $_ -ne "" }
if ($deployDirs.Count -gt 0) {
    $deployArg = ($deployDirs -join ";")
    Write-Host "[1/5] Reconfiguring with RADIOVA_DEPLOY_DIRS=$deployArg"
    cmake -S "$src" -B "$BuildDir" -DRADIOVA_DEPLOY_DIRS="$deployArg" | Out-Host
}

# --- 2. Build ----------------------------------------------------------------
Write-Host "[2/5] Building radiova ($Config)"
cmake --build "$BuildDir" --config $Config --parallel | Out-Host

# --- 3. cmake --install -> staging (exe + transitive DLL closure) ------------
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
Write-Host "[3/5] Staging into $Out"
cmake --install "$BuildDir" --config $Config --prefix "$Out" | Out-Host

$exe = "$Out\radiova.exe"
if (!(Test-Path $exe)) { throw "radiova.exe not staged — check build output" }

# --- 4. windeployqt: Qt plugins (platforms, sqldrivers, styles, tls...) ------
Write-Host "[4/5] Running windeployqt"
$windeployqt = "windeployqt"
if ($QtBin -ne "" -and (Test-Path "$QtBin\windeployqt.exe")) {
    $windeployqt = "$QtBin\windeployqt.exe"
}
& $windeployqt --release --compiler-runtime --no-translations --no-system-d3d-compiler $exe | Out-Host

# --- 5. Sanity checks ---------------------------------------------------------
Write-Host "[5/5] Verifying staging"
$required = @("$Out\platforms\qwindows.dll", "$Out\sqldrivers\qsqlite.dll")
foreach ($f in $required) {
    if (!(Test-Path $f)) { Write-Warning "MISSING: $f" }
}
$dllCount = (Get-ChildItem "$Out\*.dll").Count
if (!(Test-Path "$Out\platforms\qwindows.dll")) { throw "Qt platform plugin missing — windeployqt failed" }

$sizeMB = [math]::Round(((Get-ChildItem -Recurse $Out | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host ""
Write-Host "Staged: $dllCount DLLs, $sizeMB MB -> $Out" -ForegroundColor Green
Write-Host "Next:   makensis /DAPP_VERSION=0.1.0 `"$PSScriptRoot\radiova.nsi`"" -ForegroundColor Green
