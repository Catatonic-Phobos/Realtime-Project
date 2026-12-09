@echo off
rem ---------------------------------------------------------------
rem Optional Authenticode signing hook (no-op when not configured).
rem Set ONE of these before calling build_installer.bat:
rem   SIGN_CERT_SHA1  SHA1 thumbprint of a cert in the Windows store
rem                   (works with cloud HSMs like Certum SimplySign,
rem                   which present a virtual smart card in the store)
rem   SIGN_PFX        path to a .pfx file, plus SIGN_PFX_PASS
rem Usage: call sign.bat <file>
rem ---------------------------------------------------------------
if "%~1"=="" exit /b 0
if defined SIGN_PFX goto havecert
if defined SIGN_CERT_SHA1 goto havecert
exit /b 0

:havecert
set "SIGNTOOL="
for /f "delims=" %%I in ('dir /b /o-n "%ProgramFiles(x86)%\Windows Kits\10\bin" 2^>nul') do (
    if not defined SIGNTOOL if exist "%ProgramFiles(x86)%\Windows Kits\10\bin\%%I\x64\signtool.exe" set "SIGNTOOL=%ProgramFiles(x86)%\Windows Kits\10\bin\%%I\x64\signtool.exe"
)
if not defined SIGNTOOL (
    echo [sign] signtool.exe not found - skipping signature on %~nx1
    exit /b 0
)
rem RFC 3161 timestamp keeps signatures valid after the cert expires.
set "TSURL=http://timestamp.digicert.com"
if defined SIGN_PFX (
    "%SIGNTOOL%" sign /f "%SIGN_PFX%" /p "%SIGN_PFX_PASS%" /fd sha256 /tr %TSURL% /td sha256 "%~1"
) else (
    "%SIGNTOOL%" sign /sha1 %SIGN_CERT_SHA1% /fd sha256 /tr %TSURL% /td sha256 "%~1"
)
if errorlevel 1 (
    echo [sign] WARNING: signing FAILED for %~nx1
    exit /b 1
)
echo [sign] Signed %~nx1
exit /b 0
