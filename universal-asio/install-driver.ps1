#Requires -RunAsAdministrator
param()

$inf = Join-Path $PSScriptRoot 'inf\UniversalConsoleWinUSB.inf'
if (-not (Test-Path $inf)) {
    throw "UniversalConsoleWinUSB.inf not found."
}

Write-Host "Adding the WinUSB driver package..."
& "$env:SystemRoot\System32\pnputil.exe" /add-driver "$inf" /install
$code = $LASTEXITCODE

if ($code -ne 0) {
    Write-Warning "pnputil returned $code."
    Write-Host @"

The INF is unsigned, so Windows may reject it on a normal installation.
Two supported options:

1. Recommended: use Zadig (https://zadig.akeo.ie). Select the console's
   audio interface, choose WinUSB, press Install Driver. One interface per
   console. No vendor driver is used after that.

2. For a test machine: enable test signing
       bcdedit /set testsigning on
   reboot, then run this script again. Do not do that on a show machine
   unless you understand the implications.

The ASIO driver itself does not need a signed kernel driver: it is a
user-mode ASIO DLL communicating through Microsoft's WinUSB.
"@
    exit $code
}

Write-Host "WinUSB package added. Reconnect the console, then run register.ps1."
