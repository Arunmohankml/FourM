# Synchronization overhaul

## Implemented

Player and vehicle snapshots use source timestamps, per-entity buffering, bounded extrapolation and monotone position curves. The client adapts its delay to observed packet spacing and jitter. It resets the buffer on discontinuities and changes of vehicle authority. The game adapter separates gait and jump transitions and applies gradual corrections. Road vehicles, bikes, boats and aircraft have different correction settings.

Eight script clips from the shipped RP resources have an allowlisted group and name. The client samples their phase and plays them when loaded. Other script clips and engine transitions remain outside this catalog. The adapter also handles ragdoll and respawn transitions. These native calls require in-game validation.

The server schedules nearby and distant updates separately and reduces repeated idle snapshots. Negotiated batching packs full, independently decodable snapshots into datagrams of at most 1,400 bytes. Reliable control messages use a contiguous acknowledgment sequence when both peers negotiate ordered delivery. A legacy peer retains the original packet format. Vehicle ownership changes are sent reliably to ordered peers.

The server advances its clock from `sv_time`. The setting `sv_clock_millis_per_minute` defaults to 2000. Set it to 0 to freeze time. Server scripts can call `SetTime` and `SetWeather`. Clients receive the current time on join and during periodic world synchronization.

## Shared world resource

The optional shared-world resource manages up to 12 scripted pedestrians, traffic vehicles or props. Enable it with `ensure shared-world`. Server scripts can call `FourMWorld.create(kind, model, x, y, z, heading, driverModel)`, `FourMWorld.move(id, x, y, z, heading)` and `FourMWorld.remove(id)`. Traffic needs a car model and a pedestrian driver model. Other kinds omit the driver model. Creation returns an ID or nil when the pool is full.

A nearby client owns each moving entity. Other clients display its reported pose. The server selects a new owner when the current owner leaves or stops reporting. Interest distances have hysteresis. Props are static until moved by the server. The client releases its handles on stream-out and session end.

This resource covers explicitly created entities. Existing ambient GTA IV pedestrians and traffic remain locally simulated. Their collisions, AI decisions and reactions can differ across clients. The resource has no synchronized physical collision solver or interior partitioning. Its pose reporting uses reliable Lua events and is intended for small pools.

## Repeatable tests

Build with `scripts/build.ps1`. Run CTest against `builds/x64` with the Release configuration. Run `node tests/sync_lab.mjs` and `node tests/world_clock.mjs` from the repository root. The lab starts an isolated loopback server, three UDP clients and the x86 Lua runtime. It covers ordered retries, streaming, ownership migration, jump delivery and idle scheduling. The Lua lifecycle test substitutes engine natives.

Set `FOURM_LOAD=1` before running the lab for 32 UDP peers. Set `FOURM_BATCH=0` for an unbatched comparison. The lab records logs under a new `builds/sync-*` directory. It leaves the active game and installed distribution unchanged.

## Measurements

In the deterministic constant-speed simulation, 70 ms delay, ±25 ms jitter and 10% loss produced 2.83 m/s RMS speed error with arrival-timed interpolation and 0.37 m/s with source timing. At 140 ms delay, ±65 ms jitter and 20% loss the values were 4.70 and 0.31 m/s. These figures describe the synthetic trace and depend on the scenario.

A 32-peer loopback run reported 1,420 snapshot packets/s and 1,850,592 bytes/s with batching. The unbatched run reported 21,819 packets/s and 2,116,504 bytes/s. These are sampled server windows on this machine. Both runs delivered state for all other peers. Actual game performance depends on frame rate, entity count and network conditions.

## In-game verification still needed

No two-game-client visual comparison was completed. The running installation was left untouched. Native animation playback, landing, vehicle handling, ragdolls, interior transitions and shared AI need visual testing on two GTA IV clients. The headless tests cannot establish that these look correct.

Client logs emit `[Motion]`, `[Sync]` and `[GameSync]` metrics every five seconds. Server logs include tick rate and snapshot traffic. Compare the same route and actions on both clients, capture the logs and record both views. Test walking, turns, jumping, landing, swimming, passenger changes, vehicle classes, streaming and reconnects under latency and loss. Check for duplicate entities and corrections after stream-out.

## Research

The reference comparison is in [SYNC_REFERENCE_COMPARISON.md](SYNC_REFERENCE_COMPARISON.md). The implementation uses principles described in [Snapshot Interpolation](https://gafferongames.com/post/snapshot_interpolation/) and [State Synchronization](https://gafferongames.com/post/state_synchronization/). GTA IV native signatures were checked against the bundled `natives_iv.lua`.

