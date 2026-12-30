-- Full CitizenIV Freeroam Client (Lua 5.4 compatible)
local hudEnabled = true
local playerBlips = {}

local function isNumber(str)
    return tonumber(str) ~= nil
end

local function round(num, idp)
    local mult = 10 ^ (idp or 0)
    return math.floor(num * mult + 0.5) / mult
end

function ShowText(text, timeout)
    PrintStringWithLiteralStringNow('STRING', tostring(text or ''), tonumber(timeout) or 2500, 1)
end

AddEventHandler('onClientMapStart', function()
    if exports.spawnmanager then
        exports.spawnmanager:setAutoSpawn(true)
        exports.spawnmanager:forceRespawn()
    end
end)

CreateThread(function()
    Print('FourM Freeroam client script initialized')
    SetMoneyCarriedByAllNewPeds(false)
    SetPlayersDropMoneyInNetworkGame(false)
    while true do
        Wait(hudEnabled and 500 or 250)
        DisplayHud(hudEnabled)
        DisplayRadar(hudEnabled)
        DisplayAmmo(hudEnabled)
    end
end)

RegisterNetEvent('refreshPlayerBlips')
AddEventHandler('refreshPlayerBlips', function()
    local players = GetPlayers()
    for _, player in ipairs(players) do
        local sid = GetPlayerServerId(player)
        if playerBlips[sid] and DoesBlipExist(playerBlips[sid]) then
            RemoveBlip(playerBlips[sid])
        end
        if player ~= GetPlayerId() and IsNetworkPlayerActive(player) then
            local ped = GetPlayerChar(player)
            if ped and ped ~= 0 then
                local b = AddBlipForChar(ped)
                if b and b ~= 0 then
                    playerBlips[sid] = b
                    ChangeBlipSprite(b, 0)
                    ChangeBlipScale(b, 0.90)
                    ChangeBlipPriority(b, 3)
                    ChangeBlipColour(b, GetPlayerColour(player))
                    ChangeBlipNameFromAscii(b, GetPlayerName(player) or 'Player')
                end
            end
        end
    end
end)

AddEventHandler('playerSpawned', function()
    CreateThread(function()
        Wait(1200)
        TriggerServerEvent('playerSpawned')
    end)
end)

RegisterNetEvent('giveWeapon')
AddEventHandler('giveWeapon', function(weapon, ammo)
    GiveWeaponToChar(GetPlayerChar(-1), tonumber(weapon) or 7, tonumber(ammo) or 50000, false)
end)

RegisterNetEvent('createCheckpoint')
AddEventHandler('createCheckpoint', function()
    local x, y, z = GetCharCoordinates(GetPlayerChar(-1))
    CreateCheckpoint(3, x + 6.0, y, z, x, y + 10.0, z, 1.0)
    ShowText('~g~Checkpoint created.')
end)

RegisterNetEvent('hudOff')
AddEventHandler('hudOff', function()
    hudEnabled = false
    DisplayHud(false)
    DisplayRadar(false)
    DisplayAmmo(false)
    DisplayCash(false)
    ShowText('~y~HUD disabled.')
end)

RegisterNetEvent('hudOn')
AddEventHandler('hudOn', function()
    hudEnabled = true
    DisplayHud(true)
    DisplayRadar(true)
    DisplayAmmo(true)
    DisplayCash(true)
    ShowText('~g~HUD enabled.')
end)

RegisterNetEvent('playAudioStuff')
AddEventHandler('playAudioStuff', function(audio)
    PlayAudioEvent(tostring(audio))
end)

RegisterNetEvent('showScreenMsg')
AddEventHandler('showScreenMsg', function(text, timeout)
    ShowText(text, timeout or 3000)
end)

local function getIDFromName(name)
    local target = tostring(name or ''):lower()
    for _, i in ipairs(GetPlayers()) do
        if (GetPlayerName(i) or ''):lower() == target then
            return i
        end
    end
    return nil
end

local function teleportToChar(char)
    local x, y, z = GetCharCoordinates(char)
    local h = GetCharHeading(char)
    local me = GetPlayerChar(-1)
    if IsCharInAnyCar(me) then
        WarpCharFromCarToCoord(me, x, y, z)
    end
    SetCharCoordinatesNoOffset(me, x, y, z)
    SetCharHeading(me, h)
end

RegisterNetEvent('tpToPlayer')
AddEventHandler('tpToPlayer', function(nameorid)
    local target = nil
    if isNumber(nameorid) then
        local idx = GetPlayerFromServerId(tonumber(nameorid))
        if idx and idx ~= -1 then target = idx end
    else
        target = getIDFromName(nameorid)
    end
    if not target then return ShowText('~r~Invalid player name/ID.') end
    if target == GetPlayerId() then return ShowText('~r~Cannot teleport to yourself.') end
    local tChar = GetPlayerChar(target)
    if tChar and tChar ~= 0 then
        teleportToChar(tChar)
        ShowText('~g~Teleported to ~y~' .. tostring(GetPlayerName(target)))
    end
end)

RegisterNetEvent('sendPos')
AddEventHandler('sendPos', function()
    local me = GetPlayerChar(-1)
    local x, y, z = GetCharCoordinates(me)
    local h = GetCharHeading(me)
    TriggerServerEvent('savePos', round(x, 5), round(y, 5), round(z, 5), round(h, 2))
    TriggerEvent('createBlip', 63, 2)
end)

RegisterNetEvent('sendSaveCar')
AddEventHandler('sendSaveCar', function()
    local me = GetPlayerChar(-1)
    if not IsCharInAnyCar(me) then return ShowText('~r~You are not in a vehicle!') end
    local x, y, z = GetCarCoordinates(GetCarCharIsUsing(me))
    TriggerServerEvent('saveCar', round(x, 5), round(y, 5), round(z, 5))
end)

RegisterNetEvent('createBlip')
AddEventHandler('createBlip', function(sprite, color)
    local x, y, z = GetCharCoordinates(GetPlayerChar(-1))
    local blip = AddBlipForCoord(x, y, z)
    if blip and blip ~= 0 then
        ChangeBlipSprite(blip, tonumber(sprite) or 1)
        ChangeBlipColour(blip, tonumber(color) or 2)
    end
    ShowText('~g~Blip created.')
end)

RegisterNetEvent('changeCarColor')
AddEventHandler('changeCarColor', function(col1, col2)
    local me = GetPlayerChar(-1)
    if not IsCharInAnyCar(me) then return ShowText('~r~You are not in any vehicle!') end
    ChangeCarColour(GetCarCharIsUsing(me), tonumber(col1) or 0, tonumber(col2) or 0)
    ShowText('~g~Vehicle colour updated.')
end)

RegisterNetEvent('setWeather')
AddEventHandler('setWeather', function(weatherid)
    ForceWeatherNow(tonumber(weatherid) or 0)
end)

RegisterNetEvent('setTime')
AddEventHandler('setTime', function(hour, minute)
    SetTimeOfDay(tonumber(hour) or 12, tonumber(minute) or 0)
end)

RegisterNetEvent('setPos')
AddEventHandler('setPos', function(x, y, z)
    local me = GetPlayerChar(-1)
    SetCharCoordinatesNoOffset(me, tonumber(x) or 0.0, tonumber(y) or 0.0, tonumber(z) or 15.0)
    ShowText(string.format('~g~Warped to ~y~%.1f, %.1f, %.1f', tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0))
end)

RegisterNetEvent('setHealth')
AddEventHandler('setHealth', function(amount)
    SetCharHealth(GetPlayerChar(-1), tonumber(amount) or 200)
end)

RegisterNetEvent('giveArmour')
AddEventHandler('giveArmour', function(amount)
    AddArmourToChar(GetPlayerChar(-1), tonumber(amount) or 200)
end)

RegisterNetEvent('fixVehicle')
AddEventHandler('fixVehicle', function()
    local me = GetPlayerChar(-1)
    if not IsCharInAnyCar(me) then return ShowText('~r~You are not in any vehicle!') end
    FixCar(GetCarCharIsUsing(me))
    ShowText('~g~Vehicle repaired.')
end)

RegisterNetEvent('flipVehicle')
AddEventHandler('flipVehicle', function()
    local me = GetPlayerChar(-1)
    if not IsCharInAnyCar(me) then return ShowText('~r~You are not in any vehicle!') end
    local car = GetCarCharIsUsing(me)
    local x, y, z = GetCarCoordinates(car)
    local h = GetCarHeading(car)
    SetCarCoordinates(car, x, y, z)
    SetCarHeading(car, h)
    ShowText('~g~Vehicle flipped.')
end)

RegisterNetEvent('cleanYourCar')
AddEventHandler('cleanYourCar', function()
    local me = GetPlayerChar(-1)
    if not IsCharInAnyCar(me) then return ShowText('~r~You are not in any vehicle!') end
    local car = GetCarCharIsUsing(me)
    SetVehicleDirtLevel(car, 0.0)
    WashVehicleTextures(car, 255)
    ShowText('~g~Vehicle cleaned.')
end)

RegisterNetEvent('kill')
AddEventHandler('kill', function()
    SetCharHealth(GetPlayerChar(-1), 0)
    ShowText('~y~You have committed suicide.')
end)

local godmodeOn = false
RegisterNetEvent('godmode')
AddEventHandler('godmode', function()
    godmodeOn = not godmodeOn
    SetCharInvincible(GetPlayerChar(-1), godmodeOn)
    ShowText(godmodeOn and '~g~Godmode ON.' or '~r~Godmode OFF.')
end)

RegisterNetEvent('createCarAtPlayerPos')
AddEventHandler('createCarAtPlayerPos', function(modelname)
    local model = GetHashKey(tostring(modelname))
    if not IsModelInCdimage(model) then
        return TriggerEvent('chatMessage', 'Server', { 255, 85, 85 }, '^1Unknown vehicle: ' .. tostring(modelname))
    end
    CreateThread(function()
        local me = GetPlayerChar(-1)
        local x, y, z = GetCharCoordinates(me)
        local h = GetCharHeading(me)
        RequestModel(model)
        local tries = 0
        while not HasModelLoaded(model) and tries < 200 do
            Wait(10)
            tries = tries + 1
        end
        if not HasModelLoaded(model) then
            return ShowText('~r~Failed to load vehicle model.')
        end
        local car = CreateCar(model, x + 2.5, y, z + 0.5, true)
        if car and car ~= 0 then
            SetCarHeading(car, h)
            SetCarOnGroundProperly(car)
            SetVehicleDirtLevel(car, 0.0)
            WashVehicleTextures(car, 255)
            WarpCharIntoCar(me, car)
            MarkCarAsNoLongerNeeded(car)
            ShowText('~g~Spawned ~y~' .. tostring(modelname))
        end
        MarkModelAsNoLongerNeeded(model)
    end)
end)

-- Keep backwards compatibility with FourM freeroam:action event
RegisterNetEvent('freeroam:action')
AddEventHandler('freeroam:action', function(action, a, b)
    if action == 'weapon' then TriggerEvent('giveWeapon', a, 50000)
    elseif action == 'armor' or action == 'armour' then TriggerEvent('giveArmour', 200)
    elseif action == 'kill' or action == 'suicide' then TriggerEvent('kill')
    elseif action == 'hudon' then TriggerEvent('hudOn')
    elseif action == 'hudoff' then TriggerEvent('hudOff')
    elseif action == 'vehicle' then TriggerEvent('createCarAtPlayerPos', a)
    elseif action == 'colour' then TriggerEvent('changeCarColor', a, b)
    elseif action == 'repair' or action == 'fix' then TriggerEvent('fixVehicle')
    elseif action == 'clean' or action == 'carwash' then TriggerEvent('cleanYourCar')
    elseif action == 'flip' then TriggerEvent('flipVehicle')
    end
end)
