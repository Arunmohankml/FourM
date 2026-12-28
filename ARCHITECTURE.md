# FOURM Architecture

## 1. Design Principles
1. **Clean-Room & Permissively Licensed:** All FOURM code is written in modern C++20/C++17 under the MIT License using MIT/BSD-compatible dependencies (Lua 5.4.7, MinHook, nlohmann/json, WinSock2).
2. **Strict Separation of Game Logic (`IGameAdapter`):** Zero GTA IV memory addresses or engine types leak into networking, resource management, or server code.
3. **Authoritative Server:** The dedicated server (`FourMServer.exe`, x64) owns session IDs, network entity IDs, player state, entity ownership, rate limiting, permissions, and Lua server resources.
4. **x86 Client / x64 Host Split:** Because `GTAIV.exe` is a 32-bit (`x86`) Windows binary, `FourMClient.dll` (and `FourM.asi`) is compiled as **Win32 (x86)** while `FourMServer.exe` and `FourMLauncher.exe` are compiled as **x64**.

## 2. Directory Layout
```text
FOURM/
├── shared/                 # Versioned binary protocol, serializer, WinSock2 reliable/unreliable UDP
├── server/                 # FourMServer.exe (x64): authoritative server, HTTP discovery, Lua 5.4, console
├── client/
│   ├── game-integration/   # FourMClient.dll (x86): IGameAdapter, GTAIVAdapter, MinHook, DX9 overlay
│   ├── launcher/           # FourMLauncher.exe (x64): GTA IV detector, PE validator, injector, UI host
│   └── ui/                 # Dark FiveM-inspired HTML5/CSS3/JS Launcher UI
├── resources/              # Built-in Lua resources (chat, freeroam, admin)
├── tools/
│   └── fourm-cli-test/     # FourMTestClient.exe (x64): headless real-UDP multiplayer integration client
├── tests/                  # Automated unit & protocol tests
├── docs/                   # API_REFERENCE.md, RESOURCE_DEVELOPMENT.md, TROUBLESHOOTING.md
├── scripts/                # Automated build (x86 + x64) and dist/ packaging scripts
└── third_party/            # Vendored Lua 5.4.7, MinHook, nlohmann/json
```

## 3. Networking & Protocol (`fourm-shared`)
* **Transport:** Non-blocking WinSock2 UDP socket with dual channels:
  * Reliable control messages use contiguous acknowledgments and retries when ordered delivery is negotiated. Legacy peers retain the original behavior.
  * Unreliable snapshots carry source timestamps. Per-entity buffers handle interpolation and bounded prediction. Negotiated batches combine independently decodable snapshots within the datagram limit.
* **Protocol Header (`16 bytes`):**
  * `magic` (`uint32_t = 0x464F5552` `'FOUR'`)
  * `version` (`uint16_t = 2`)
  * `type` (`uint8_t` packet opcode)
  * `flags` (`uint8_t`: reliable, sequenced, ordered and batch negotiation)
  * `seq` (`uint16_t`)
  * `ack` (`uint16_t`)
  * `payloadSize` (`uint16_t`, validated `<= 1400` MTU-safe)
  * `reserved` (`uint16_t`)
* **HTTP Discovery Endpoint (Server TCP Port = `sv_port`):**
  * `GET /info.json` — Server name, gamemode, players, maxclients, version, tags.
  * `GET /players.json` — Connected player list and pings.
  * Enables `FourMLauncher.exe` and external server lists to query live servers without fake/static data.

## 4. GTA IV Integration Layer (`IGameAdapter` -> `GTAIVAdapter`)
* **Execution Context:** Hooks `CScriptVM::Process` (or runs via ASI script fiber) so all RAGE native calls execute strictly on GTA IV's main game thread.
* **Supported Game Detection:** Reads PE `VS_FIXEDFILEINFO` from `GTAIV.exe` and validates x86 PE machine type (`IMAGE_FILE_MACHINE_I386`).
* **Offset + Signature Strategy:** Combines known version offset tables (`1.0.7.0`, `1.0.8.0`, `1.2.0.43` Complete Edition) with AOB signature scanning (`scrThread`, `NativeRegistration` / `FindNativeAddress`, `GetLocalPlayerPed`).
* **In-Game Multiplayer UI:** Hooks `IDirect3DDevice9::EndScene` and `Reset` via MinHook + `SetWindowLongW(GWLP_WNDPROC)` to render an interactive chat box (`T`), player list (`TAB` / `Z`), connection banner, and server notifications.
* **Entity Interpolation:** Maintains a 100ms interpolation buffer per remote network entity (`Player` and `Vehicle`) to eliminate jitter and teleportation between 20 Hz server snapshots.
