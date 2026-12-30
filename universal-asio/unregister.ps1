#Requires -RunAsAdministrator
param()

$dll = Join-Path $PSScriptRoot 'UniversalAsio64.dll'
if (Test-Path $dll) {
    Start-Process -FilePath "$env:SystemRoot\System32\regsvr32.exe" `
        -ArgumentList "/u /s `"$dll`"" -Wait | Out-Null
}

Write-Host "Unregistered 'Universal Console ASIO'."
