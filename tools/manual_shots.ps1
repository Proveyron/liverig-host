# Renders the manual's screenshots with the app itself (LiveRig Host.exe --manual-shots).
# Uses a separate data folder built from your plugin list, stills and chains plus the demo session,
# so your own rig, sessions and settings are never touched.
#
# usage: powershell -File manual_shots.ps1 -Exe "<LiveRig Host.exe>" -Out "<folder for the PNGs>"
param([Parameter(Mandatory)] [string] $Exe, [Parameter(Mandatory)] [string] $Out, [switch] $Tablet)

$ErrorActionPreference = "Stop"
$user = Join-Path $env:APPDATA "LiveRig Host"
$data = Join-Path $env:TEMP "liverig-manual-data"
if (Test-Path $data) { Remove-Item $data -Recurse -Force }
New-Item -ItemType Directory -Force "$data\Sessions" | Out-Null

foreach ($f in "plugins.xml", "latency.txt", "favorites.txt", "audio.xml") {
    if (Test-Path "$user\$f") { Copy-Item "$user\$f" $data }
}
foreach ($d in "Stills", "Chains", "Presets") {
    if (Test-Path "$user\$d") { Copy-Item "$user\$d" $data -Recurse }
}

$session = Join-Path $data "Sessions\Demo - Show ao vivo.liverig"
python (Join-Path $PSScriptRoot "make_demo_session.py") "$data\plugins.xml" $session
Set-Content "$data\recent.txt" $session -Encoding utf8

New-Item -ItemType Directory -Force $Out | Out-Null
$env:LIVERIG_DATA = $data
$env:LIVERIG_FAKE_INPUTS = "32"   # the recording panel shows a 32-input mixer
$arguments = @("--manual-shots", "`"$Out`"")
if ($Tablet) { $arguments += "--tablet" }   # a 9" 1340 x 800 touch tablet in landscape
$p = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
if (-not $p.WaitForExit(600000)) { $p.Kill(); throw "timed out" }
Get-ChildItem $Out -Filter *.png | Select-Object Name, Length
