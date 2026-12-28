# FOURM — Phase 1 Ecosystem Research & Feasibility Report

## 1. Objective
Establish a legally clean, technically viable, buildable multiplayer framework (**FOURM**) for **Grand Theft Auto IV (PC, x86)** inspired by FiveM / CitizenFX's modular resource and dedicated-server architecture.

## 2. Reference Repositories Inspected

### 2.1 `citizenfx/fivem`
* **License:** Dual-structured (`LICENSE` at repo root):
  * Core framework directories (`code/client/shared/`, `code/client/citicore/`, `code/client/launcher/`, `code/client/common/`, `code/tools/`, `code/components/citizen-*/`, `code/components/font-renderer/`, `code/components/vfs-core/`) are **LGPL-2.0**.
  * Game-specific and networking components (`gta-*-five`, `gta-*-ny`, `rage-*-ny`, `net*`, `nui-*`) fall under the **Rockstar Games Creator Platform License Agreement** (`fivem.net/terms`), which restricts derivative platform redistribution.
* **Architecture Findings:**
  * Component-based loader (`components.json` + `CfxCore` / `CoreRT`), separating `rage:*:ny`, `gta:*:ny`, `citizen:*`, `nui:*`, and `net*`.
  * `code/components/rage-scripting-ny/` hooks RAGE `scrThread` (`scrEngine`) and blocks native single-player startup scripts (`HookBlockNativeScript.cpp`).
  * `code/components/gta-core-ny/` manages game initialization, pools, and flags.
  * `code/components/gta-net-ny/` implements core networking and host synchronization for Liberty City (`ny`).
  * `code/components/citizen-server-impl/` and `citizen-resources-core/` implement resource manifests (`fxmanifest.lua`), Lua/JS/C# runtimes, event dispatch (`RegisterNetEvent`, `TriggerClientEvent`), and dedicated server management.
* **Feasibility Decision:** Use CitizenFX strictly as an **architectural reference** (modular component boundaries, `fxmanifest.lua` resource lifecycle, `scrThread` / `IGameAdapter` abstraction, client/server event bus). Do **not** copy non-LGPL Take-Two-licensed source files into FOURM.

### 2.2 `anumaz/IVMultiplayer` (IV:MP) & `GTA-Network/IV-Network`
* **License:** **GNU General Public License v3.0 (GPLv3)** (`Documents/License.txt`).
* **Architecture Findings:**
  * **Client (`Client/Core/`):** 32-bit x86 DLL injected via `LaunchHelper` (`CreateProcessW` with `CREATE_SUSPENDED` + `LoadLibrary`).
  * **GTA IV Integration (`Client/Core/Game/COffsets.cpp`, `CPatches.cpp`, `CIVScriptHook.cpp`):**
    * Detects GTA IV versions `1.0.4.0`, `1.0.0.4`, `1.0.6.0`, `1.0.7.0`, EFLC `1.1.1.0`, `1.1.2.0`.
    * Hooks `CScriptVM::Process` and `GetRunningScriptThread` to run multiplayer logic safely inside GTA IV's script thread context (`scrThread`), invoking RAGE natives (`CreatePlayer`, `DoScreenFadeIn`, entity/vehicle/ped natives).
    * Disables single-player `main.sco`, parked/random traffic, scenario peds, and SecuROM/RGSC blocking paths in legacy patches.
  * **Networking (`Network/Core/`):** Built around legacy **RakNet** with bitstreams and RPC handlers (`CNetworkServer`, `CRakNetInterface`).
  * **Limitations:** Hardcoded legacy offsets break on newer Steam/Rockstar Complete Edition builds (`1.2.0.43`–`1.2.0.59`); RakNet 3/4 codebase and VS2010 `.vcxproj` files are obsolete; GPLv3 license requires any direct code reuse to re-license the entire derivative under GPLv3.
* **Feasibility Decision:** Use clean-room knowledge of GTA IV's x86 `scrThread` / `NativeInvoke` / `IDirect3DDevice9` architecture without copying GPLv3 source code. Build a clean, pattern-scannable `IGameAdapter` (`GTAIVAdapter`) in modern C++20 under the MIT License.

### 2.3 `gtaconnected/gtac-module-sdk`
* **License:** **Public Domain (Unlicense)** (`LICENSE`).
* **Architecture Findings:** Demonstrates a clean C++ interface (`GalacticInterfaces.h`, `SDKHelper.h`) for decoupling host engine modules and third-party plugins.

## 3. Component Compatibility Matrix

| Subsystem | FiveM (`citizenfx/fivem`) | IV:MP / IV-Network | FOURM Decision (Clean-Room MIT) |
|---|---|---|---|
| **Dedicated Server** | C++ `FXServer` (`citizen-server-*`) | C++ `CServer` + RakNet | **New C++20 x64 `FourMServer.exe`** with WinSock2 UDP + HTTP discovery |
| **Networking Protocol** | ENet / custom reliable UDP + TCP | Legacy RakNet | **New `fourm-shared` WinSock2 UDP** (reliable-ordered + unreliable-sequenced channels) |
| **Scripting Runtime** | Lua / V8 / Mono | Squirrel | **Embedded Lua 5.4.7 (MIT)** with FiveM-style `fxmanifest.lua` & `CreateThread` / `Wait` |
| **GTA IV Integration** | `gta-*-ny` / `rage-*-ny` (x86) | `Client.Core` (x86, hardcoded offsets) | **New x86 `FourMClient.dll` (.asi)** implementing `IGameAdapter` + MinHook + pattern/offset table |
| **In-Game Overlay** | CEF (`nui-core`) + DX9/11 | CEGUI + DX9 | **New DX9 `EndScene`/`Present` + `WndProc` hook** rendering chat, player list, and HUD notifications |
| **Desktop Launcher** | C++ Launcher + CEF UI | Win32 Dialog | **New `FourMLauncher.exe` (x64)** with embedded local HTTP API + Edge/WebView2 dark FiveM-style UI |
| **Build System** | Custom `prebuild.cmd` + Premake5 | Legacy VS2010 `.sln` | **CMake 3.20+ & Ninja/MSVC 2022** (dual x64 server/launcher + x86 client DLL build) |

## 4. Local Environment Audit (Verified)
* **Compiler:** MSVC `14.44.35207` (VS 2022 BuildTools, supports both **x86** and **x64**).
* **SDK:** Windows 10/11 SDK `10.0.26100.0`.
* **Build Tools:** CMake, Ninja, MSBuild, Git `2.51.0`, Python `3.11.9`, Node.js.
* **Local GTA IV Installation:** Not present on this machine's mounted `C:` drive (`D:` referenced in legacy `CitizenFX.ini` is unmounted; Steam library on `C:` currently contains GTA V `271590`). Therefore, live in-game `GTAIV.exe` launch testing must be flagged as **Pending external GTA IV installation**, while all protocol, server, resource, launcher, and DLL compilation/unit/integration tests run locally.
