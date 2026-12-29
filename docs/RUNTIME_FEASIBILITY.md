# FourM Core feasibility and first implementation

## Runtime boundaries

The x64 launcher selects an installation and stages server resources. The x86 injector starts the game and loads FourMClient. The DLL applies early patches during process attach, then starts its worker. In `client/game-integration/src/gtaiv_adapter.cpp`, the 1.0.7.0 script callback samples player state and applies queued entity operations. D3D9 EndScene and Reset manage the overlay. WebView2 has a separate UI thread. The client network worker decodes packets, advances motion tracks and hands target poses to the adapter. The server owns network identifiers and seats. The shared-world resource leases NPC simulation to a nearby client.

These boundaries determine where an enhancement can run. Distance sorting and telemetry aggregation can consume copied snapshots on a worker. Model requests, ped tasks, collision queries and native handle creation belong on the game thread. D3D resources need device-thread ownership and reset handling. A reference count on a FourM object says nothing about whether GTA still owns the underlying handle.

## Community source review

| Reviewed source | Finding and compatibility decision |
|---|---|
| [FusionFix frame-rate module](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/blob/9a663fb/source/frameratevigilante.ixx) | Uses separate instruction patterns and localized changes for effects including water and particle updates. Compare an individual effect at several frame rates before changing its timer. Each hook site needs independent verification on FourM's executable. GPL-3.0 license file. |
| [SISCO core](https://github.com/ChunkLeChuck/SISCO/blob/54bb8df/core/sis_core.h) and [wrong-host test](https://github.com/ChunkLeChuck/SISCO/blob/54bb8df/SIS/sis_load.cpp) | Distinguishes DXVK budgeting from the native renderer and considers address-space pressure as well as video memory. Its wrong-host test is a useful model for compatibility tests. A GPU budget alone cannot establish how much contiguous address space a 32-bit game can reserve. MIT license file. |
| [IV-SDK pool layout](https://github.com/Zolika1351/iv-sdk/blob/dddbd3f/include/CPool.h) | Pool metadata is useful for a read-only occupancy probe after validating layout, stride and slot validity. Reusing or retaining a raw slot across streaming transitions risks referring to a different entity. GPL-3.0 license file. |
| [GTA4-Reversed streaming implementation](https://github.com/master4824/gta4-reversed/blob/db66134/source/Game/Streaming.cpp) | Separates archive mount state, streaming callbacks, configuration and allocation-cache destruction on the 1.0.7.0 target. These operations have initialization and teardown ordering. Matching the version label alone cannot establish compatibility with a modified executable. MIT license file. |

The implementation in this pass uses original FourM code. No third-party module, shader, source file or asset was incorporated.

## First implementation

* **Executable gate.** Both early patches and normal hook initialization now check the installed x86 executable profile. The profile records PE timestamp 0x4bd9efbe and mapped image size 0x1851000. Initialization also checks the file version. Other executable profiles require their own verified hook maps. These checks identify a build family. Modifications at individual patch sites can still conflict, so the next compatibility change should verify every overwritten instruction sequence before starting a patch group.
* **Pending model requests.** The vehicle and remote-player creation paths share a fixed 128-slot table. Each caller still checks native residency. While a model is pending the module allows a fresh request every 200 ms. A resident result clears the slot, and hash collisions allow a request through. No engine pointer, asset ownership or mission reference is cached. Set `FOURM_COALESCE_MODEL_REQUESTS=0` in the launcher's environment for a baseline run.
* **Diagnostic workload.** The compiled unit test runs 32 entity callers over four continuously pending models for 60 frames in one simulated second. It checks the exact number of submissions and immediate re-request after eviction. This measures calls avoided under contention. Disk throughput, frame time and native AI CPU cost require an in-game measurement.

## Implementation order and measurement

1. **Record a baseline.** Use the same game binary, route, camera, save state, weather, resource set and server population. Alternate the module toggle over multiple cold and warm runs. Record frame and game-thread p50/p95/p99, model request counts, request-to-residency latency, and entity creation latency. Existing GameSync and network counters measure only portions of total frame time.
2. **Schedule FourM entities.** Prioritize remote players, occupied cars and nearby moving entities. Budget creation and destruction separately. Carry unfinished work to the next tick and revalidate the network ID, ownership epoch and native handle before executing. Leave pathfinding and vehicle control with the current simulator. Test seat changes, disconnects and late entry during pending loads.
3. **Track memory and worker pressure.** Sample process commit, working set, largest free virtual region, queue depths, allocation counts and oldest queued item. Size independent work queues using measured peaks. Coalesce obsolete pose updates while retaining ordered lifecycle events. A growing working set alone cannot distinguish a leak from a cache.
4. **Investigate engine streaming and rendering.** Trace duplicate archive reads, texture uploads, collision residency and main-thread stalls before moving decompression or I/O. Check D3D9 and DXVK separately through repeated device resets. Count live textures and state blocks, measure render-hook time and verify releases during shutdown.
5. **Investigate physics last.** Repeat the same impact, jump and ragdoll at 30, 60 and 120 FPS. Compare displacement, settling time and animation phase across peers. Physics pool changes, AI scheduling inside GTA, shadow/LOD changes and a new timestep all need separate evidence and ownership analysis.

The first expected benefit is lower native-call volume when many FourM entities await the same model. A distant-AI budget may help CPU-bound sessions, while an asset queue may help streaming-bound sessions. Neither benefit establishes an FPS increase without the controlled runs above. Native pool resizing, asynchronous engine calls and physics replacement remain research items.
