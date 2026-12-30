#Requires -RunAsAdministrator
param()

$dll = Join-Path $PSScriptRoot 'UniversalAsio64.dll'
if (-not (Test-Path $dll)) {
    throw "UniversalAsio64.dll not found next to this script."
}

$process = Start-Process -FilePath "$env:SystemRoot\System32\regsvr32.exe" `
    -ArgumentList "/s `"$dll`"" -Wait -PassThru
if ($process.ExitCode -ne 0) {
    throw "regsvr32 failed with exit code $($process.ExitCode)."
}

$key = 'HKLM:\SOFTWARE\ASIO\Universal Console ASIO'
if (-not (Test-Path $key)) {
    throw "Registration did not create $key."
}

Write-Host "Registered 'Universal Console ASIO'."
Get-ItemProperty $key | Select-Object CLSID, Description, Message
Write-Host "`nOpen UniversalAsioPanel.exe, select the console and Save."
