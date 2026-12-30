# Starts LiveRig Host in an isolated automation folder and opens the local control socket.
# The user's own session and settings are never touched unless -UseUserData is passed.
#
# usage: powershell -File tools/liverig_agent.ps1 -Exe "<LiveRig Host.exe>" [-Port 8093] [-Session <file>] [-Tablet] [-Fresh]
param(
    [Parameter(Mandatory)] [string] $Exe,
    [int] $Port = 8093,
    [string] $Session = "",
    [switch] $Tablet,
    [switch] $Fresh,
    [switch] $UseUserData
)

$ErrorActionPreference = "Stop"
$repo = Split-Path $PSScriptRoot -Parent
$data = Join-Path $env:TEMP "liverig-agent-data"
$user = Join-Path $env:APPDATA "LiveRig Host"

if ($Fresh -and (Test-Path $data)) { Remove-Item $data -Recurse -Force }
New-Item -ItemType Directory -Force $data | Out-Null

if (-not $UseUserData) {
    foreach ($f in "plugins.xml", "latency.txt", "favorites.txt", "audio.xml") {
        if (Test-Path (Join-Path $user $f)) { Copy-Item (Join-Path $user $f) $data -Force }
    }
    foreach ($d in "Stills", "Chains", "Presets", "Templates") {
        if (Test-Path (Join-Path $user $d)) { Copy-Item (Join-Path $user $d) $data -Recurse -Force }
    }
    if (-not (Test-Path (Join-Path $data "Templates")) -and (Test-Path (Join-Path $repo "resources\templates"))) {
        Copy-Item (Join-Path $repo "resources\templates") $data -Recurse -Force
    }
}

$env:LIVERIG_DATA = $data
$arguments = @("--control", "$Port")
if ($Session) { $arguments += @("--session", "`"$Session`"") }
if ($Tablet) { $arguments += "--tablet" }

$p = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
Write-Output "LiveRig Host started (PID $($p.Id))"
Write-Output "  control : 127.0.0.1:$Port"
Write-Output "  data    : $data"
Write-Output "  MCP     : python tools/liverig_mcp.py --port $Port"
Write-Output "  probe   : python tools/liverig_mcp.py --port $Port  (then paste a tools/call on stdin)"
