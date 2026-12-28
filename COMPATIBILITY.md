# FOURM GTA IV Compatibility Matrix

## 1. Supported Operating Systems
* **Windows 10 (64-bit, 1903+)** — Supported (`FourMServer.exe` & `FourMLauncher.exe` x64; `FourMClient.dll` x86 WOW64).
* **Windows 11 (64-bit)** — Supported (verified build environment: Windows SDK `10.0.26100.0`).

## 2. Grand Theft Auto IV PC Versions

| GTA IV Version | Binary Arch | Origin / Distribution | Detection Status | Native Integration Status |
|---|---|---|---|---|
| **1.0.7.0** (`1.0.7.0`) | x86 (32-bit) | Retail / Legacy Steam | **Supported** | Known `scrEngine` + `CPatches` offset profile + AOB fallback |
| **1.0.8.0** (`1.0.8.0`) | x86 (32-bit) | Steam Pre-CE Patch | **Supported** | AOB signature scanner for `FindNativeAddress` & `CScriptVM` |
| **1.2.0.43 / 1.2.0.59** | x86 (32-bit) | Complete Edition (Steam / RGL) | **Partial / Experimental** | Version & PE detected; AOB scanner targets `FindNativeAddress` & `IDirect3DDevice9`; requires live CE testing |
| **1.0.4.0** (`1.0.4.0`) | x86 (32-bit) | Legacy Modding Patch | **Detected** | Known legacy offset profile; recommends upgrading to `1.0.7.0` or `1.0.8.0` |
| **Incompatible / Cracked / Unknown** | Any | Modified `.exe` | **Gracefully Rejected** | Launcher reports exact version mismatch and refuses unsafe memory patching |

## 3. Legitimate Ownership & DRM Policy
* FOURM **does not** patch, bypass, or disable Rockstar Games Launcher ownership checks, Steamworks DRM, or SecuROM.
* `FourMLauncher.exe` validates `GTAIV.exe` on disk (PE header + file version) and injects `FourMClient.dll` only after legitimate process creation, or loads cleanly as an `.asi` plugin via an existing ASI loader.

## 4. Compatibility Notes vs. FiveM
* FiveM `.fxmanifest` Lua resources cannot be assumed 1:1 compatible because GTA IV uses **RAGE IV natives** (e.g., `CREATE_CHAR`, `CREATE_CAR`, `SET_CHAR_COORDINATES`) rather than GTA V natives (`CREATE_PED`, `SET_ENTITY_COORDS`).
* FOURM exposes a clean, documented Lua API (`CreateVehicle`, `SetPlayerPosition`, `GetPlayerPosition`, `SetPlayerHealth`, `GiveWeapon`, `SetWeather`, `SetTime`, `TriggerClientEvent`, `TriggerServerEvent`, `RegisterCommand`) that bridges across `IGameAdapter` so server/client scripts stay portable.
