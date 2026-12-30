param(
    [string]$Repo = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = 'Stop'
$catalogPath = Join-Path $Repo 'catalog.json'
$catalog = Get-Content $catalogPath -Raw | ConvertFrom-Json
$payload = Join-Path $Repo 'payload'

if (Test-Path $payload) { Remove-Item $payload -Recurse -Force }
New-Item -ItemType Directory -Path $payload | Out-Null

foreach ($pkg in $catalog.packages) {
    $src = [string]$pkg.source
    if (-not (Test-Path $src)) {
        Write-Warning "missing source for $($pkg.key): $src"
        continue
    }
    $dst = Join-Path $payload (Join-Path $pkg.key 'driver')
    New-Item -ItemType Directory -Path $dst -Force | Out-Null
    Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force
    $count = (Get-ChildItem $dst -Recurse -File).Count
    Write-Host ("{0,-30} {1,4} files" -f $pkg.key, $count)
}

$zip = Join-Path $Repo 'payload.zip'
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $payload '*') -DestinationPath $zip -CompressionLevel Optimal
$size = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host "payload.zip: $size MB"
