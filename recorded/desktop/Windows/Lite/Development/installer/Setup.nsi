Target amd64-unicode
Unicode true
!include "MUI2.nsh"
!include "nsDialogs.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "${FILES}"
!define EDITION "DM Speaks Lite"
!define APP_ENTRY "Software\Microsoft\Windows\CurrentVersion\Uninstall\DMSpeaksLiteRecorded"
Name "${EDITION}"
Caption "DM Speaks Lite for WoW"
OutFile "${OUTPUT}"
RequestExecutionLevel user
XPStyle on
CRCCheck force
SetCompressor zlib
ShowInstDetails nevershow
ShowUninstDetails nevershow
VIProductVersion ${LITE_VERSION}
VIAddVersionKey "ProductName" "DM Speaks Lite"
VIAddVersionKey "FileDescription" "DM Speaks Lite - Recorded Edition Setup"
VIAddVersionKey "FileVersion" "${LITE_DISPLAY}"
VIAddVersionKey "LegalCopyright" "(c) 2026 DMSpeaks contributors"
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "DM Speaks Lite for WoW"
!define MUI_WELCOMEPAGE_TEXT "Install the desktop companion and the complete recorded add-on.$\r$\n$\r$\n4,021 readings and 8,997 voice clips$\r$\n$\r$\nClose WoW and Lite before continuing. Allow 2.5 GB of free space for a new installation. Setup keeps your characters and saved name recordings.$\r$\n$\r$\nPrivate preview   /   Windows x64"
!insertmacro MUI_PAGE_WELCOME
!define MUI_PAGE_HEADER_TEXT "End-user license agreement"
!define MUI_LICENSEPAGE_CHECKBOX
!define MUI_LICENSEPAGE_CHECKBOX_TEXT "I accept the DM Speaks Lite agreement."
!define MUI_LICENSEPAGE_BUTTON "$(^NextBtn)"
!insertmacro MUI_PAGE_LICENSE "${AGREEMENT}"
!define MUI_PAGE_HEADER_TEXT "License and credits"
!define MUI_PAGE_HEADER_SUBTEXT "DM Speaks Lite and its contributors"
!define MUI_LICENSEPAGE_TEXT_TOP "Component licenses will be installed with the desktop app."
!define MUI_LICENSEPAGE_BUTTON "$(^NextBtn)"
!insertmacro MUI_PAGE_LICENSE "Credits.txt"
!define MUI_PAGE_HEADER_TEXT "Choose your WoW folder"
!define MUI_PAGE_HEADER_SUBTEXT "Select the client you play."
!define MUI_DIRECTORYPAGE_TEXT_TOP "Choose the folder containing Wow.exe, usually World of Warcraft\_forever_. Setup will put DMSpeaksLiteQuest in Interface\AddOns. Other add-ons stay in place."
!define MUI_DIRECTORYPAGE_TEXT_DESTINATION "WoW game folder"
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckFolder
!insertmacro MUI_PAGE_DIRECTORY
Page custom Shortcuts SaveChoices
!define MUI_PAGE_HEADER_TEXT "Installing DM Speaks Lite"
!define MUI_PAGE_HEADER_SUBTEXT "Setting up the companion, add-on and recordings"
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "DM Speaks Lite is ready"
!define MUI_FINISHPAGE_TEXT "Lite reads characters from your WoW folder. Log out or type /reload in WoW to update their details."
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION OpenLite
!define MUI_FINISHPAGE_RUN_TEXT "Open DM Speaks Lite"
!define MUI_FINISHPAGE_NOREBOOTSUPPORT
!insertmacro MUI_PAGE_FINISH
UninstPage custom un.Maintenance un.Choices
!insertmacro MUI_UNPAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "Maintenance complete"
!define MUI_FINISHPAGE_TEXT "Your character preferences and personal name recordings were kept."
!define MUI_FINISHPAGE_NOREBOOTSUPPORT
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "English"

Var Base
Var Game
Var Previous
Var StartLink
Var DeskLink
Var StartBox
Var DeskBox
Var StartChoice
Var DeskChoice
Var Sandbox
Var RepairBox
Var ChangeBox
Var Mode
Var Result
Var Lock

!macro Initialize
    SetShellVarContext current
    SetRegView 64
    System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Local\DMSpeaksLiteRecordedSetup") p .r1 ?e'
    Pop $0
    StrCpy $Lock $1
    ${If} $0 == 183
    ${OrIf} $Lock == 0
        MessageBox MB_OK|MB_ICONEXCLAMATION "Another DM Speaks Lite setup is open. Close it before continuing." /SD IDOK
        SetErrorLevel 5
        Quit
    ${EndIf}
    StrCpy $Base "$LOCALAPPDATA\DMSpeaksLiteRecorded"
    StrCpy $StartLink "$SMPROGRAMS\${EDITION}.lnk"
    StrCpy $DeskLink "$DESKTOP\${EDITION}.lnk"
    ; Maintain existing shortcuts in place when upgrading a previous preview.
    IfFileExists "$Base\Install.ini" 0 +5
    IfFileExists "$SMPROGRAMS\DMSpeaks Lite - WOW (Recorded).lnk" 0 +2
    StrCpy $StartLink "$SMPROGRAMS\DMSpeaks Lite - WOW (Recorded).lnk"
    IfFileExists "$DESKTOP\DMSpeaks Lite - WOW (Recorded).lnk" 0 +2
    StrCpy $DeskLink "$DESKTOP\DMSpeaks Lite - WOW (Recorded).lnk"
    StrCpy $Sandbox 0
    ; The exact private package can run in a disposable fixture. In this mode
    ; neither the Windows app registry nor real shortcut locations are used.
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/SANDBOX" $1
    ${IfNot} ${Errors}
        IfSilent +3
        SetErrorLevel 7
        Quit
        StrCpy $Sandbox 1
        StrCpy $Base "$EXEDIR\Setup QA\Lite"
        StrCpy $StartLink "$EXEDIR\Setup QA\Menu.lnk"
        StrCpy $DeskLink "$EXEDIR\Setup QA\Desktop.lnk"
        IfFileExists "$EXEDIR\Setup QA\fixture.txt" +3
        SetErrorLevel 7
        Quit
    ${EndIf}
    ReadINIStr $Previous "$Base\Install.ini" "Install" "Game"
    ReadINIStr $StartChoice "$Base\Install.ini" "Install" "Start"
    ReadINIStr $DeskChoice "$Base\Install.ini" "Install" "Desktop"
    StrCmp $StartChoice "" 0 +2
    StrCpy $StartChoice 1
    StrCmp $DeskChoice "" 0 +2
    StrCpy $DeskChoice 0
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/DESKTOP" $1
    IfErrors +2
    StrCpy $DeskChoice 1
    ClearErrors
    ${GetOptions} $0 "/NODESKTOP" $1
    IfErrors +2
    StrCpy $DeskChoice 0
    ClearErrors
!macroend

Function .onInit
    !insertmacro Initialize
    ${If} ${Silent}
        ${GetParameters} $0
        ClearErrors
        ${GetOptions} $0 "/ACCEPTEULA" $1
        ${If} ${Errors}
        ${OrIf} $1 != ""
            SetErrorLevel 6
            Quit
        ${EndIf}
    ${EndIf}
    ${If} $Sandbox == 1
        StrCpy $INSTDIR "$EXEDIR\Setup QA\World of Warcraft\_forever_"
        Return
    ${EndIf}
    StrCmp $INSTDIR "" 0 done
    StrCpy $INSTDIR $Previous
    StrCmp $INSTDIR "" 0 done
    ; Retain the prior known game location if upgrading from a legacy kit.
    ReadRegStr $INSTDIR HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\DMSpeaksLite" "GameFolder"
    IfFileExists "$INSTDIR\Wow.exe" done
    StrCpy $8 "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    StrCpy $7 0
next:
    StrCpy $9 $8 1 $7
    StrCmp $9 "" default
    StrCpy $9 "$9:\"
    System::Call 'kernel32::GetDriveTypeW(w r9) i .r6'
    StrCmp $6 3 0 advance
    !macro Probe sub
        StrCpy $INSTDIR "$9${sub}World of Warcraft\_forever_"
        IfFileExists "$INSTDIR\Wow.exe" done
    !macroend
    !insertmacro Probe ""
    !insertmacro Probe "Games\"
    !insertmacro Probe "Blizzard Entertainment\"
    !insertmacro Probe "Games\Blizzard Entertainment\"
    !insertmacro Probe "Program Files\"
    !insertmacro Probe "Program Files (x86)\"
advance:
    IntOp $7 $7 + 1
    Goto next
default:
    StrCpy $INSTDIR "$PROGRAMFILES64\World of Warcraft\_forever_"
done:
FunctionEnd

Function CheckFolder
    IfFileExists "$INSTDIR\Wow.exe" done
    IfFileExists "$INSTDIR\WowClassic.exe" done
    IfFileExists "$INSTDIR\Wow-64.exe" done
    MessageBox MB_OK|MB_ICONEXCLAMATION "Choose the folder containing Wow.exe or WowClassic.exe. Do not select Interface or AddOns." /SD IDOK
    Abort
done:
FunctionEnd

!macro Boxes y z
    ${NSD_CreateCheckbox} 10u ${y} 95% 14u "Start menu"
    Pop $StartBox
    ${NSD_SetState} $StartBox $StartChoice
    ${NSD_CreateCheckbox} 10u ${z} 95% 14u "Desktop"
    Pop $DeskBox
    ${NSD_SetState} $DeskBox $DeskChoice
!macroend

Function Shortcuts
    !insertmacro MUI_HEADER_TEXT "Choose shortcuts" "Open the desktop companion from Windows."
    nsDialogs::Create 1018
    Pop $0
    StrCmp $0 error fail
    ${NSD_CreateLabel} 0 3u 100% 16u "Create shortcuts in"
    Pop $0
    !insertmacro Boxes 22u 39u
    ${NSD_CreateLabel} 0 68u 100% 50u "You can change these choices or repair the game files later from Windows Settings > Apps > Installed apps."
    Pop $0
    nsDialogs::Show
    Return
fail:
    Abort
FunctionEnd

Function SaveChoices
    ${NSD_GetState} $StartBox $StartChoice
    ${NSD_GetState} $DeskBox $DeskChoice
FunctionEnd

!macro SetLink link choice
    Delete "${link}"
    ${If} ${choice} == 1
        ClearErrors
        CreateShortcut "${link}" "$Base\app\bin\dmspeaks_lite.exe" '--pack "$Base\app\DMSpeaks-WoW.zip" --game "$Game"' "$Base\Uninstall.exe" 0
        ${If} ${Errors}
            MessageBox MB_OK|MB_ICONEXCLAMATION "Windows could not create ${link}. You can retry in Installed apps." /SD IDOK
        ${EndIf}
    ${EndIf}
!macroend
!macro SaveLinks
    SetOutPath "$Base\app\bin"
    !insertmacro SetLink "$StartLink" "$StartChoice"
    !insertmacro SetLink "$DeskLink" "$DeskChoice"
    WriteINIStr "$Base\Install.ini" "Install" "Start" $StartChoice
    WriteINIStr "$Base\Install.ini" "Install" "Desktop" $DeskChoice
!macroend
Function OpenLite
    SetOutPath "$Base\app\bin"
    Exec '"$Base\app\bin\dmspeaks_lite.exe" --pack "$Base\app\DMSpeaks-WoW.zip" --game "$Game"'
FunctionEnd

!macro Perform verb
    StrCpy $Result 1
    ClearErrors
    ExecWait '"$Base\app\bin\dmspeaks_game.exe" ${verb} "$Game" "$Base\app\DMSpeaks-WoW.zip"' $Result
    IfErrors 0 +2
    StrCpy $Result 1
    ${If} $Result == 2
        MessageBox MB_OK|MB_ICONINFORMATION "Your previous add-on had additional or changed files. Setup saved it in a DMSpeaks-backup folder under $Game\Interface." /SD IDOK
        StrCpy $Result 0
    ${ElseIf} $Result == 8
        MessageBox MB_OK|MB_ICONEXCLAMATION "Close World of Warcraft, then run Setup again." /SD IDOK
    ${ElseIf} $Result == 10
        MessageBox MB_OK|MB_ICONEXCLAMATION "Windows stopped the folder swap. Your previous files remain in a DMSpeaks-backup folder under $Game\Interface." /SD IDOK
    ${ElseIf} $Result != 0
        MessageBox MB_OK|MB_ICONEXCLAMATION "Could not update the game files. Check the WoW folder, write access and free space. Close WoW and run Setup again." /SD IDOK
    ${EndIf}
!macroend

Section "DM Speaks Lite"
    StrCpy $Game $INSTDIR
    IfFileExists "$Game\Wow.exe" valid
    IfFileExists "$Game\WowClassic.exe" valid
    IfFileExists "$Game\Wow-64.exe" valid
    SetErrorLevel 4
    Abort "Choose a WoW client folder."
valid:
    ${If} $Previous != ""
    ${AndIf} $Previous != $Game
    ${AndIf} ${FileExists} "$Previous\Interface\AddOns\DMSpeaksLiteQuest\DMSpeaksLiteQuest.toc"
        MessageBox MB_OK|MB_ICONEXCLAMATION "This edition is already installed at $Previous. Remove it from Installed apps before switching game folders. Your personal settings will be kept." /SD IDOK
        SetErrorLevel 4
        Abort
    ${EndIf}
    SetOutPath "$Base"
    ; Roll back a previously interrupted desktop swap before re-running.
    IfFileExists "$Base\app\bin\dmspeaks_lite.exe" desktop_ready
    IfFileExists "$Base\old\bin\dmspeaks_lite.exe" 0 desktop_ready
    Rename "$Base\old" "$Base\app"
desktop_ready:
    DetailPrint "Preparing the desktop companion..."
    !insertmacro RemoveDesktop "$Base\new"
    ClearErrors
    !insertmacro DesktopFiles
    IfErrors extract_fail
    DetailPrint "Copying the complete voice pack..."
    ; A matching sidecar can still be supplied beside Setup. An obsolete
    ; sidecar never selects an older catalogue or introduces old recordings.
    IfFileExists "$EXEDIR\DMSpeaks-WoW.zip" 0 embedded
    CopyFiles /SILENT "$EXEDIR\DMSpeaks-WoW.zip" "$Base\new\DMSpeaks-WoW.zip"
    IfErrors embedded
    StrCpy $Result 1
    ExecWait '"$Base\new\bin\dmspeaks_game.exe" check-pack "$Game" "$Base\new\DMSpeaks-WoW.zip"' $Result
    StrCmp $Result 0 have_pack
    Delete "$Base\new\DMSpeaks-WoW.zip"
embedded:
    ClearErrors
    SetCompress off
    File /oname=DMSpeaks-WoW.zip "${PACK}"
    SetCompress auto
    IfErrors extract_fail
have_pack:
    SetOutPath "$Base"
    ClearErrors
    WriteUninstaller "$Base\SetupMaintenance.exe"
    IfErrors extract_fail
    !insertmacro RemoveDesktop "$Base\old"
    IfFileExists "$Base\old\*.*" busy
    ClearErrors
    IfFileExists "$Base\app\*.*" 0 swap
    Rename "$Base\app" "$Base\old"
    IfErrors busy
swap:
    Rename "$Base\new" "$Base\app"
    IfErrors rollback
    DetailPrint "Verifying and installing 8,997 recordings..."
    !insertmacro Perform "install"
    StrCmp $Result 0 register
    Rename "$Base\app" "$Base\new"
rollback:
    Rename "$Base\old" "$Base\app"
    Goto extract_fail
register:
    !insertmacro RemoveDesktop "$Base\old"
    Delete "$Base\Uninstall.exe"
    ClearErrors
    Rename "$Base\SetupMaintenance.exe" "$Base\Uninstall.exe"
    IfErrors registration_error
    FileOpen $0 "$Base\Install.ini" w
    FileWriteUTF16LE /BOM $0 "[Install]$\r$\n"
    FileClose $0
    WriteINIStr "$Base\Install.ini" "Install" "Game" "$Game"
    IfErrors registration_error
    !insertmacro SaveLinks
    ${If} $Sandbox == 0
        ClearErrors
        WriteRegStr HKCU "${APP_ENTRY}" "DisplayName" "${EDITION}"
        WriteRegStr HKCU "${APP_ENTRY}" "Publisher" "DMSpeaks"
        WriteRegStr HKCU "${APP_ENTRY}" "DisplayVersion" "${LITE_DISPLAY}"
        WriteRegStr HKCU "${APP_ENTRY}" "DisplayIcon" "$Base\Uninstall.exe,0"
        WriteRegStr HKCU "${APP_ENTRY}" "InstallLocation" "$Base"
        WriteRegStr HKCU "${APP_ENTRY}" "GameFolder" "$Game"
        WriteRegStr HKCU "${APP_ENTRY}" "UninstallString" '"$Base\Uninstall.exe"'
        WriteRegStr HKCU "${APP_ENTRY}" "ModifyPath" '"$Base\Uninstall.exe"'
        WriteRegDWORD HKCU "${APP_ENTRY}" "NoRepair" 1
        IfErrors registration_error
    ${EndIf}
    SetErrorLevel 0
    Goto finished
busy:
    MessageBox MB_OK|MB_ICONEXCLAMATION "Close Lite and any open DMSpeaks folders, then retry." /SD IDOK
extract_fail:
    SetOutPath "$Base"
    !insertmacro RemoveDesktop "$Base\new"
    Delete "$Base\SetupMaintenance.exe"
    SetErrorLevel 1
    Abort "Could not install the companion or voice pack."
registration_error:
    MessageBox MB_OK|MB_ICONEXCLAMATION "The files are installed but Windows could not save maintenance settings. Close Lite and run Setup again." /SD IDOK
    SetErrorLevel 3
    Abort
finished:
SectionEnd

Function un.onInit
    !insertmacro Initialize
    StrCpy $Game $Previous
    ${If} $Game == ""
        SetErrorLevel 4
        Quit
    ${EndIf}
    StrCpy $Mode "repair"
    ${If} ${Silent}
        StrCpy $Mode "remove"
        ${GetParameters} $0
        ClearErrors
        ${GetOptions} $0 "/REPAIR" $1
        IfErrors +2
        StrCpy $Mode "repair"
        ClearErrors
        ${GetOptions} $0 "/SHORTCUTS" $1
        IfErrors +2
        StrCpy $Mode "change"
    ${EndIf}
FunctionEnd

Function un.Maintenance
    !insertmacro MUI_HEADER_TEXT "DM Speaks Lite maintenance" "Choose what you would like to do."
    nsDialogs::Create 1018
    Pop $0
    StrCmp $0 error fail
    ${NSD_CreateRadioButton} 0 3u 100% 14u "Repair the WoW add-on and recordings"
    Pop $RepairBox
    ${NSD_Check} $RepairBox
    ${NSD_CreateRadioButton} 0 24u 100% 14u "Change shortcuts"
    Pop $ChangeBox
    !insertmacro Boxes 41u 57u
    ${NSD_CreateRadioButton} 0 85u 100% 14u "Uninstall DM Speaks Lite and the recorded add-on"
    Pop $0
    ${NSD_CreateLabel} 10u 103u 95% 34u "Your preferences, character profiles and saved names will be kept. To repair the desktop app, run the full installer again."
    Pop $0
    GetDlgItem $0 $HWNDPARENT 1
    SendMessage $0 ${WM_SETTEXT} 0 "STR:Continue"
    nsDialogs::Show
    Return
fail:
    Abort
FunctionEnd

Function un.Choices
    ${NSD_GetState} $RepairBox $0
    ${NSD_GetState} $ChangeBox $1
    ${If} $0 == 1
        StrCpy $Mode "repair"
    ${ElseIf} $1 == 1
        StrCpy $Mode "change"
        ${NSD_GetState} $StartBox $StartChoice
        ${NSD_GetState} $DeskBox $DeskChoice
    ${Else}
        MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Remove DM Speaks Lite and the recorded add-on from $Game? This keeps your character profiles and saved names." IDYES remove
        Abort
remove:
        StrCpy $Mode "remove"
    ${EndIf}
FunctionEnd

Section "Uninstall"
    SetOutPath "$Base"
    ${If} $Mode == "repair"
        DetailPrint "Restoring the WoW add-on and its recordings..."
        !insertmacro Perform "install"
        StrCmp $Result 0 done fail
    ${ElseIf} $Mode == "change"
        !insertmacro SaveLinks
        Goto done
    ${EndIf}
    DetailPrint "Checking game files and saving any changes..."
    !insertmacro Perform "remove"
    StrCmp $Result 0 +2
    Goto fail
    Delete "$StartLink"
    Delete "$DeskLink"
    !insertmacro RemoveDesktop "$Base\app"
    IfFileExists "$Base\app\bin\dmspeaks_lite.exe" fail
    Delete "$Base\Install.ini"
    Delete "$Base\Uninstall.exe"
    ${If} $Sandbox == 0
        DeleteRegKey HKCU "${APP_ENTRY}"
    ${EndIf}
    SetOutPath "$TEMP"
    RMDir "$Base"
    Goto done
fail:
    SetErrorLevel 1
    Abort "Close WoW and Lite and try again. If necessary, run Setup again to restore the desktop files."
done:
    SetErrorLevel 0
SectionEnd
