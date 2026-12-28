# Building FOURM from Source

## Prerequisites (Windows 10 / 11)
* **Visual Studio 2022** or **Visual Studio Build Tools 2022** with *Desktop development with C++* (MSVC v143)
* **Windows 10/11 SDK** (`10.0.26100.0` or newer)
* **CMake 3.20+** (bundled with Visual Studio 2022)

## Build Commands
Run from the `FOURM` root directory:
```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
```
This configures and builds:
1. `builds\x64` — `FourMServer.exe`, `FourMLauncher.exe`, `fourm_unit_tests.exe`, `FourMTestClient.exe`
2. `builds\x86` — `FourMClient.dll`, `FourM.asi`, `FourMInjector.exe`

## Package Release
```powershell
powershell -ExecutionPolicy Bypass -File scripts/package.ps1
```
Stages binaries and documentation in a new `builds\package-<id>` directory and leaves the live distribution intact. The native Lua wrappers come from `dist\FourM-Launcher`. VKRP resources and private account data remain separate.
