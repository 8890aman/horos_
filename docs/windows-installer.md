# Radiova Windows Installer (NSIS)

Produces `RadiovaSetup-<version>-x64.exe` — a signed-able, 64-bit NSIS
installer with Start Menu/desktop shortcuts, Add/Remove Programs entry,
optional `.dcm` file association, a bundled PostgreSQL catalog server, and
a clean uninstaller.

## Prerequisites (Windows build machine)

| Tool | Notes |
|---|---|
| CMake ≥ 3.21 | `RUNTIME_DEPENDENCY_SET` resolution needs 3.21+ |
| Qt 6 | MSVC or MinGW kit; `windeployqt` on PATH (or pass `-QtBin`). The kit must include `sqldrivers\qsqlpsql.dll` |
| VTK 9.x | built with `VTK_MODULE_ENABLE_VTK_GUISupportQt=YES`, Qt6 |
| GDCM | shared build (`GDCM_BUILD_SHARED_LIBS=ON`) |
| PostgreSQL 18 Windows binaries | EDB zip archive (`postgresql-18.7-4-windows-x64-binaries.zip`); extract it and pass the `pgsql` folder as `-PgDir` |
| VC++ 2015–2022 x64 runtime | PostgreSQL is MSVC-built; `windeployqt --compiler-runtime` copies it for MSVC Qt kits, or pass `-VcRuntimeDir` |
| NSIS 3.x | https://nsis.sourceforge.io (`makensis` on PATH or `NSIS_HOME`) |
| MSVC 2022 or MinGW-w64 | matching your Qt kit |

## One-command build

```powershell
cd radiova\packaging\windows
.\make-installer.ps1 -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" `
                     -PgDir "C:\PostgreSQL\pgsql" `
                     -QtBin "C:\Qt\6.10.0\msvc2022_64\bin" -Version 0.1.0
```

This configures `build-win`, builds `radiova.exe` (Release), stages all
required DLLs, runs `windeployqt`, trims and stages the PostgreSQL runtime
under `pgsql\`, and compiles the installer.

## Manual steps (what the script does)

```powershell
cmake -S . -B build-win -DRADIOVA_DEPLOY_DIRS="C:\vtk\bin;C:\gdcm\bin;C:\Qt\6.10.0\msvc2022_64\bin"
cmake --build build-win --config Release
packaging\windows\collect-deps.ps1 -BuildDir build-win `
    -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" -PgDir "C:\PostgreSQL\pgsql" `
    -QtBin "C:\Qt\6.10.0\msvc2022_64\bin"
makensis /DAPP_VERSION=0.1.0 packaging\windows\radiova.nsi
```

`collect-deps.ps1` reconfigure/builds as needed, runs `cmake --install`
into a clean `staging\` folder, runs `windeployqt`, stages PostgreSQL, and
checks the required files.

`cmake --install` uses CMake's `file(GET_RUNTIME_DEPENDENCIES)` machinery
(`RUNTIME_DEPENDENCY_SET` in `CMakeLists.txt`) to copy the **exact transitive
DLL closure** — only the VTK/GDCM/runtime DLLs `radiova.exe` actually needs,
not all ~200 VTK DLLs. `windeployqt` then adds the Qt plugin tree
(`platforms\`, `sqldrivers\`, `styles\`, `imageformats\`, `iconengines\`,
`tls\`). `collect-deps.ps1` stages PostgreSQL into `staging\pgsql\`:

```
pgsql\bin\      initdb.exe, pg_ctl.exe, postgres.exe + server DLLs
pgsql\vcrt\     VC++ runtime fallback (used only when Windows has none)
pgsql\lib\      plpgsql, encoding conversions and other server modules
pgsql\share\    postgres.bki, SQL templates, timezone/extension data (no locale/doc)
```

It also copies `qsqlpsql.dll` into `sqldrivers\`, `libpq.dll` beside
`radiova.exe`, and the QuickJS licence as `quickjs-license.txt`.

## Files

```
packaging/windows/
  radiova.nsi          installer script (MUI2, x64, LZMA)
  radiova.ico          generated from branding/radiova-logo.jpg (16–256 px)
  LICENSE.txt          license-page text (research-use + third-party notices)
  collect-deps.ps1     stages staging\ (exe + DLLs + Qt plugins + pgsql\)
  make-installer.ps1   configure → build → stage → makensis
```

## Installer features

- 64-bit only (`RunningX64` guard), per-machine install to
  `C:\Program Files\Radiova` (admin).
- Components: core files (required), desktop shortcut, optional `.dcm`
  "Open with Radiova" registration (does not steal default association).
- Bundles the local PostgreSQL catalog server in `pgsql\`; Radiova starts it
  on `127.0.0.1:54329` on first run and migrates any existing SQLite index.
- Add/Remove Programs: name, version, publisher, icon, size, quiet
  uninstall (`Uninstall.exe /S`).
- Stops a running `radiova.exe` and any PostgreSQL server started from the
  install's `pgsql\` folder before replacing or removing files (other
  PostgreSQL servers on the machine are untouched).
- Uninstaller removes shortcuts/registry, recursive-removes
  `Program Files\Radiova` only (suffix-guarded), and **preserves the user's
  catalog**: the PostgreSQL data directory under
  `%USERPROFILE%\.local\share\Radiova\postgres` and the legacy SQLite file
  under `%LOCALAPPDATA%\Radiova`.
- Silent install: `RadiovaSetup-x.y.z-x64.exe /S /D=C:\Apps\Radiova`.

## Notes / troubleshooting

- **PostgreSQL runtime**: pass `-PgDir` pointing at the extracted `pgsql`
  folder from the official EDB Windows zip. Radiova looks for
  `pgsql\bin\pg_ctl.exe` beside `radiova.exe`; a missing folder shows
  "PostgreSQL is not available" in the database window.
- **VC runtime for PostgreSQL**: the server binaries need
  `vcruntime140.dll`, `vcruntime140_1.dll` and `msvcp140.dll`. For MSVC Qt
  kits `windeployqt --compiler-runtime` provides them; otherwise pass
  `-VcRuntimeDir <VC redist x64 CRT folder>` to `collect-deps.ps1`. They are
  staged under `pgsql\vcrt\` and appended to `PATH`, so an installed system
  runtime (or Wine's built-in one) is preferred.
- **MSVC runtimes for Qt**: `windeployqt --compiler-runtime` copies
  `vcruntime140*.dll`/`msvcp140*.dll`. If a target machine lacks them,
  ship the VS redistributable or add the redist merge-module dir to
  `RADIOVA_DEPLOY_DIRS`.
- **3D Volume Rendering** needs real OpenGL 3.2+. On VMs/remote desktop,
  Qt ships `opengl32sw.dll` (software GL) via windeployqt — it works but is
  slow; prefer a GPU with current drivers.
- **MinGW builds**: add the MinGW runtime bin dir to
  `RADIOVA_DEPLOY_DIRS` so `libgcc_s_seh-1.dll`, `libstdc++-6.dll`,
  `libwinpthread-1.dll` get staged.
- The user's PostgreSQL data directory under
  `%USERPROFILE%\.local\share\Radiova\postgres` and the legacy SQLite
  database under `%LOCALAPPDATA%\Radiova\` are deliberately not removed on
  uninstall.
