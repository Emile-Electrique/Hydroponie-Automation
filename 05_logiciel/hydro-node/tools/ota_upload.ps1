<#
.SYNOPSIS
    Build and upload the hydro-node controller firmware by authenticated
    ArduinoOTA.

.DESCRIPTION
    Prompts for the OTA credential provisioned on the node (serial console
    command `ota-password`, or Connectivité > Secrets in the local page)
    without echoing it, hands it to PlatformIO through the HYDRO_OTA_PASSWORD
    environment variable of this PowerShell process only, and removes the
    variable afterwards. The credential is never written to platformio.ini or
    to a file.

    PlatformIO passes the credential to espota.py on its command line, so it is
    visible to other local processes while the upload runs. ArduinoOTA
    authenticates the upload; it neither encrypts nor signs the image.

    Before writing flash the node commands all eight outputs OFF, commits its
    dose ledger and bottle inventory, and stops PC publication; it refuses the
    update if that barrier is not reached within 3 s. After a successful update
    it reboots with a new boot_id, all outputs OFF, and applies its ordinary
    recovery policy (no interrupted dose is repeated).

.PARAMETER NodeAddress
    IP address (recommended) or hostname of the node.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\ota_upload.ps1 -NodeAddress 192.168.1.60
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$NodeAddress
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

$pio = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\platformio.exe'
if (-not (Test-Path $pio)) {
    $cmd = Get-Command pio -ErrorAction SilentlyContinue
    if ($null -eq $cmd) {
        throw 'PlatformIO Core not found (expected %USERPROFILE%\.platformio\penv\Scripts\platformio.exe or pio on PATH).'
    }
    $pio = $cmd.Source
}

$secure = Read-Host -Prompt "OTA credential for $NodeAddress (input hidden)" -AsSecureString
$bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
try {
    $plain = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
} finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
}
if ($plain.Length -lt 12 -or $plain.Length -gt 64) {
    Remove-Variable plain
    throw 'The node accepts OTA credentials of 12 to 64 characters.'
}

$env:HYDRO_OTA_PASSWORD = $plain
Remove-Variable plain
try {
    & $pio run -d $root -e esp32dev_ota -t upload --upload-port $NodeAddress
    $code = $LASTEXITCODE
} finally {
    Remove-Item Env:\HYDRO_OTA_PASSWORD -ErrorAction SilentlyContinue
}

if ($code -ne 0) {
    Write-Error "OTA upload failed (exit code $code). The node keeps running its current image."
    exit $code
}
Write-Host 'Upload finished. The node reboots with a new boot_id; check the Connectivité page (rollback pending, then confirmed after 60 s of healthy operation).'
