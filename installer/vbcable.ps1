# VB-Cable bootstrap for the Patchbay installer.
# Runs elevated (the NSIS installer is already admin).
# Exit codes: 0 = installed ok, 2 = already installed, 3 = download failed,
#             4 = package layout unexpected, 1 = other error.

$ErrorActionPreference = 'Stop'
try {
    $svc = Get-Service -Name 'VBAudioVACMME' -ErrorAction SilentlyContinue
    if ($svc) { Write-Output 'ALREADY_INSTALLED'; exit 2 }

    $tmp = Join-Path $env:TEMP 'PatchbayVBCable'
    New-Item -ItemType Directory -Force -Path $tmp | Out-Null
    $zip = Join-Path $tmp 'VBCABLE_Driver_Pack43.zip'
    $dir = Join-Path $tmp 'pack'
    $setup = Join-Path $dir 'VBCABLE_Setup_x64.exe'

    if (-not (Test-Path $setup)) {
        if (Test-Path $zip) { Remove-Item $zip -Force -ErrorAction SilentlyContinue }
        $urls = @(
            'https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip',
            'https://www.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip'
        )
        $ok = $false
        foreach ($u in $urls) {
            try {
                [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
                Invoke-WebRequest -Uri $u -OutFile $zip -UseBasicParsing
                if ((Get-Item $zip).Length -gt 1MB) { $ok = $true; break }
            } catch { }
        }
        if (-not $ok) { Write-Output 'DOWNLOAD_FAILED'; exit 3 }
        Expand-Archive -Path $zip -DestinationPath $dir -Force
    }

    if (-not (Test-Path $setup)) {
        # Some pack revisions nest one level deeper.
        $nested = Get-ChildItem -Path $dir -Recurse -Filter 'VBCABLE_Setup_x64.exe' | Select-Object -First 1
        if ($nested) { $setup = $nested.FullName } else { Write-Output 'NO_SETUP_EXE'; exit 4 }
    }

    # Documented VB-Audio silent switches: -i install, -h no GUI.
    $p = Start-Process -FilePath $setup -ArgumentList '-i', '-h' -Wait -PassThru
    Write-Output ("SETUP_EXIT=" + $p.ExitCode)
    Start-Sleep -Seconds 2
    $svc = Get-Service -Name 'VBAudioVACMME' -ErrorAction SilentlyContinue
    if ($svc) { Write-Output 'INSTALLED_OK'; exit 0 }
    Write-Output 'INSTALL_UNVERIFIED'
    exit 1
} catch {
    Write-Output ("ERROR=" + $_.Exception.Message)
    exit 1
}
