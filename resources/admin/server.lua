RegisterCommand("weather", function(source, args)
    local w = tonumber(args[1]) or 0
    SetWeather(w)
    TriggerClientEvent("fourm:notify", -1, "Weather changed to " .. tostring(w))
end)

RegisterCommand("time", function(source, args)
    local h = tonumber(args[1]) or 12
    local m = tonumber(args[2]) or 0
    SetTime(h, m)
    TriggerClientEvent("fourm:notify", -1, string.format("Time set to %02d:%02d", h, m))
end)

CreateThread(function()
    while true do
        Wait(60000)
        -- Periodic server heartbeat log available to admin scripts
    end
end)
