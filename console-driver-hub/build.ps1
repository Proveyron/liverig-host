$ErrorActionPreference = 'Stop'
$repo = $PSScriptRoot
Push-Location $repo
try {
    python tools\build_catalog.py
    powershell -ExecutionPolicy Bypass -File tools\build_payload.ps1
    dotnet publish -c Release -r win-x64 --self-contained true `
        -p:PublishSingleFile=true `
        -p:IncludeNativeLibrariesForSelfExtract=true `
        -p:EnableCompressionInSingleFile=true `
        -o dist
    Copy-Item README.md, ui-shot.png -Destination dist -Force
    Write-Host "`nReady: $repo\dist\UniversalConsoleDriverHub.exe"
}
finally {
    Pop-Location
}
