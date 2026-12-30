$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Push-Location $root
try {
    cmd /c build.bat
    if ($LASTEXITCODE -ne 0) { throw "Build failed." }

    $dist = Join-Path $root 'dist\UniversalAsio'
    if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
    New-Item -ItemType Directory -Path $dist | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $dist 'inf') | Out-Null

    Copy-Item 'build\bin\UniversalAsio64.dll' $dist -Force
    Copy-Item 'build\bin\UniversalAsioPanel.exe' $dist -Force
    Copy-Item 'inf\UniversalConsoleWinUSB.inf' (Join-Path $dist 'inf') -Force
    Copy-Item 'register.ps1','unregister.ps1','install-driver.ps1' $dist -Force
    Copy-Item 'README.md','LICENSE','include\asio\LICENSE.txt' $dist -Force -ErrorAction SilentlyContinue
    Copy-Item 'panel.png' $dist -Force -ErrorAction SilentlyContinue

    $zip = Join-Path $root 'dist\UniversalAsio-v1.0.zip'
    if (Test-Path $zip) { Remove-Item $zip -Force }
    Compress-Archive -Path (Join-Path $dist '*') -DestinationPath $zip -CompressionLevel Optimal

    Write-Host "`nBuilt:"
    Get-ChildItem $dist -Recurse -File |
        Select-Object Name, @{n='MB';e={[math]::Round($_.Length/1MB,1)}} |
        Format-Table -AutoSize
    Write-Host "Zip: $zip"
}
finally {
    Pop-Location
}
