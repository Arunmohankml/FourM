param([string]$ProjectRoot = (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)), [switch]$VerifyOnly)
$ErrorActionPreference = 'Stop'
$Manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'manifest.json') -Raw | ConvertFrom-Json
$Entries = @($Manifest.entries)
foreach ($Entry in $Entries) {
    $Payload = Join-Path $PSScriptRoot $Entry.payload
    $Target = Join-Path $ProjectRoot $Entry.target
    if (!(Test-Path -LiteralPath $Payload -PathType Leaf) -or !(Test-Path -LiteralPath $Target -PathType Leaf)) { throw "Missing file for $($Entry.target)" }
    if ((Get-FileHash -LiteralPath $Payload -Algorithm SHA256).Hash -ne $Entry.sha256) { throw "Payload hash mismatch for $($Entry.target)" }
    if ((Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Entry.originalSha256) { throw "Target changed since staging: $($Entry.target)" }
}
if ($VerifyOnly) { Write-Host 'Payload and target hashes verified.'; exit 0 }
if (Get-Process -Name GTAIV,FourMServer -ErrorAction SilentlyContinue) { throw 'Close GTA IV and FourMServer before applying this update.' }
foreach ($Entry in $Entries) {
    $Target = Join-Path $ProjectRoot $Entry.target
    $Stream = [System.IO.File]::Open($Target, 'Open', 'ReadWrite', 'None')
    $Stream.Dispose()
}
$Backup = Join-Path $PSScriptRoot ('backup-' + [guid]::NewGuid().ToString('N'))
foreach ($Entry in $Entries) {
    $Saved = Join-Path $Backup $Entry.target
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Saved) | Out-Null
    Copy-Item -LiteralPath (Join-Path $ProjectRoot $Entry.target) -Destination $Saved
}
try {
    foreach ($Entry in $Entries) {
        $Target = Join-Path $ProjectRoot $Entry.target
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $Entry.payload) -Destination $Target -Force
        if ((Get-FileHash -LiteralPath $Target -Algorithm SHA256).Hash -ne $Entry.sha256) { throw "Copy verification failed: $Target" }
    }
} catch {
    foreach ($Entry in $Entries) { Copy-Item -LiteralPath (Join-Path $Backup $Entry.target) -Destination (Join-Path $ProjectRoot $Entry.target) -Force }
    throw
}
Write-Host "Update applied. Backup saved in $Backup"
