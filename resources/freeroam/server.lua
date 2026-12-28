local spawnPoints = {
    { x = -310.0, y = 150.0, z = 14.5 },
    { x = -295.0, y = 165.0, z = 14.5 },
    { x = -325.0, y = 135.0, z = 14.5 },
}

AddEventHandler("playerJoining", function(name)
    local src = source
    local sp = spawnPoints[((src - 1) % #spawnPoints) + 1]
    SetPlayerPosition(src, sp.x, sp.y, sp.z)
    SetPlayerHealth(src, 100.0)
end)

RegisterCommand("car", function(source, args)
    if source == 0 then return end
    local x, y, z = GetPlayerPosition(source)
    if not x then return end
    local model = tonumber(args[1]) or 0x71B09986 -- Comet / default IV hash
    local vehId = CreateVehicle(model, x + 3.0, y, z + 0.5, 0.0)
    TriggerClientEvent("fourm:notify", source, "Spawned vehicle ID " .. tostring(vehId))
end)

RegisterCommand("tp", function(source, args)
    if source == 0 then return end
    local x = tonumber(args[1])
    local y = tonumber(args[2])
    local z = tonumber(args[3])
    if x and y and z then
        SetPlayerPosition(source, x, y, z)
    end
end)

RegisterCommand("heal", function(source, args)
    if source == 0 then return end
    SetPlayerHealth(source, 100.0)
    TriggerClientEvent("fourm:notify", source, "Health restored to 100")
end)
