$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Stage = Join-Path $Root ('builds\vkrp-nui-' + [guid]::NewGuid().ToString('N'))
$Payload = Join-Path $Stage 'payload'
New-Item -ItemType Directory -Force -Path $Payload | Out-Null
$Dll = Join-Path $Root 'builds\x86\client\game-integration\Release\FourMClient.dll'
$Inventory = 'dist\FourM-VKRP-Server\resources\inventory\html\index.html'
Copy-Item -LiteralPath $Dll -Destination (Join-Path $Payload 'FourMClient.dll')
& node (Join-Path $PSScriptRoot 'repair-vkrp-nui.mjs') (Join-Path $Root $Inventory) (Join-Path $Payload 'inventory.html')
if ($LASTEXITCODE -ne 0) { throw 'Inventory repair failed.' }
$Entries = @(
    @{ payload = 'payload\FourMClient.dll'; target = 'dist\FourM-Launcher\FourMClient.dll' },
    @{ payload = 'payload\inventory.html'; target = $Inventory }
)
foreach ($Entry in $Entries) {
    $Entry.sha256 = (Get-FileHash -LiteralPath (Join-Path $Stage $Entry.payload) -Algorithm SHA256).Hash
    $Entry.originalSha256 = (Get-FileHash -LiteralPath (Join-Path $Root $Entry.target) -Algorithm SHA256).Hash
}
@{ entries = $Entries } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $Stage 'manifest.json') -Encoding UTF8
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'apply-vkrp-nui.ps1') -Destination (Join-Path $Stage 'apply.ps1')
& (Join-Path $Stage 'apply.ps1') -ProjectRoot $Root -VerifyOnly
Write-Host "Staged update in $Stage"
