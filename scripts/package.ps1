$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
# Keep the live distribution, VKRP resources and account data intact.
$Dist = Join-Path $Root ("builds\package-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path `
    "$Dist\FourM-Client", `
    "$Dist\FourM-Launcher\ui", `
    "$Dist\FourM-Server\resources", `
    "$Dist\FourM-Server\config", `
    "$Dist\FourM-Server\logs", `
    "$Dist\FourM-SDK\example-resource", `
    "$Dist\Documentation" | Out-Null

# Server package
Copy-Item "$Root\builds\x64\server\Release\FourMServer.exe" "$Dist\FourM-Server\"
Copy-Item "$Root\server.cfg" "$Dist\FourM-Server\"
Copy-Item -Recurse "$Root\resources\*" "$Dist\FourM-Server\resources\"
"@echo off`r`nFourMServer.exe server.cfg`r`npause`r`n" | Set-Content "$Dist\FourM-Server\start_server.bat"

# Client & Launcher package
Copy-Item "$Root\builds\x86\client\game-integration\Release\FourMClient.dll" "$Dist\FourM-Client\"
Copy-Item "$Root\builds\x86\client\game-integration\Release\FourM.asi" "$Dist\FourM-Client\"
Copy-Item "$Root\builds\x86\client\game-integration\Release\FourMInjector.exe" "$Dist\FourM-Client\"

Copy-Item "$Root\builds\x64\client\launcher\Release\FourMLauncher.exe" "$Dist\FourM-Launcher\"
Copy-Item "$Root\builds\x86\client\game-integration\Release\FourMClient.dll" "$Dist\FourM-Launcher\"
Copy-Item "$Root\builds\x86\client\game-integration\Release\FourMInjector.exe" "$Dist\FourM-Launcher\"
Copy-Item "$Root\builds\x64\server\Release\FourMServer.exe" "$Dist\FourM-Launcher\"
Copy-Item -Recurse "$Root\client\ui\*" "$Dist\FourM-Launcher\ui\"

Copy-Item "$Root\dist\FourM-Launcher\natives_iv.lua" "$Dist\FourM-Launcher\"
Copy-Item "$Root\dist\FourM-Launcher\natives_iv.lua" "$Dist\FourM-Client\"

# SDK & Docs
Copy-Item -Recurse "$Root\shared\include\*" "$Dist\FourM-SDK\"
Copy-Item "$Root\client\game-integration\include\fourm_client\game_adapter.hpp" "$Dist\FourM-SDK\"
Copy-Item -Recurse "$Root\resources\freeroam\*" "$Dist\FourM-SDK\example-resource\"

Copy-Item "$Root\README.md","$Root\ARCHITECTURE.md","$Root\COMPATIBILITY.md","$Root\LICENSES.md","$Root\BUILD.md","$Root\SERVER_SETUP.md","$Root\CLIENT_SETUP.md","$Root\TEST_RESULTS.md" "$Dist\Documentation\" -ErrorAction SilentlyContinue
Copy-Item -Recurse "$Root\docs\*" "$Dist\Documentation\" -ErrorAction SilentlyContinue

Write-Host "Packaged FOURM release into $Dist" -ForegroundColor Green
