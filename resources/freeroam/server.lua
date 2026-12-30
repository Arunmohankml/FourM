-- Full CitizenIV Freeroam Server (Lua 5.4 compatible)
local spawnPoints = {
    { x = -341.36, y = 1144.80, z = 15.79 },
    { x = -310.0, y = 150.0, z = 14.5 },
    { x = -295.0, y = 165.0, z = 14.5 },
    { x = -325.0, y = 135.0, z = 14.5 },
}

local weapons = {
    baseballbat = 1,
    bat = 1,
    poolcue = 2,
    knife = 3,
    grenade = 4,
    molotov = 5,
    pistol = 7,
    deagle = 9,
    deserteagle = 9,
    shotgun = 10,
    baretta = 11,
    beretta = 11,
    microuzi = 12,
    uzi = 12,
    mp5 = 13,
    ak47 = 14,
    ak = 14,
    m4 = 15,
    sniper = 16,
    m40a1 = 17,
    rpg = 18,
    rocketlauncher = 18,
}

-- Load admins from server.cfg (replaces CitizenIV hardcoded name == "Lion")
local serverAdmins = {}
local function loadAdmins()
    serverAdmins = {}
    local cfg = io.open('server.cfg', 'r')
    if not cfg then return end
    for line in cfg:lines() do
        local name, level = line:match('^%s*add_admin%s+"([^"]+)"%s+(%d+)')
        if name and tonumber(level) and tonumber(level) > 0 then
            serverAdmins[name:lower()] = tonumber(level)
        end
    end
    cfg:close()
end
loadAdmins()

local function isAdmin(src)
    if src == 0 then return true end
    local name = GetPlayerName(src)
    return name ~= nil and (serverAdmins[name:lower()] or 0) > 0
end

local function chat(target, text, color)
    TriggerClientEvent('chatMessage', target, 'Server', color or { 0, 153, 255 }, text)
end

local function notify(src, text)
    TriggerClientEvent('fourm:notify', src, text)
end

local function stringsplit(str, delim)
    local t = {}
    if type(str) ~= 'string' then return t end
    local sep = delim or ' '
    local pattern = '([^' .. sep .. ']+)'
    for part in str:gmatch(pattern) do
        table.insert(t, part)
    end
    return t
end

local function isNumber(str)
    return tonumber(str) ~= nil
end

AddEventHandler('playerJoining', function(name)
    local src = source
    local sp = spawnPoints[((src - 1) % #spawnPoints) + 1]
    SetPlayerPosition(src, sp.x, sp.y, sp.z)
    SetPlayerHealth(src, 200.0)
    TriggerClientEvent('refreshPlayerBlips', -1)
    chat(src, '^2Welcome to FourM Liberty City! Type ^3/commands ^2for all commands.')
end)

AddEventHandler('playerDropped', function()
    TriggerClientEvent('refreshPlayerBlips', -1)
end)

RegisterServerEvent('playerActivated')
AddEventHandler('playerActivated', function()
    TriggerClientEvent('refreshPlayerBlips', -1)
end)

RegisterServerEvent('playerSpawned')
AddEventHandler('playerSpawned', function()
    TriggerClientEvent('refreshPlayerBlips', -1)
end)

RegisterServerEvent('savePos')
AddEventHandler('savePos', function(x, y, z, heading)
    if not isAdmin(source) then return end
    local f, err = io.open('pos.txt', 'a')
    if not f then return print(err) end
    f:write(tostring(tonumber(x) or 0) .. ', ' .. tostring(tonumber(y) or 0) .. ', ' .. tostring(tonumber(z) or 0) .. ' heading ' .. tostring(tonumber(heading) or 0) .. '\n')
    f:close()
    chat(source, '^2Saved position to pos.txt')
end)

RegisterServerEvent('saveCar')
AddEventHandler('saveCar', function(x, y, z)
    if not isAdmin(source) then return end
    local f, err = io.open('cars.txt', 'a')
    if not f then return print(err) end
    f:write('car_generator { ' .. tostring(tonumber(x) or 0) .. ', ' .. tostring(tonumber(y) or 0) .. ', ' .. tostring(tonumber(z) or 0) .. ' }\n')
    f:close()
    chat(source, '^2Saved vehicle generator to cars.txt')
end)

RegisterServerEvent('saveRandomPickup')
AddEventHandler('saveRandomPickup', function(x, y, z)
    if not isAdmin(source) then return end
    local f, err = io.open('pickups.txt', 'a')
    if not f then return print(err) end
    f:write('createPickup(getPickupType(' .. tostring(math.random(0, 2)) .. '), 23, 200, ' .. tostring(tonumber(x) or 0) .. ', ' .. tostring(tonumber(y) or 0) .. ', ' .. tostring(tonumber(z) or 0) .. ')\n')
    f:close()
end)

-- Register all CitizenIV + FourM commands via RegisterCommand (works from chat, console, and ExecutePlayerCommand)
local function showCommands(src)
    chat(src, '^6Commands: ^3/veh (name) | /car (hash) | /vehcol (c1) (c2) | /repair | /fix | /flip | /clean | /heal | /armour | /givewep (name) | /allweapons | /suicide | /tp (id/name/x y z) | /hudon | /hudoff | /moddedvehicles | /host | /players | /pos')
    if isAdmin(src) then
        chat(src, '^6Admin: ^3/weather (0-10) | /time (h) [m] | /godmode | /giverpg | /blip (sprite) (col) | /checkpoint | /savepos | /savecar | /audio (name) | /msgtoeveryone (msg) | /chattoeveryone (msg) | /menu (F12)')
    end
end
RegisterCommand('commands', showCommands)
RegisterCommand('help', showCommands)

RegisterCommand('moddedvehicles', function(src)
    chat(src, '^3Vehicles: ^7Admiral | Ambulance | Annihilator | SuperGT | Faction | Infernus | Maverick | nstockade | Police | Police2 | polpatriot | Sultan | Taxi | Turismo')
end)

RegisterCommand('players', function(src)
    local ids = GetPlayers()
    local parts = {}
    for _, id in ipairs(ids) do
        table.insert(parts, tostring(id) .. ':' .. tostring(GetPlayerName(id) or '?'))
    end
    chat(src, '^2Online (' .. tostring(#ids) .. '): ^7' .. table.concat(parts, ', '))
end)

RegisterCommand('car', function(src, args)
    if src == 0 then return end
    local model = args[1]
    if not model then
        model = 'comet'
    end
    if tonumber(model) then
        local x, y, z = GetPlayerPosition(src)
        if not x then return end
        local vehId = CreateVehicle(tonumber(model), x + 3.0, y, z + 0.5, 0.0)
        notify(src, 'Spawned vehicle ID ' .. tostring(vehId))
    else
        TriggerClientEvent('createCarAtPlayerPos', src, model)
    end
end)

RegisterCommand('veh', function(src, args)
    if src == 0 then return end
    local name = args[1]
    if not name or #name < 1 or #name > 30 or not name:match('^%w+$') then
        return chat(src, '^1Usage: /veh (vehicle name)')
    end
    TriggerClientEvent('createCarAtPlayerPos', src, name)
end)

RegisterCommand('vehcol', function(src, args)
    if src == 0 then return end
    local c1, c2 = tonumber(args[1]), tonumber(args[2])
    if not c1 or not c2 or c1 % 1 ~= 0 or c2 % 1 ~= 0 or c1 < 0 or c2 < 0 or c1 > 255 or c2 > 255 then
        return chat(src, '^1Invalid carcolours. Usage: /vehcol (id1) (id2)')
    end
    TriggerClientEvent('changeCarColor', src, c1, c2)
end)

RegisterCommand('givewep', function(src, args)
    if src == 0 then return end
    local wname = (args[1] or ''):lower()
    local wid = weapons[wname]
    if not wid then
        return chat(src, '^1Unknown weapon. Try: pistol, deagle, shotgun, uzi, mp5, ak47, m4, sniper, rpg, grenade, molotov, knife, baseballbat')
    end
    TriggerClientEvent('giveWeapon', src, wid, 50000)
    notify(src, 'Given weapon: ' .. wname)
end)

RegisterCommand('allweapons', function(src)
    if src == 0 then return end
    for _, wid in ipairs({ 1, 3, 4, 5, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18 }) do
        TriggerClientEvent('giveWeapon', src, wid, 50000)
    end
    chat(src, '^2All weapons given!')
end)

local function doTeleport(src, args)
    if src == 0 then return end
    if #args >= 3 and isNumber(args[1]) and isNumber(args[2]) and isNumber(args[3]) then
        local x, y, z = tonumber(args[1]), tonumber(args[2]), tonumber(args[3])
        SetPlayerPosition(src, x, y, z)
        return TriggerClientEvent('setPos', src, x, y, z)
    end
    local target = table.concat(args, ' ')
    if target == '' then
        return chat(src, '^1Usage: /tp (player ID/name) or /tp (x) (y) (z)')
    end
    local targetLower = target:lower()
    for _, id in ipairs(GetPlayers()) do
        if id ~= src and (tonumber(target) == id or (GetPlayerName(id) or ''):lower() == targetLower) then
            local x, y, z = GetPlayerPosition(id)
            if x then
                SetPlayerPosition(src, x + 1.0, y, z)
                return TriggerClientEvent('tpToPlayer', src, tostring(id))
            end
        end
    end
    chat(src, '^1Player not found: ' .. target)
end
RegisterCommand('tp', doTeleport)
RegisterCommand('goto', doTeleport)

RegisterCommand('heal', function(src)
    if src == 0 then return end
    SetPlayerHealth(src, 200.0)
    TriggerClientEvent('setHealth', src, 200)
    notify(src, 'Health restored to 200')
end)

local function doArmour(src)
    if src == 0 then return end
    TriggerClientEvent('giveArmour', src, 200)
    notify(src, 'Armour restored to 200')
end
RegisterCommand('armor', doArmour)
RegisterCommand('armour', doArmour)

RegisterCommand('flip', function(src)
    if src > 0 then TriggerClientEvent('flipVehicle', src) end
end)

local function doFix(src)
    if src > 0 then TriggerClientEvent('fixVehicle', src) end
end
RegisterCommand('fix', doFix)
RegisterCommand('repair', doFix)

local function doClean(src)
    if src > 0 then TriggerClientEvent('cleanYourCar', src) end
end
RegisterCommand('clean', doClean)
RegisterCommand('carwash', doClean)

local function doKill(src)
    if src > 0 then TriggerClientEvent('kill', src) end
end
RegisterCommand('kill', doKill)
RegisterCommand('suicide', doKill)

RegisterCommand('hudoff', function(src)
    if src > 0 then TriggerClientEvent('hudOff', src) end
end)

RegisterCommand('hudon', function(src)
    if src > 0 then TriggerClientEvent('hudOn', src) end
end)

RegisterCommand('host', function(src)
    TriggerClientEvent('showScreenMsg', src, '~b~FourM Dedicated Server ~g~(Authoritative)')
    chat(src, '^2Host: ^3FourM Dedicated Server')
end)

RegisterCommand('pos', function(src, args)
    if src == 0 then return end
    if #args >= 3 and isAdmin(src) then
        local x = tonumber((args[1] or ''):gsub(',', ''))
        local y = tonumber((args[2] or ''):gsub(',', ''))
        local z = tonumber((args[3] or ''):gsub(',', ''))
        if x and y and z then
            SetPlayerPosition(src, x, y, z)
            return TriggerClientEvent('setPos', src, x, y, z)
        end
    end
    local x, y, z = GetPlayerPosition(src)
    if x then
        chat(src, string.format('^3Pos: ^7%.2f, %.2f, %.2f', x, y, z))
    end
end)

-- Admin commands (authorized via server.cfg add_admin)
RegisterCommand('checkpoint', function(src)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    TriggerClientEvent('createCheckpoint', src)
end)

RegisterCommand('audio', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    if args[1] then TriggerClientEvent('playAudioStuff', src, args[1]) end
end)

RegisterCommand('giverpg', function(src)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    TriggerClientEvent('giveWeapon', src, 18, 7)
end)

RegisterCommand('godmode', function(src)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    TriggerClientEvent('godmode', src)
end)

RegisterCommand('savecar', function(src)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    TriggerClientEvent('sendSaveCar', src)
end)

RegisterCommand('savepos', function(src)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    TriggerClientEvent('sendPos', src)
end)

RegisterCommand('blip', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    if not isNumber(args[1]) or not isNumber(args[2]) then
        return chat(src, '^1Usage: /blip (sprite) (colour)')
    end
    TriggerClientEvent('createBlip', src, tonumber(args[1]), tonumber(args[2]))
end)

RegisterCommand('weather', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    local w = tonumber(args[1])
    if not w or w < 0 or w > 10 then
        return chat(src, '^1Usage: /weather (0-10)')
    end
    SetWeather(math.floor(w))
    TriggerClientEvent('setWeather', -1, math.floor(w))
    chat(-1, '^2Weather changed to ^3' .. tostring(math.floor(w)))
end)

RegisterCommand('time', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    local h = tonumber(args[1])
    local m = tonumber(args[2]) or 0
    if not h or h < 0 or h > 23 then
        return chat(src, '^1Usage: /time (hour 0-23) [minute 0-59]')
    end
    SetTime(math.floor(h), math.floor(m))
    TriggerClientEvent('setTime', -1, math.floor(h), math.floor(m))
    chat(-1, string.format('^2Time set to ^3%02d:%02d', math.floor(h), math.floor(m)))
end)

RegisterCommand('msgtoeveryone', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    local msg = table.concat(args, ' ')
    if #msg < 1 then return chat(src, '^1Usage: /msgtoeveryone (message)') end
    TriggerClientEvent('showScreenMsg', -1, '~r~' .. msg, 5000)
end)

RegisterCommand('chattoeveryone', function(src, args)
    if not isAdmin(src) then return chat(src, '^1Admin only.') end
    local msg = table.concat(args, ' ')
    if #msg < 1 then return chat(src, '^1Usage: /chattoeveryone (message)') end
    TriggerClientEvent('chatMessage', -1, '', { 0, 153, 255 }, '^1' .. msg)
end)

-- Keep CitizenIV chatMessage -> commandEntered event compatibility
AddEventHandler('chatMessage', function(src, name, message)
    if type(message) == 'string' and message:sub(1, 1) == '/' and #message >= 2 then
        local parts = stringsplit(message:sub(2), ' ')
        local cmd = table.remove(parts, 1)
        if cmd and type(ExecutePlayerCommand) == 'function' then
            if ExecutePlayerCommand(src, message:sub(2)) then
                CancelEvent()
            end
        end
    end
end)
