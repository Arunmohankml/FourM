# FOURM Lua Scripting API Reference

Only functions implemented and verified in `FourMServer` are documented below.

## Events & Commands
* `RegisterNetEvent(eventName)` — Marks `eventName` as network-addressable.
* `AddEventHandler(eventName, callback)` — Registers a Lua handler. Built-in server events: `onResourceStart(source, resName)`, `playerJoining(source, name)`, `playerDropped(source, reason)`.
* `TriggerEvent(eventName, ...)` — Triggers server-local event handlers.
* `TriggerClientEvent(eventName, targetPlayerId, ...)` — Sends event to `targetPlayerId` (`-1` broadcasts to all clients).
* `RegisterCommand(commandName, callback)` — Registers `/commandName` (chat) and `commandName` (console). Callback signature: `function(source, args)`.

## Coroutines & Logging
* `CreateThread(fn)` — Spawns a non-blocking Lua coroutine scheduled every server tick.
* `Wait(ms)` — Yields the current `CreateThread` coroutine for `ms` milliseconds.
* `Print(...)` / `print(...)` — Logs to `FourMServer` console and `logs/fourm_server.log`.

## Players, Vehicles & World
* `GetPlayers()` — Returns array table of connected player IDs.
* `GetPlayerName(playerId)` — Returns string or `nil`.
* `GetPlayerPing(playerId)` — Returns RTT in ms (`-1` if invalid).
* `GetPlayerPosition(playerId)` — Returns `x, y, z`.
* `SetPlayerPosition(playerId, x, y, z)` — Teleports player and syncs `PlayerSpawn`.
* `SetPlayerHealth(playerId, health)` — Updates player health.
* `CreateVehicle(modelHash, x, y, z, heading)` — Allocates authoritative network vehicle and returns `entityId`.
* `GetVehicle(entityId)` — Returns `{ id, model, x, y, z, health }` or `nil`.
* `SetWeather(weatherId)` / `SetTime(hour, minute)` — Syncs world weather/time to all clients.
