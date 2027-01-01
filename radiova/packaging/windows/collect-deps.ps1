# ============================================================================
# collect-deps.ps1 — stage Radiova + all runtime DLLs for the NSIS installer
#
# Usage (PowerShell, x64 Native Tools / normal shell both fine):
#   .\collect-deps.ps1 -BuildDir ..\..\build-win `
#                      -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" `
#                      -PgDir "C:\PostgreSQL\pgsql" `
#                      [-QtBin "C:\Qt\6.10.0\msvc2022_64\bin"]
#
# Result: packaging\windows\staging\  with radiova.exe, all DLLs, Qt plugins,
# and the bundled PostgreSQL runtime (pgsql\).
# ============================================================================
param(
    [Parameter(Mandatory=$true)][string]$BuildDir,
    [string]$VtkBin  = "",
    [string]$GdcmBin = "",
    [string]$QtBin   = "",
    [string]$PgDir   = "",
    [string]$VcRuntimeDir = "",
    [string]$Config  = "Release",
    [string]$Out     = "$PSScriptRoot\staging"
)

$ErrorActionPreference = "Stop"
$src = (Resolve-Path "$PSScriptRoot\..\..").Path

Write-Host "== Radiova dependency staging ==" -ForegroundColor Cyan

# --- 1. Configure deploy dirs so cmake --install resolves VTK/GDCM DLLs -----
$deployDirs = @($VtkBin, $GdcmBin, $QtBin) | Where-Object { $_ -ne "" }
if ($deployDirs.Count -gt 0) {
    $deployArg = ($deployDirs -join ";")
    Write-Host "[1/6] Reconfiguring with RADIOVA_DEPLOY_DIRS=$deployArg"
    cmake -S "$src" -B "$BuildDir" -DRADIOVA_DEPLOY_DIRS="$deployArg" | Out-Host
}

# --- 2. Build ----------------------------------------------------------------
Write-Host "[2/6] Building radiova ($Config)"
cmake --build "$BuildDir" --config $Config --parallel | Out-Host

# --- 3. cmake --install -> staging (exe + transitive DLL closure) ------------
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
Write-Host "[3/6] Staging into $Out"
cmake --install "$BuildDir" --config $Config --prefix "$Out" | Out-Host

$exe = "$Out\radiova.exe"
if (!(Test-Path $exe)) { throw "radiova.exe not staged — check build output" }

# --- 4. windeployqt: Qt plugins (platforms, sqldrivers, styles, tls...) ------
Write-Host "[4/6] Running windeployqt"
$windeployqt = "windeployqt"
if ($QtBin -ne "" -and (Test-Path "$QtBin\windeployqt.exe")) {
    $windeployqt = "$QtBin\windeployqt.exe"
}
& $windeployqt --release --compiler-runtime --no-translations --no-system-d3d-compiler $exe | Out-Host

# --- 5. PostgreSQL runtime (bundled local catalog server) --------------------
Write-Host "[5/6] Staging PostgreSQL runtime"
if ($PgDir -eq "") {
    throw "PostgreSQL Windows binaries are required: pass -PgDir <path to the extracted pgsql folder>."
}
$pgRoot = (Resolve-Path $PgDir).Path
foreach ($name in @("pg_ctl.exe", "initdb.exe", "postgres.exe")) {
    if (!(Test-Path "$pgRoot\bin\$name")) {
        throw "PostgreSQL runtime not found in $pgRoot\bin (missing $name)."
    }
}

$pgOut = "$Out\pgsql"
New-Item -ItemType Directory -Force "$pgOut\bin", "$pgOut\lib", "$pgOut\share" | Out-Null

foreach ($name in @("initdb.exe", "pg_ctl.exe", "postgres.exe")) {
    Copy-Item "$pgRoot\bin\$name" "$pgOut\bin\$name"
}
# DLLs the server and its tools load from bin\ (skip pgAdmin/StackBuilder extras).
$pgDllPatterns = @(
    "libpq*.dll", "libssl-*.dll", "libcrypto-*.dll", "icu*.dll",
    "libintl-*.dll", "libiconv-*.dll", "liblz4*.dll", "libzstd*.dll",
    "libxml2*.dll", "zlib*.dll"
)
foreach ($pattern in $pgDllPatterns) {
    Get-ChildItem "$pgRoot\bin" -Filter $pattern -File -ErrorAction SilentlyContinue |
        ForEach-Object { Copy-Item $_.FullName "$pgOut\bin\$($_.Name)" }
}
# Encoding conversions, plpgsql and other server modules.
Get-ChildItem "$pgRoot\lib" -Filter "*.dll" -File -ErrorAction SilentlyContinue |
    ForEach-Object { Copy-Item $_.FullName "$pgOut\lib\$($_.Name)" }
# initdb needs the .bki/.sql templates, timezone data and extension files.
Copy-Item "$pgRoot\share\*" "$pgOut\share" -Recurse
foreach ($optional in @("locale", "doc")) {
    if (Test-Path "$pgOut\share\$optional") {
        Remove-Item -Recurse -Force "$pgOut\share\$optional"
    }
}
if (Test-Path "$pgRoot\server_license.txt") {
    Copy-Item "$pgRoot\server_license.txt" "$pgOut\server_license.txt"
}

# The PostgreSQL binaries are built with MSVC and need the C++ runtime. It goes
# in pgsql\vcrt (added to PATH by Radiova) instead of pgsql\bin, so a system or
# already-installed VC runtime wins and the bundled copy is only a fallback.
$vcrtOut = "$pgOut\vcrt"
$crtNames = @("vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll",
              "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll",
              "msvcp140_codecvt_ids.dll")
$crtSources = @()
foreach ($candidate in @($VcRuntimeDir, $Out, $QtBin, $env:VCToolsRedistDir)) {
    if ($candidate -and (Test-Path $candidate)) { $crtSources += $candidate }
}
if ($env:VCToolsRedistDir -and (Test-Path $env:VCToolsRedistDir)) {
    $crtSources += @(Get-ChildItem $env:VCToolsRedistDir -Recurse -Filter "vcruntime140.dll" -File |
        ForEach-Object { $_.DirectoryName })
}
foreach ($name in $crtNames) {
    foreach ($dir in $crtSources) {
        if (Test-Path "$dir\$name") {
            New-Item -ItemType Directory -Force $vcrtOut | Out-Null
            Copy-Item "$dir\$name" "$vcrtOut\$name"
            break
        }
    }
}
foreach ($requiredCrt in @("vcruntime140.dll", "msvcp140.dll")) {
    if (!(Test-Path "$vcrtOut\$requiredCrt")) {
        Write-Warning "Missing $requiredCrt for PostgreSQL — pass -VcRuntimeDir with the VC++ redistributable x64 DLLs."
    }
}

# qsqlpsql.dll loads libpq.dll; keep a copy beside radiova.exe as well.
if (Test-Path "$pgOut\bin\libpq.dll") {
    Copy-Item "$pgOut\bin\libpq.dll" "$Out\libpq.dll"
}

# --- 6. Licenses and sanity checks -------------------------------------------
Write-Host "[6/6] Verifying staging"
$quickjsLicense = Join-Path $src "third_party\quickjs\LICENSE"
if (Test-Path $quickjsLicense) {
    Copy-Item $quickjsLicense "$Out\quickjs-license.txt"
}

# windeployqt normally copies all sqldrivers; fall back to the Qt plugin dir.
$psqlPlugin = "$Out\sqldrivers\qsqlpsql.dll"
if (!(Test-Path $psqlPlugin) -and $QtBin -ne "") {
    $qtPlugin = Join-Path (Split-Path $QtBin -Parent) "plugins\sqldrivers\qsqlpsql.dll"
    if (Test-Path $qtPlugin) {
        New-Item -ItemType Directory -Force "$Out\sqldrivers" | Out-Null
        Copy-Item $qtPlugin $psqlPlugin
    }
}

$required = @(
    "$Out\platforms\qwindows.dll",
    "$Out\sqldrivers\qsqlite.dll",
    "$Out\sqldrivers\qsqlpsql.dll",
    "$Out\pgsql\bin\pg_ctl.exe",
    "$Out\pgsql\bin\initdb.exe",
    "$Out\pgsql\bin\postgres.exe",
    "$Out\pgsql\share\postgres.bki"
)
foreach ($f in $required) {
    if (!(Test-Path $f)) { throw "MISSING: $f" }
}
$dllCount = (Get-ChildItem "$Out\*.dll").Count

$sizeMB = [math]::Round(((Get-ChildItem -Recurse $Out | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host ""
Write-Host "Staged: $dllCount DLLs, $sizeMB MB -> $Out" -ForegroundColor Green
Write-Host "Next:   makensis /DAPP_VERSION=0.1.0 `"$PSScriptRoot\radiova.nsi`"" -ForegroundColor Green
