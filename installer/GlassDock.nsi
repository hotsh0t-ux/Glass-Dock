; Per-user installer for GlassDock. No administrator rights needed.
; makensis -DVERSION=x.y.z -DSTAGE=folder-with-exe-and-readme -DOUT=setup.exe GlassDock.nsi
Unicode true
!include "MUI2.nsh"

!define UNINSTKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\GlassDock"
!define RUNKEY "Software\Microsoft\Windows\CurrentVersion\Run"

Name "GlassDock"
OutFile "${OUT}"
RequestExecutionLevel user
InstallDir "$LOCALAPPDATA\Programs\GlassDock"
InstallDirRegKey HKCU "${UNINSTKEY}" "InstallLocation"
SetCompressor /SOLID lzma

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "GlassDock"
VIAddVersionKey "FileDescription" "GlassDock Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" ""

!define MUI_ICON "..\src\app.ico"
!define MUI_UNICON "..\src\app.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\GlassDock.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start GlassDock now"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Ask a running dock to quit, so that it puts the Windows taskbar back. Never kill it.
!macro CloseDock un
Function ${un}CloseDock
  StrCpy $1 0
  again:
    FindWindow $0 "GlassDockWindow"
    IntCmp $0 0 done
    IntCmp $1 0 0 +2 +2
      SendMessage $0 0x0010 0 0 /TIMEOUT=2000
    Sleep 250
    IntOp $1 $1 + 1
    IntCmp $1 40 0 again 0
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "GlassDock is still running. Right-click the dock, choose Quit, then press Retry." /SD IDCANCEL IDRETRY retry
    Abort
  retry:
    StrCpy $1 0
    Goto again
  done:
  ; The window goes before the process does: wait for its single-instance lock too.
  StrCpy $1 0
  wait:
    System::Call 'kernel32::OpenMutexW(i 0x100000, i 0, w "Local\GlassDockSingleInstance") p .r0'
    IntCmp $0 0 gone
    System::Call 'kernel32::CloseHandle(p r0)'
    Sleep 250
    IntOp $1 $1 + 1
    IntCmp $1 40 gone wait gone
  gone:
    Sleep 1000
FunctionEnd
!macroend
!insertmacro CloseDock ""
!insertmacro CloseDock "un."

Section "GlassDock" SecMain
  SectionIn RO
  Call CloseDock
  SetOutPath "$INSTDIR"
  File "${STAGE}\GlassDock.exe"
  File "${STAGE}\README.md"
  File "${STAGE}\THIRD-PARTY.txt"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\GlassDock.lnk" "$INSTDIR\GlassDock.exe"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayName" "GlassDock"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayIcon" "$INSTDIR\GlassDock.exe"
  WriteRegStr HKCU "${UNINSTKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${UNINSTKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoRepair" 1
SectionEnd

Section "Start with Windows" SecStartup
  WriteRegStr HKCU "${RUNKEY}" "GlassDock" '"$INSTDIR\GlassDock.exe"'
  ; Clear an old "Disabled" from Task Manager, or Windows ignores the entry above.
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run" "GlassDock"
SectionEnd

Section /o "Desktop shortcut" SecDesktop
  CreateShortcut "$DESKTOP\GlassDock.lnk" "$INSTDIR\GlassDock.exe"
SectionEnd

Section "Uninstall"
  Call un.CloseDock
  ; Puts the taskbar back even if the dock did not exit cleanly last time.
  ExecWait '"$INSTDIR\GlassDock.exe" --restore'
  Delete "$INSTDIR\GlassDock.exe"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\THIRD-PARTY.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\GlassDock.lnk"
  Delete "$DESKTOP\GlassDock.lnk"
  ReadRegStr $0 HKCU "${RUNKEY}" "GlassDock"
  StrCmp $0 '"$INSTDIR\GlassDock.exe"' 0 +2
    DeleteRegValue HKCU "${RUNKEY}" "GlassDock"
  DeleteRegKey HKCU "${UNINSTKEY}"
  MessageBox MB_YESNO|MB_ICONQUESTION "Also delete your GlassDock settings and pinned apps?" /SD IDNO IDNO keep
    RMDir /r "$APPDATA\GlassDock"
  keep:
SectionEnd
