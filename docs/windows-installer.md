# Radiova Windows Installer (NSIS)

Produces `RadiovaSetup-<version>-x64.exe` — a signed-able, 64-bit NSIS
installer with Start Menu/desktop shortcuts, Add/Remove Programs entry,
optional `.dcm` file association, and a clean uninstaller.

## Prerequisites (Windows build machine)

| Tool | Notes |
|---|---|
| CMake ≥ 3.21 | `RUNTIME_DEPENDENCY_SET` resolution needs 3.21+ |
| Qt 6 | MSVC or MinGW kit; `windeployqt` on PATH (or pass `-QtBin`) |
| VTK 9.x | built with `VTK_MODULE_ENABLE_VTK_GUISupportQt=YES`, Qt6 |
| GDCM | shared build (`GDCM_BUILD_SHARED_LIBS=ON`) |
| NSIS 3.x | https://nsis.sourceforge.io (`makensis` on PATH or `NSIS_HOME`) |
| MSVC 2022 or MinGW-w64 | matching your Qt kit |

## One-command build

```powershell
cd radiova\packaging\windows
.\make-installer.ps1 -VtkBin "C:\vtk\bin" -GdcmBin "C:\gdcm\bin" `
                     -QtBin "C:\Qt\6.10.0\msvc2022_64\bin" -Version 0.1.0
```

This configures `build-win`, builds `radiova.exe` (Release), stages all
required DLLs, runs `windeployqt`, and compiles the installer.

## Manual steps (what the script does)

```powershell
cmake -S . -B build-win -DRADIOVA_DEPLOY_DIRS="C:\vtk\bin;C:\gdcm\bin"
cmake --build build-win --config Release
cmake --install build-win --config Release --prefix packaging\windows\staging
windeployqt --release --compiler-runtime packaging\windows\staging\radiova.exe
makensis /DAPP_VERSION=0.1.0 packaging\windows\radiova.nsi
```

`cmake --install` uses CMake's `file(GET_RUNTIME_DEPENDENCIES)` machinery
(`RUNTIME_DEPENDENCY_SET` in `CMakeLists.txt`) to copy the **exact transitive
DLL closure** — only the VTK/GDCM/runtime DLLs `radiova.exe` actually needs,
not all ~200 VTK DLLs. `windeployqt` then adds the Qt plugin tree
(`platforms\`, `sqldrivers\`, `styles\`, `imageformats\`, `iconengines\`,
`tls\`).

## Files

```
packaging/windows/
  radiova.nsi          installer script (MUI2, x64, LZMA)
  radiova.ico          generated from branding/radiova-logo.jpg (16–256 px)
  LICENSE.txt          license-page text (research-use + LGPL notices)
  collect-deps.ps1     stages staging\ (exe + DLLs + Qt plugins)
  make-installer.ps1   configure → build → stage → makensis
```

## Installer features

- 64-bit only (`RunningX64` guard), per-machine install to
  `C:\Program Files\Radiova` (admin).
- Components: core files (required), desktop shortcut, optional `.dcm`
  "Open with Radiova" registration (does not steal default association).
- Add/Remove Programs: name, version, publisher, icon, size, quiet
  uninstall (`Uninstall.exe /S`).
- Uninstaller kills a running `radiova.exe`, removes shortcuts/registry,
  recursive-removes `Program Files\Radiova` only (suffix-guarded), and
  **preserves `%LOCALAPPDATA%\Radiova`** (the user's DICOM database index).
- Silent install: `RadiovaSetup-x.y.z-x64.exe /S /D=C:\Apps\Radiova`.

## Notes / troubleshooting

- **MSVC runtimes**: `windeployqt --compiler-runtime` copies
  `vcruntime140*.dll`/`msvcp140*.dll`. If a target machine lacks them,
  ship the VS redistributable or add the redist merge-module dir to
  `RADIOVA_DEPLOY_DIRS`.
- **3D Volume Rendering** needs real OpenGL 3.2+. On VMs/remote desktop,
  Qt ships `opengl32sw.dll` (software GL) via windeployqt — it works but is
  slow; prefer a GPU with current drivers.
- **MinGW builds**: add the MinGW runtime bin dir to
  `RADIOVA_DEPLOY_DIRS` so `libgcc_s_seh-1.dll`, `libstdc++-6.dll`,
  `libwinpthread-1.dll` get staged.
- The user's DICOM database lives under `%LOCALAPPDATA%\Radiova\` and is
  deliberately not removed on uninstall.
