# Instalador completo: AsioMixer6Ch + VB-Cable
# Execute este script em um PowerShell aberto COMO ADMINISTRADOR.

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$DllPath = Join-Path $ProjectDir "build\Release\AsioMixer6Ch.dll"
$ExePath = Join-Path $ProjectDir "build\Release\MixerPreview.exe"

Write-Host "1. Registrando driver ASIO (AsioMixer6Ch.dll)..." -ForegroundColor Cyan
if (Test-Path $DllPath) {
    Start-Process regsvr32.exe -ArgumentList "/s `"$DllPath`"" -Wait -NoNewWindow
    Write-Host "   AsioMixer6Ch.dll registrado com sucesso!" -ForegroundColor Green
} else {
    Write-Host "   AVISO: $DllPath nao encontrado. Compile o projeto antes." -ForegroundColor Yellow
}

Write-Host "2. Baixando e instalando VB-Cable (driver virtual para o Windows)..." -ForegroundColor Cyan
$TempDir = Join-Path $env:TEMP "VBCableSetup"
New-Item -ItemType Directory -Force -Path $TempDir | Out-Null
$ZipPath = Join-Path $TempDir "VBCABLE_Driver_Pack.zip"
Invoke-WebRequest -Uri "https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip" -OutFile $ZipPath
Expand-Archive -Path $ZipPath -DestinationPath $TempDir -Force

$SetupExe = Join-Path $TempDir "VBCABLE_Setup_x64.exe"
if (Test-Path $SetupExe) {
    Start-Process $SetupExe -Wait
    Write-Host "   VB-Cable instalado!" -ForegroundColor Green
}

Write-Host "3. Criando atalho na Area de Trabalho para o MixerPreview..." -ForegroundColor Cyan
if (Test-Path $ExePath) {
    $WshShell = New-Object -ComObject WScript.Shell
    $Shortcut = $WshShell.CreateShortcut("$([Environment]::GetFolderPath('Desktop'))\ASIO Mixer 6Ch.lnk")
    $Shortcut.TargetPath = $ExePath
    $Shortcut.Save()
    Write-Host "   Atalho criado na Area de Trabalho!" -ForegroundColor Green
}

Write-Host "`nInstalacao concluida! Reinicie o PC se o VB-Cable solicitar." -ForegroundColor Green
