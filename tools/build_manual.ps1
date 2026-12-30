# Builds "Manual do LiveRig Host.pdf" from docs/manual/manual.html with Edge (or Chrome) in headless mode.
#
# usage: powershell -File build_manual.ps1 -Repo "<repo folder>" [-Shots "<PNGs from manual_shots.ps1>"] [-Out "<pdf>"]
# With -Shots, the new screenshots are copied into docs/manual/img first.
param([Parameter(Mandatory)] [string] $Repo, [string] $Shots = "", [string] $Out = "")

$ErrorActionPreference = "Stop"
$manual = Join-Path $Repo "docs\manual"
$img = Join-Path $manual "img"
New-Item -ItemType Directory -Force $img | Out-Null
if ($Shots -ne "") { Copy-Item (Join-Path $Shots "*.png") $img -Force }
if ($Out -eq "") { $Out = Join-Path $manual "Manual do LiveRig Host.pdf" }

$browser = @("C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
             "C:\Program Files\Microsoft\Edge\Application\msedge.exe",
             "C:\Program Files\Google\Chrome\Application\chrome.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $browser) { throw "Edge or Chrome not found" }

$html = (Resolve-Path (Join-Path $manual "manual.html")).Path
$url = "file:///" + ($html -replace "\\", "/" -replace " ", "%20")
$profile = Join-Path $env:TEMP "liverig-manual-browser"
$ErrorActionPreference = "Continue"   # the browser logs harmless errors on stderr
& $browser --headless=new --disable-gpu --no-first-run "--user-data-dir=$profile" --no-pdf-header-footer "--print-to-pdf=$Out" $url 2>$null | Out-Null
Start-Sleep -Seconds 2
Get-Item $Out | Select-Object FullName, Length
