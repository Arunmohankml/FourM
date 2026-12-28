# FOURM Test Results

## Multiplayer and VKRP verification, 28 December 2026

The x64 server and x86 client built in Release mode. The installed binaries match the build outputs. The VKRP server also has the corresponding debugging symbols. Backups of replaced files are under `builds/sync-update-*/backup-*`.

| Check | Observed result |
| --- | --- |
| CTest on x64 | Three consecutive passes |
| Loopback with 32 synthetic UDP clients | All clients received recent states from the other 31. The run delivered 262,910 player states. The load phase used players only. |
| Three UDP clients with and without batching | Jump delivery, strike clip and phase, ragdoll entry and recovery, shot filtering and reliable retries passed at the packet level. |
| Vehicle handoff | Driver clocks went from 8,000,040 ms to 40 ms. The relayed timestamp advanced, the next interval was 40 ms and an empty car had zero velocity. |
| Shared world | Synthetic navigation replies produced shared car and pedestrian IDs. Range changes, owner departure, NPC ragdoll and recovery passed. The x86 Lua lifecycle test used stub game natives. |
| VKRP | Registration, legacy login, whitelist, activation, logout and restart passed. The two final login runs logged no Lua errors or fatal exceptions. |
| Interface | Mock DOM tests covered background clicks, explicit close and out-of-order requests. The x86 Lua tests covered focus callbacks and menu paging, selection, cancel and cleanup. |

Run `node tests/nui.mjs` and `node tests/sync_lab.mjs dist/FourM-VKRP-Server/FourMServer.exe` from the repository root after building. Set `FOURM_LOAD=1` for the 32-peer phase. The lab uses a disposable server configuration and synthetic clients. It does not benchmark a full VKRP session.

### Remaining live checks

1. Observe remote punches, jumps, falls and recovery in two GTA IV sessions. Native physics computes ragdoll joints on each machine. The synchronized state covers transitions and body motion.
2. Check navigation placement and vehicle handoff on actual roads. The shared pool caps registered entities at 12 and targets two ambient pedestrians and a car per area. Independent ambient entities outside that pool may differ.
3. Check F11, chat, inventory and car shop focus on the game window, including alt-tab. Measure frame times and run a long VKRP session to investigate intermittent crashes. Earlier server crashes were not reproduced in these tests.

## Earlier build records

## 1. Compilation Verification
* **x64 Release Build (`builds/x64`):** **PASSED**
  * `FourMServer.exe`, `FourMLauncher.exe`, `fourm_unit_tests.exe`, `FourMTestClient.exe`, `fourm_shared.lib`, `lua54.lib`, `minhook.x64.lib`
* **x86 Release Build (`builds/x86`):** **PASSED**
  * `FourMClient.dll`, `FourM.asi`, `FourMInjector.exe`, `fourm_shared.lib`, `lua54.lib`, `minhook.x32.lib`

## 2. Automated Unit & Protocol Tests (`ctest` -> `fourm_unit_tests.exe`)
* **Status:** **PASSED** (1/1 test suite passed in `1.12 sec`)
  * `TestSerializerAndValidation` — Passed (bounds checking, magic/version tampering rejection, `PlayerStateSnapshot` round-trip)
  * `TestReliablePeerAndInterpolator` — Passed (retransmission queue, ACK pruning, duplicate rejection, 100ms snapshot linear interpolation)
  * `TestLiveServerTwoClients` — Passed (in-process server + Lua `chat`/`freeroam` resources + two UDP clients syncing position and disconnect)

## 3. Live Multi-Process Integration Tests (`FourMServer.exe` + `FourMLauncher.exe` + `FourMTestClient.exe`)
* **Server Startup & Lua Resources:** **PASSED** (`FourMServer.exe server.cfg` loaded `chat`, `freeroam`, `admin`)
* **HTTP Discovery Endpoints (`/info.json`, `/players.json`):** **PASSED** (returned live JSON server state, player counts, and RTT ping)
* **Launcher Headless Probe (`FourMLauncher.exe --headless-check`):** **PASSED** (`uiFound: true`, probed `127.0.0.1:30120` in `0 ms`, correctly reported `gtaFound: false` on this machine)
* **Two-Client UDP Multiplayer Test (`FourMTestClient.exe`):** **PASSED**
  * `PlayerOne` (`id=1`) and `PlayerTwo` (`id=2`) connected over real UDP
  * `PlayerTwo` received `PlayerJoin` and `PlayerState` movement+jump snapshot from `PlayerOne`
  * `PlayerOne` received `ChatMessage` from `PlayerTwo` and executed `/car` command
  * `PlayerOne` disconnected cleanly; `PlayerTwo` received `PlayerLeave`; `/info.json` updated to `clients: 1` and `/players.json` reported `[{"id":2,"name":"PlayerTwo","ping":30}]`

## 4. Original test environment (historical)
* **Actual In-Game `GTAIV.exe` Launch & Visual Two-Player Rendering:** **NOT YET TESTED**
  * `GTAIV.exe` is not installed on the local `C:` drive (`D:` referenced in legacy `CitizenFX.ini` is not mounted; Steam on `C:` currently contains GTA V `271590`).
  * Live in-game native invocation (`GTAIVAdapter` RAGE `FindNativeAddress` on `1.0.7.0`/`1.0.8.0`/`1.2.0.x`), `IDirect3DDevice9::EndScene` overlay rendering, and in-game ped/vehicle synchronization must be tested on a machine with a legitimate GTA IV PC installation.
