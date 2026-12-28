# FOURM — Grand Theft Auto IV Multiplayer Framework

**FOURM** is a modular, clean-room, MIT-licensed multiplayer platform for **Grand Theft Auto IV (PC)** inspired by the architecture and developer workflow of FiveM / CitizenFX.

## Components
* **FourMServer.exe (x64):** Dedicated authoritative UDP + HTTP server with `server.cfg`, embedded Lua 5.4.7 resource engine, entity/player/vehicle replication, rate limiting, bans, and colored admin console.
* **FourMLauncher.exe (x64):** Desktop launcher with GTA IV PE/version detection, live HTTP server browser, direct IP connect, favorites, recent servers, and settings.
* **FourMClient.dll / FourM.asi + FourMInjector.exe (x86):** GTA IV integration layer (`IGameAdapter` / `GTAIVAdapter`), MinHook DX9 overlay (chat, player list, notifications), and interpolated UDP networking.
* **Resources:** Built-in Lua resources (`chat`, `freeroam`, `admin`) using FiveM-inspired `fxmanifest.lua`.

## Quick Start
1. Build all binaries: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`
2. Package release into `dist/`: `powershell -ExecutionPolicy Bypass -File scripts/package.ps1`
3. Run `dist\FourM-Server\start_server.bat` to start your dedicated server.
4. Run `dist\FourM-Launcher\FourMLauncher.exe` to browse/connect and launch GTA IV.

See [ARCHITECTURE.md](ARCHITECTURE.md), [COMPATIBILITY.md](COMPATIBILITY.md), [BUILD.md](BUILD.md), [SERVER_SETUP.md](SERVER_SETUP.md), and [CLIENT_SETUP.md](CLIENT_SETUP.md).
