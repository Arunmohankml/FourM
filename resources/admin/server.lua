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

-- Use the base server's existing named admin list.
local trainerAdmins = {}
local cfg = io.open("server.cfg", "r")
if cfg then
    for line in cfg:lines() do
        local name, level = line:match('^%s*add_admin%s+"([^"]+)"%s+(%d+)')
        if name and tonumber(level) > 0 then trainerAdmins[name:lower()] = true end
    end
    cfg:close()
end
local function trainerAllowed(id)
    local name = GetPlayerName(id)
    return name and trainerAdmins[name:lower()]
end
RegisterNetEvent("trainer:requestAccess")
AddEventHandler("trainer:requestAccess",function()
    TriggerClientEvent("updAdmin",source,trainerAllowed(source) and 1 or 0)
end)
local function openAdminMenu(src)
    if trainerAllowed(src) then
        TriggerClientEvent("updAdmin", src, 1)
        TriggerClientEvent("admin:toggleMenu", src)
    else
        TriggerClientEvent("chatMessage", src, "System", {255, 85, 85}, "^1Admin access required (add_admin in server.cfg).")
    end
end
RegisterCommand("menu", openAdminMenu)
RegisterCommand("adminmenu", openAdminMenu)
RegisterNetEvent("sv_changeWeathers")
AddEventHandler("sv_changeWeathers",function(weather)
    if trainerAllowed(source) and type(weather)=="number" and weather%1==0 and weather>=0 and weather<=10 then
        SetWeather(weather)
    end
end)
