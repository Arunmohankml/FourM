$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Cmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

Write-Host "=== Configuring & Building FOURM x64 (Server, Launcher, Tests, CLI Test) ===" -ForegroundColor Cyan
& $Cmake -S $Root -B "$Root\builds\x64" -G "Visual Studio 17 2022" -A x64 `
    -DFOURM_BUILD_SERVER=ON -DFOURM_BUILD_LAUNCHER=ON -DFOURM_BUILD_TESTS=ON -DFOURM_BUILD_CLIENT_DLL=OFF
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Cmake --build "$Root\builds\x64" --config Release --parallel 2
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Configuring & Building FOURM x86 (FourMClient.dll, FourM.asi, FourMInjector.exe) ===" -ForegroundColor Cyan
& $Cmake -S $Root -B "$Root\builds\x86" -G "Visual Studio 17 2022" -A Win32 `
    -DFOURM_BUILD_SERVER=OFF -DFOURM_BUILD_LAUNCHER=OFF -DFOURM_BUILD_TESTS=OFF -DFOURM_BUILD_CLIENT_DLL=ON
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Cmake --build "$Root\builds\x86" --config Release --parallel 2
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Build Complete ===" -ForegroundColor Green
