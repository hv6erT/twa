; The installer of twa for Windows, for one person: twa goes into %LOCALAPPDATA%\Programs\twa
; without the rights of an administrator, with an entry in the menu Start and its uninstaller in
; "Apps", all under HKEY_CURRENT_USER. cmake/package.cmake makes it with makensis from the files of the
; zip (STAGE), its version (VERSION, of four numbers in NUMBERS) and where it goes (OUT).
Unicode true
SetCompressor /SOLID lzma
RequestExecutionLevel user

!macro wanted NAME
  !ifndef ${NAME}
    !error "makensis /DSTAGE=<files> /DVERSION=<version> /DNUMBERS=<a.b.c.d> /DOUT=<installer> twa.nsi"
  !endif
!macroend

!insertmacro wanted STAGE
!insertmacro wanted VERSION
!insertmacro wanted NUMBERS
!insertmacro wanted OUT

!include "MUI2.nsh"

!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\twa"

Name "twa ${VERSION}"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\twa"
InstallDirRegKey HKCU "Software\twa" "Install"
VIProductVersion "${NUMBERS}"
VIAddVersionKey /LANG=1033 "ProductName" "twa"
VIAddVersionKey /LANG=1033 "FileDescription" "The installer of twa, Twilight Archivist"
VIAddVersionKey /LANG=1033 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "LegalCopyright" "GPL-3.0-or-later"

!define MUI_ICON "${STAGE}\twa.ico"
!define MUI_UNICON "${STAGE}\twa.ico"
!define MUI_ABORTWARNING

!insertmacro MUI_PAGE_LICENSE "${STAGE}\LICENSE"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\twa.exe"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Polish"

; The files of the zip, the shortcut in the menu Start, the uninstaller and its entry in "Apps".
Section "twa"
  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortCut "$SMPROGRAMS\twa.lnk" "$INSTDIR\twa.exe" "" "$INSTDIR\twa.ico"
  WriteRegStr HKCU "Software\twa" "Install" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "DisplayName" "twa"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${KEY}" "Publisher" "hv6erT"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\twa.ico"
  WriteRegStr HKCU "${KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegDWORD HKCU "${KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${KEY}" "NoRepair" 1
SectionEnd

; Takes away what the installer put, file by file, the folder only once it is empty (nothing else
; that lies there is touched): the shortcut and the entries too; the settings of the person
; (%APPDATA%\twa) and the libraries stay.
Section "Uninstall"
  Delete "$SMPROGRAMS\twa.lnk"
  Delete "$INSTDIR\twa.exe"
  Delete "$INSTDIR\tal-render-pdfium.exe"
  Delete "$INSTDIR\tal-elevated.exe"
  Delete "$INSTDIR\twa.ico"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\README.pl.md"
  Delete "$INSTDIR\GUIDE.md"
  Delete "$INSTDIR\PRZEWODNIK.md"
  Delete "$INSTDIR\licences\tal.txt"
  Delete "$INSTDIR\licences\pdfium.txt"
  RMDir "$INSTDIR\licences"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKCU "${KEY}"
  DeleteRegKey HKCU "Software\twa"
SectionEnd
