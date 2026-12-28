# FOURM Development Status

## Completed Milestones
* **Milestone A — Research & Feasibility:** Inspected `citizenfx/fivem`, `IVMultiplayer`, `IV-Network`, and `gtac-module-sdk`. Documented clean-room MIT architecture in `RESEARCH.md`, `ARCHITECTURE.md`, `COMPATIBILITY.md`, and `LICENSES.md`.
* **Milestone B — Build System & Shared Protocol:** Configured dual x64/x86 CMake build with vendored Lua 5.4.7, MinHook, nlohmann/json, and `fourm_shared` (versioned 16-byte header, reliable-ordered + unreliable-sequenced UDP, snapshot interpolator).
* **Milestone C — Dedicated Server (`FourMServer.exe`):** Authoritative UDP server, HTTP `/info.json` & `/players.json` discovery, `server.cfg` parser, rate limiting, `bans.json`, and colored admin console.
* **Milestone D — Client Integration (`FourMClient.dll`, `FourM.asi`, `FourMInjector.exe`):** x86 `IGameAdapter` / `GTAIVAdapter`, PE/FileVersion detector, MinHook D3D9 `EndScene`/`Reset`/`WndProc` overlay, and interpolated UDP `ClientNetwork`.
* **Milestone E — Desktop Launcher (`FourMLauncher.exe` + `client/ui/`):** Dark FiveM-inspired UI with live server probing, direct connect, favorites, recents, GTA IV path/PE validation, and local server launch.
* **Milestone F — Resource & Scripting Framework:** Embedded Lua 5.4.7 `fxmanifest.lua` loader, dependency resolution, `CreateThread`/`Wait` coroutine scheduler, events, and `chat` / `freeroam` / `admin` resources.
* **Milestone G — Automated Testing & Packaging:** Unit tests, live two-client UDP integration tests, documentation, and verified `dist/` release layout.

## Known Limitations
* GTA IV is not installed on this test machine, so live in-game `GTAIV.exe` injection and native ped/vehicle rendering remain unverified until run on a machine with GTA IV PC installed.
* `GTAIVAdapter` currently includes a base-relative `FindNativeAddress` RVA for `1.0.7.0`; `1.0.8.0` and Complete Edition `1.2.0.x` require verified AOB signatures tested against those game binaries.
