$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Stage = Join-Path $Root ("builds\vkrp-performance-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path "$Stage\payload" | Out-Null
Copy-Item -LiteralPath "$Root\builds\x86\client\game-integration\Release\FourMClient.dll" -Destination "$Stage\payload\FourMClient.dll"
Copy-Item -LiteralPath "$Root\builds\x64\server\Release\FourMServer.exe" -Destination "$Stage\payload\FourMServer.exe"
Copy-Item -LiteralPath "$Root\dist\FourM-VKRP-Server\resources\rp\util.lua" -Destination "$Stage\payload\util.lua"
& node "$Root\scripts\repair-vkrp-menu.mjs" "$Stage\payload\util.lua"
if ($LASTEXITCODE -ne 0) { throw "Menu patch failed" }
Copy-Item -LiteralPath "$PSScriptRoot\apply-vkrp-performance.ps1" -Destination "$Stage\apply.ps1"
Write-Host "Staged update in $Stage"

