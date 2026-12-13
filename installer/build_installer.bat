@echo off
rem ---------------------------------------------------------------
rem Build the Patchbay Setup.exe (Release binaries + NSIS script).
rem Optional: set NSIS_BIN to the folder containing makensis.exe.
rem ---------------------------------------------------------------
setlocal
cd /d "%~dp0.."

if not exist "build\Release\PatchbayTray.exe" (
    echo [build] Release binaries missing - compiling...
    cmake -B build -A x64 || exit /b 1
    cmake --build build --config Release || exit /b 1
)

set "NSIS_EXE="
if defined NSIS_BIN if exist "%NSIS_BIN%\makensis.exe" set "NSIS_EXE=%NSIS_BIN%\makensis.exe"
if not defined NSIS_EXE if exist "%ProgramFiles(x86)%\NSIS\makensis.exe" set "NSIS_EXE=%ProgramFiles(x86)%\NSIS\makensis.exe"
if not defined NSIS_EXE if exist "%ProgramFiles%\NSIS\makensis.exe" set "NSIS_EXE=%ProgramFiles%\NSIS\makensis.exe"
if not defined NSIS_EXE if exist "%~dp0..\.scratch\inno\nsis-3.11\Bin\makensis.exe" set "NSIS_EXE=%~dp0..\.scratch\inno\nsis-3.11\Bin\makensis.exe"
if not defined NSIS_EXE (
    echo NSIS not found. Install NSIS 3.x or set NSIS_BIN.
    exit /b 1
)

if not exist dist mkdir dist

rem VC++ Redistributable is not stored in git (*.exe is ignored); fetch the
rem official package when missing so a fresh clone can build the installer.
if not exist "installer\vc_redist.x64.exe" (
    echo [installer] Downloading Microsoft VC++ 2015-2022 redistributable ^(x64^)...
    powershell -NoProfile -Command "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; Invoke-WebRequest -Uri 'https://aka.ms/vs/17/release/vc_redist.x64.exe' -OutFile 'installer\vc_redist.x64.exe' -UseBasicParsing" || exit /b 1
)

rem Sign the app binaries before they are packed (optional, see sign.bat).
call "installer\sign.bat" "build\Release\PatchbayTray.exe"
call "installer\sign.bat" "build\Release\AsioMixer6Ch.dll"

echo [installer] Compiling with %NSIS_EXE% ...
"%NSIS_EXE%" "installer\patchbay.nsi" || exit /b 1

rem Optional Authenticode signing (installer\sign.bat; no-op when the
rem SIGN_CERT_SHA1 / SIGN_PFX env vars are not set).
call "installer\sign.bat" "dist\Patchbay-Setup-1.5.10.exe"

echo [installer] OK: dist\Patchbay-Setup-1.5.10.exe
endlocal
