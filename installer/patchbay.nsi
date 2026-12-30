; Patchbay Setup - NSIS 3.x
; Builds dist\Patchbay-Setup-<version>.exe from build\Release binaries.
; VB-Cable is NOT bundled: downloaded from the official site at install time.

Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"
!include "x64.nsh"

!define PRODUCT_NAME      "Patchb@y"
!define PRODUCT_VERSION   "1.7.5"
!define PRODUCT_PUBLISHER "Realtime Project"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Patchbay"

Var SMFolder

Name "Patchb@y (Realtime Project)"
OutFile "..\dist\Patchbay-Setup-${PRODUCT_VERSION}.exe"
InstallDir "$PROGRAMFILES64\Patchbay"
InstallDirRegKey HKLM "Software\Patchbay" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma

; InstTypes: "Full" installs the app + VC++ runtime + VB-Cable (downloaded);
; "Minimal" installs just the app (runtime still installed - it is required).
InstType "Full (recommended)"
InstType "Minimal"

VIProductVersion "1.7.5.0"
VIAddVersionKey /LANG=1033 "ProductName" "Patchb@y"
VIAddVersionKey /LANG=1033 "FileVersion" "1.7.5.0"
VIAddVersionKey /LANG=1033 "ProductVersion" "1.7.5.0"
VIAddVersionKey /LANG=1033 "CompanyName" "Realtime Project"
VIAddVersionKey /LANG=1033 "FileDescription" "Patchb@y Setup - Virtual Audio Patchbay"
VIAddVersionKey /LANG=1033 "LegalCopyright" "(c) 2026 Realtime Project. VB-Cable by VB-Audio (downloaded at install time)."

!define MUI_ABORTWARNING
!define MUI_ICON "..\assets\favicon\favicon.ico"
!define MUI_UNICON "..\assets\favicon\favicon.ico"
!define MUI_STARTMENUPAGE_REGISTRY_ROOT "HKLM"
!define MUI_STARTMENUPAGE_REGISTRY_KEY "Software\Patchbay"
!define MUI_STARTMENUPAGE_REGISTRY_VALUENAME "StartMenuFolder"
!define MUI_STARTMENUPAGE_DEFAULTFOLDER "Patchbay"
!define MUI_FINISHPAGE_RUN "$INSTDIR\PatchbayTray.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Run Patchb@y now (stays active in the background)"
!define MUI_FINISHPAGE_TEXT "Installation complete.$\r$\n$\r$\nVB-Cable may ask for a Windows restart on first install.$\r$\nIn Reaper, pick the ASIO driver: Patchb@y."

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "license.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_STARTMENU Application $SMFolder
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; ---------------------------------------------------------------------------
; Section: Visual C++ runtime (required by the app; bundled, silent install)
; ---------------------------------------------------------------------------
Section "Visual C++ v14 Runtime (x64)" SEC_VCR
    SectionIn 1 2

    ; vc_redist is idempotent: 0 = installed, 3010 = reboot needed,
    ; 1638 = a newer runtime is already present. Always safe to run.
    DetailPrint "Installing Visual C++ v14 Runtime (x64)..."
    SetOutPath "$TEMP"
    File "vc_redist.x64.exe"
    ExecWait '"$TEMP\vc_redist.x64.exe" /install /quiet /norestart' $0
    ${If} $0 == 0
        DetailPrint "Visual C++ Runtime installed."
    ${ElseIf} $0 == 3010
        DetailPrint "Visual C++ Runtime installed - a reboot is recommended."
        SetRebootFlag true
    ${ElseIf} $0 == 1638
        DetailPrint "A newer Visual C++ Runtime is already present - ok."
    ${Else}
        MessageBox MB_ICONEXCLAMATION|MB_OK \
            "The Visual C++ Runtime installer returned code $0.$\nPatchb@y may fail to start.$\nDownload it manually from https://aka.ms/vs/17/release/vc_redist.x64.exe"
    ${EndIf}
SectionEnd

; ---------------------------------------------------------------------------
; Section: core (always installed)
; ---------------------------------------------------------------------------
Section "Patchb@y (ASIO driver + audio service)" SEC_CORE
    SectionIn 1 2 RO

    ; This is an x64 product (Reaper x64 loads the DLL). Force the 64-bit
    ; registry view and the 64-bit System32 ($SYSDIR) for regsvr32.
    SetRegView 64

    ; Clean legacy keys written to the 32-bit view by older installers.
    SetRegView 32
    DeleteRegKey HKLM "${UNINST_KEY}"
    DeleteRegKey HKLM "Software\Patchbay"
    SetRegView 64

    DetailPrint "Stopping running PatchbayTray..."
    nsExec::Exec 'taskkill /IM PatchbayTray.exe /F'
    Pop $0
    ; MIDIb@y is now part of this app and would compete for the same UDP ports
    nsExec::Exec 'taskkill /IM MidiBay.exe /F'
    Pop $0
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "MIDIb@y"
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "MidiBay"
    Sleep 800

    DetailPrint "Installing files to $INSTDIR ..."
    SetOutPath "$INSTDIR"
    File "..\build\Release\PatchbayTray.exe"
    File "..\build\Release\AsioMixer6Ch.dll"
    File "readme.txt"

    DetailPrint "Pre-seeding the default patch (per user)..."
    CreateDirectory "$APPDATA\Patchbay"
    SetOutPath "$APPDATA\Patchbay"
    ${IfNot} ${FileExists} "$APPDATA\Patchbay\default.patchbay"
        File "/oname=default.patchbay" "default.patchbay"
    ${EndIf}
    ${IfNot} ${FileExists} "$APPDATA\Patchbay\last_patch.txt"
        FileOpen $0 "$APPDATA\Patchbay\last_patch.txt" w
        FileWrite $0 "$APPDATA\Patchbay\default.patchbay"
        FileWriteByte $0 13
        FileWriteByte $0 10
        FileClose $0
    ${EndIf}

    DetailPrint "Registering ASIO driver (AsioMixer6Ch)..."
    ${DisableX64FSRedirection}
    nsExec::Exec '"$SYSDIR\regsvr32.exe" /s "$INSTDIR\AsioMixer6Ch.dll"'
    Pop $0
    ${EnableX64FSRedirection}
    ${If} $0 != 0
        MessageBox MB_ICONEXCLAMATION|MB_OK \
            "regsvr32 returned code $0. $\nThe ASIO driver may not have been registered. $\nCheck whether Reaper sees 'Patchb@y'."
    ${EndIf}

    DetailPrint "Allowing network MIDI (RTP-MIDI) from the local network..."
    nsExec::Exec '"$SYSDIR\netsh.exe" advfirewall firewall delete rule name="REALTIMEProject MIDI"'
    Pop $0
    nsExec::Exec '"$SYSDIR\netsh.exe" advfirewall firewall add rule name="REALTIMEProject MIDI" dir=in action=allow protocol=UDP localport=5004-5007 remoteip=localsubnet program="$INSTDIR\PatchbayTray.exe"'
    Pop $0

    DetailPrint "Configuring automatic start with Windows..."
    ; Recria o auto-start apenas se o usuario nao desligou o toggle
    ; (AutoStart=0 em HKCU\Software\Patchbay) e a entrada nao existe.
    ClearErrors
    ReadRegStr $0 HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "PatchbayTray"
    ${If} $0 == ""
        StrCpy $1 1
        ClearErrors
        ReadRegDWORD $1 HKCU "Software\Patchbay" "AutoStart"
        ${If} ${Errors}
            StrCpy $1 1
        ${EndIf}
        ${If} $1 != 0
            WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" \
                "PatchbayTray" '"$INSTDIR\PatchbayTray.exe"'
        ${EndIf}
    ${EndIf}

    WriteRegStr HKLM "Software\Patchbay" "InstallDir" $INSTDIR
    WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "Patchb@y"
    WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${PRODUCT_VERSION}"
    WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
    WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\PatchbayTray.exe"
    WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
    WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" 0x00020000

    WriteUninstaller "$INSTDIR\Uninstall.exe"

    ; Self-update runs this Setup with /S, which skips the Finish page - so
    ; bring the audio service back up directly when installing silently.
    ${If} ${Silent}
        Exec '"$INSTDIR\PatchbayTray.exe"'
    ${EndIf}
SectionEnd

; ---------------------------------------------------------------------------
; Section: VB-Cable (download at install time from the official site)
; ---------------------------------------------------------------------------
Section "Start Menu shortcuts" SEC_SM
    SectionIn 1 2
    SetShellVarContext all
    ${If} $SMFolder == ""
        StrCpy $SMFolder "Patchbay"
    ${EndIf}
    CreateDirectory "$SMPROGRAMS\$SMFolder"
    ; Cleanup shortcuts from installs prior to the Patchb@y rename.
    Delete "$SMPROGRAMS\$SMFolder\Patchbay.lnk"
    Delete "$DESKTOP\Patchbay.lnk"
    CreateShortCut "$SMPROGRAMS\$SMFolder\Patchb@y.lnk" "$INSTDIR\PatchbayTray.exe"
    CreateShortCut "$SMPROGRAMS\$SMFolder\Uninstall Patchb@y.lnk" "$INSTDIR\Uninstall.exe"
SectionEnd

Section /o "Desktop shortcut" SEC_DT
    SectionIn 1
    SetShellVarContext all
    CreateShortCut "$DESKTOP\Patchb@y.lnk" "$INSTDIR\PatchbayTray.exe"
SectionEnd

Section "VB-Cable (downloads and installs if needed)" SEC_VBC
    SectionIn 1
    ClearErrors
    ReadRegStr $0 HKLM "SYSTEM\CurrentControlSet\Services\VBAudioVACMME" "ImagePath"
    ${IfNot} ${Errors}
        DetailPrint "VB-Cable is already installed - skipping."
        Goto done
    ${EndIf}

    DetailPrint "Preparing VB-Cable installation (official VB-Audio package)..."
    SetOutPath "$TEMP"
    File "vbcable.ps1"
    nsExec::ExecToLog 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$TEMP\vbcable.ps1"'
    Pop $1

    ${If} $1 == 0
        DetailPrint "VB-Cable installed successfully."
        Goto done
    ${EndIf}
    ${If} $1 == 2
        DetailPrint "VB-Cable is already installed - skipping."
        Goto done
    ${EndIf}

    DetailPrint "VB-Cable silent install failed (code $1). Launching graphical installer..."
    ${If} ${FileExists} "$TEMP\PatchbayVBCable\pack\VBCABLE_Setup_x64.exe"
        ExecWait '"$TEMP\PatchbayVBCable\pack\VBCABLE_Setup_x64.exe"'
    ${EndIf}

    ClearErrors
    ReadRegStr $2 HKLM "SYSTEM\CurrentControlSet\Services\VBAudioVACMME" "ImagePath"
    ${If} ${Errors}
        MessageBox MB_ICONINFORMATION|MB_OK \
            "Could not install VB-Cable automatically.$\n$\nDownload it manually from: https://www.vb-audio.com/Cable/$\n(install the VBCABLE_Driver_Pack and run this installer's Setup again)."
    ${Else}
        DetailPrint "VB-Cable installed by the graphical installer."
    ${EndIf}

done:
SectionEnd

; ---------------------------------------------------------------------------
; Section: loopMIDI (virtual MIDI ports). Its license does not allow bundling,
; so winget fetches the official package. Skipped on silent self-updates.
; ---------------------------------------------------------------------------
Section "loopMIDI (virtual MIDI ports, downloaded)" SEC_LOOP
    SectionIn 1
    ${If} ${Silent}
        Goto loopdone
    ${EndIf}
    ${If} ${FileExists} "$PROGRAMFILES32\Tobias Erichsen\loopMIDI\loopMIDI.exe"
        DetailPrint "loopMIDI is already installed - skipping."
        Goto loopdone
    ${EndIf}
    DetailPrint "Installing loopMIDI with winget (needs internet)..."
    nsExec::ExecToLog 'cmd.exe /c winget install --id TobiasErichsen.loopMIDI --exact --silent --accept-package-agreements --accept-source-agreements'
    Pop $0
    ${IfNot} ${FileExists} "$PROGRAMFILES32\Tobias Erichsen\loopMIDI\loopMIDI.exe"
        MessageBox MB_ICONINFORMATION|MB_OK \
            "loopMIDI could not be installed automatically.$\nThe official download page will open."
        ExecShell "open" "https://www.tobias-erichsen.de/software/loopmidi.html"
    ${EndIf}
loopdone:
SectionEnd

; ---------------------------------------------------------------------------
; Section descriptions (components page)
; ---------------------------------------------------------------------------
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_LOOP} "Virtual MIDI ports by Tobias Erichsen, from the official package via winget (accepts its license). Needs internet."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_VCR} "Microsoft Visual C++ v14 runtime (x64), bundled. Required for Patchb@y to start."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_CORE} "Patchb@y audio service + virtual ASIO driver. Required."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_SM} "Start Menu shortcuts."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_DT} "Desktop shortcut."
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC_VBC} "Virtual audio cable used for the WINDOWS return. Downloaded from the official VB-Audio site at install time (needs internet)."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; ---------------------------------------------------------------------------
; Uninstaller
; ---------------------------------------------------------------------------
Section "Uninstall"
    SetRegView 64

    DetailPrint "Stopping PatchbayTray..."
    nsExec::Exec 'taskkill /IM PatchbayTray.exe /F'
    Pop $0
    Sleep 800

    nsExec::Exec '"$SYSDIR\netsh.exe" advfirewall firewall delete rule name="REALTIMEProject MIDI"'
    Pop $0

    DetailPrint "Unregistering ASIO driver..."
    ${DisableX64FSRedirection}
    nsExec::Exec '"$SYSDIR\regsvr32.exe" /u /s "$INSTDIR\AsioMixer6Ch.dll"'
    ${EnableX64FSRedirection}

    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "PatchbayTray"

    DetailPrint "Removing shortcuts..."
    SetShellVarContext all
    !insertmacro MUI_STARTMENU_GETFOLDER Application $SMFolder
    ${If} $SMFolder == ""
        StrCpy $SMFolder "Patchbay"
    ${EndIf}
    Delete "$SMPROGRAMS\$SMFolder\Patchb@y.lnk"
    Delete "$SMPROGRAMS\$SMFolder\Uninstall Patchb@y.lnk"
    RMDir "$SMPROGRAMS\$SMFolder"
    Delete "$DESKTOP\Patchb@y.lnk"

    DetailPrint "Removing files..."
    Delete "$INSTDIR\PatchbayTray.exe"
    Delete "$INSTDIR\AsioMixer6Ch.dll"
    Delete "$INSTDIR\readme.txt"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"

    ; Remove the default patch only when it is still the one in use.
    ${If} ${FileExists} "$APPDATA\Patchbay\last_patch.txt"
        ClearErrors
        FileOpen $0 "$APPDATA\Patchbay\last_patch.txt" r
        ${IfNot} ${Errors}
            FileRead $0 $1
            FileClose $0
            StrCpy $1 "$1" -2
            StrLen $2 "default.patchbay"
            StrCpy $3 $1 "" -$2
            ${If} $3 == "default.patchbay"
                Delete "$APPDATA\Patchbay\default.patchbay"
                Delete "$APPDATA\Patchbay\last_patch.txt"
            ${EndIf}
        ${EndIf}
    ${EndIf}

    DeleteRegKey HKLM "${UNINST_KEY}"
    DeleteRegKey HKLM "Software\Patchbay"
    SetRegView 32
    DeleteRegKey HKLM "${UNINST_KEY}"
    DeleteRegKey HKLM "Software\Patchbay"
SectionEnd
