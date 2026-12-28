param([string]$ProjectRoot = (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))
$ErrorActionPreference = "Stop"
$Running = Get-Process -Name GTAIV,FourMServer,FourMLauncher -ErrorAction SilentlyContinue
if ($Running) { throw "Close GTA IV, FourMServer and FourMLauncher before applying this update." }
$Targets = @(
    @{Source="FourMClient.dll"; Target="dist\FourM-Launcher\FourMClient.dll"},
    @{Source="FourMServer.exe"; Target="dist\FourM-Launcher\FourMServer.exe"},
    @{Source="FourMServer.exe"; Target="dist\FourM-VKRP-Server\FourMServer.exe"},
    @{Source="util.lua"; Target="dist\FourM-VKRP-Server\resources\rp\util.lua"}
)
foreach ($Entry in $Targets) {
    if (!(Test-Path -LiteralPath "$PSScriptRoot\payload\$($Entry.Source)")) { throw "Missing payload" }
    if (!(Test-Path -LiteralPath (Join-Path $ProjectRoot $Entry.Target))) { throw "Missing target $($Entry.Target)" }
}
$Backup = Join-Path $PSScriptRoot ("backup-" + [guid]::NewGuid().ToString("N"))
foreach ($Entry in $Targets) {
    $Target = Join-Path $ProjectRoot $Entry.Target
    $Saved = Join-Path $Backup $Entry.Target
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Saved) | Out-Null
    Copy-Item -LiteralPath $Target -Destination $Saved
}
foreach ($Entry in $Targets) {
    Copy-Item -LiteralPath "$PSScriptRoot\payload\$($Entry.Source)" -Destination (Join-Path $ProjectRoot $Entry.Target) -Force
}
Write-Host "Update applied. Backup saved in $Backup"

