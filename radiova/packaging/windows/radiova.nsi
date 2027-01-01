; ============================================================================
; Radiova — Windows Installer (NSIS 3.x)
;
; Build:
;   1. Stage files first (see collect-deps.ps1 / make-installer.ps1):
;        staging\
;          radiova.exe
;          *.dll            (Qt, VTK, GDCM, runtime)
;          platforms\       (Qt plugins, preserved subdirs)
;          sqldrivers\      (includes qsqlpsql.dll)
;          pgsql\bin|lib|share\  (bundled PostgreSQL catalog server)
;   2. makensis /DAPP_VERSION=0.1.0 radiova.nsi
;      -> RadiovaSetup-<version>-x64.exe
; ============================================================================

!include "MUI2.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

; ----------------------------------------------------------------------------
; Configuration
; ----------------------------------------------------------------------------
!ifndef APP_VERSION
!define APP_VERSION "0.1.0"
!endif

!define APP_NAME        "Radiova"
!define APP_PUBLISHER   "Radiova"
!define APP_EXE         "radiova.exe"
!define APP_ID          "Radiova"              ; registry prog id / uninstall key
!define STAGE_DIR       "staging"              ; populated by collect-deps.ps1

Name "${APP_NAME}"
OutFile "RadiovaSetup-${APP_VERSION}-x64.exe"
Unicode True

InstallDir "$PROGRAMFILES64\${APP_NAME}"
InstallDirRegKey HKLM "Software\${APP_ID}" "InstallDir"
RequestExecutionLevel admin

SetCompressor /SOLID lzma
SetCompressorDictSize 64
ManifestDPIAware true
AllowRootDirInstall false
BrandingText "${APP_NAME} ${APP_VERSION}"

; Installer metadata (Properties -> Details)
VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey "ProductName"     "${APP_NAME}"
VIAddVersionKey "CompanyName"     "${APP_PUBLISHER}"
VIAddVersionKey "FileDescription" "${APP_NAME} DICOM Viewer Installer"
VIAddVersionKey "FileVersion"     "${APP_VERSION}"
VIAddVersionKey "LegalCopyright"  "(c) ${APP_PUBLISHER}"

; ----------------------------------------------------------------------------
; Modern UI
; ----------------------------------------------------------------------------
!define MUI_ICON   "radiova.ico"
!define MUI_UNICON "radiova.ico"
!define MUI_ABORTWARNING

!define MUI_WELCOMEPAGE_TITLE   "Welcome to the ${APP_NAME} ${APP_VERSION} Setup"
!define MUI_WELCOMEPAGE_TEXT    "This will install ${APP_NAME}, a cross-platform DICOM viewer workstation, on your computer.$\r$\n$\r$\nRadiova is research/prototype software and is NOT certified for clinical diagnostic use.$\r$\n$\r$\nClick Next to continue."

!define MUI_FINISHPAGE_TITLE       "${APP_NAME} has been installed"
!define MUI_FINISHPAGE_RUN         "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT    "Launch ${APP_NAME}"
!define MUI_FINISHPAGE_LINK        "Radiova source & documentation"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/horosproject/horos"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "LICENSE.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; ----------------------------------------------------------------------------
; 64-bit guard
; ----------------------------------------------------------------------------
Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP "${APP_NAME} requires a 64-bit version of Windows."
        Abort
    ${EndIf}
    SetRegView 64
FunctionEnd

; ----------------------------------------------------------------------------
; Stop a running Radiova and the bundled PostgreSQL server it started.
; Only PostgreSQL processes running from this install's pgsql folder are
; stopped, so other PostgreSQL servers on the machine are left alone.
; ----------------------------------------------------------------------------
!macro StopInstalledProcesses
    nsExec::ExecToLog 'taskkill /F /IM ${APP_EXE}'
    nsExec::ExecToLog `powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "Get-Process -Name postgres -ErrorAction SilentlyContinue | Where-Object { $$_.Path -like '$INSTDIR\pgsql\*' } | Stop-Process -Force -ErrorAction SilentlyContinue"`
    Sleep 500
!macroend

; ----------------------------------------------------------------------------
; Component sections
; ----------------------------------------------------------------------------
Section "!${APP_NAME} (required)" SEC_CORE
    SectionIn RO
    SetShellVarContext all
    !insertmacro StopInstalledProcesses
    SetOutPath "$INSTDIR"

    ; Entire staged payload (exe + dlls + qt plugin subdirs)
    File /r "${STAGE_DIR}\*.*"

    ; A PACS connects back to Radiova to deliver C-MOVE retrieves and pushes.
    ; Replace older rules first: a "block" left by the Windows prompt wins over allow.
    nsExec::ExecToLog 'netsh advfirewall firewall delete rule name=all dir=in program="$INSTDIR\${APP_EXE}"'
    nsExec::ExecToLog 'netsh advfirewall firewall add rule name="${APP_NAME} DICOM" dir=in action=allow protocol=TCP profile=private,domain program="$INSTDIR\${APP_EXE}"'

    ; Per-machine install record
    WriteRegStr HKLM "Software\${APP_ID}" "InstallDir" "$INSTDIR"

    ; Start Menu
    CreateDirectory "$SMPROGRAMS\${APP_NAME}"
    CreateShortcut  "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
    CreateShortcut  "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk" "$INSTDIR\Uninstall.exe"

    ; Uninstaller + Add/Remove Programs entry
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
    IntFmt $0 "0x%08X" $0
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayName"          "${APP_NAME}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayVersion"       "${APP_VERSION}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "Publisher"            "${APP_PUBLISHER}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "InstallLocation"      "$INSTDIR"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayIcon"          "$INSTDIR\${APP_EXE},0"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "UninstallString"      '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "EstimatedSize"      $0
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "NoModify"           1
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "NoRepair"           1
SectionEnd

Section "Desktop shortcut" SEC_DESKTOP
    SetShellVarContext all
    CreateShortcut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

Section /o "Associate .dcm files (optional)" SEC_DCM
    ; Registers an Open With entry; does NOT steal the default association.
    WriteRegStr HKCR ".dcm\OpenWithProgids" "Radiova.dcm" ""
    WriteRegStr HKCR "Radiova.dcm" "" "DICOM File"
    WriteRegStr HKCR "Radiova.dcm\DefaultIcon" "" "$INSTDIR\${APP_EXE},0"
    WriteRegStr HKCR "Radiova.dcm\shell\open" "" "Open with ${APP_NAME}"
    WriteRegStr HKCR "Radiova.dcm\shell\open\command" "" '"$INSTDIR\${APP_EXE}" "%1"'
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_CORE}    "Radiova application, bundled PostgreSQL catalog runtime, Qt/VTK/GDCM libraries and plugins (required)."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_DESKTOP} "Create a ${APP_NAME} shortcut on the desktop."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_DCM}     "Adds 'Open with Radiova' for .dcm files. Does not change your default .dcm app."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ----------------------------------------------------------------------------
; Uninstall
; ----------------------------------------------------------------------------
Section "Uninstall"
    SetRegView 64
    SetShellVarContext all

    ; Kill a running instance and its bundled PostgreSQL server (best-effort)
    !insertmacro StopInstalledProcesses
    nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="${APP_NAME} DICOM"'

    ; Shortcuts
    Delete "$DESKTOP\${APP_NAME}.lnk"
    Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
    Delete "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk"
    RMDir  "$SMPROGRAMS\${APP_NAME}"

    ; Registry: file association + app + uninstall entries
    DeleteRegValue HKCR ".dcm\OpenWithProgids" "Radiova.dcm"
    DeleteRegKey   HKCR "Radiova.dcm"
    DeleteRegKey   HKLM "Software\${APP_ID}"
    DeleteRegKey   HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"

    ; Program files — safety check: only recursive-delete inside a \Radiova dir
    StrLen $0 "\Radiova"
    StrCpy $1 $INSTDIR "" -$0
    StrCmp $1 "\Radiova" 0 +3
        RMDir /r "$INSTDIR"
        Goto done
    ; Fallback: remove only files we installed
    Delete "$INSTDIR\${APP_EXE}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir  "$INSTDIR"
done:

    ; NOTE: the user's catalog is intentionally preserved: the PostgreSQL data
    ; directory lives under %USERPROFILE%\.local\share\Radiova\postgres and
    ; the legacy SQLite index under %LOCALAPPDATA%\Radiova.
SectionEnd
