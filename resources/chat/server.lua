RegisterNetEvent("fourm:chatMessage")

AddEventHandler("playerJoining", function(name)
    local src = source
    print("[chat] Player joined: " .. tostring(name) .. " (id=" .. tostring(src) .. ")")
    TriggerClientEvent("fourm:notify", -1, tostring(name) .. " joined Liberty City.")
end)

AddEventHandler("playerDropped", function(reason)
    local src = source
    print("[chat] Player left id=" .. tostring(src) .. " reason=" .. tostring(reason))
    TriggerClientEvent("fourm:notify", -1, "Player " .. tostring(src) .. " disconnected.")
end)

RegisterCommand("hello", function(source, args)
    print("Hello from FourM! Invoked by player " .. tostring(source))
    TriggerClientEvent("fourm:notify", source, "Hello from FourM Server!")
end)
