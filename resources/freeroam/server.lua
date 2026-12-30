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

local function teleport(src,args)
    if src == 0 then return end
    local x,y,z=tonumber(args[1]),tonumber(args[2]),tonumber(args[3])
    if x and y and z then return SetPlayerPosition(src,x,y,z) end
    local target=table.concat(args," "):lower()
    for _,id in ipairs(GetPlayers()) do
        if id~=src and (tonumber(target)==id or GetPlayerName(id):lower()==target) then
            x,y,z=GetPlayerPosition(id)
            if x then SetPlayerPosition(src,x+1,y,z) end
            return
        end
    end
    TriggerClientEvent("fourm:notify",src,"Use a player ID, player name, or three coordinates.")
end
RegisterCommand("tp",teleport)
RegisterCommand("goto",teleport)

RegisterCommand("heal", function(source, args)
    if source == 0 then return end
    SetPlayerHealth(source, 200.0)
    TriggerClientEvent("fourm:notify", source, "Health restored to 200")
end)

local weapons = {}
weapons["baseballbat"] = 1
weapons["poolcue"] = 2
weapons["knife"] = 3
weapons["grenade"] = 4
weapons["molotov"] = 5
weapons["pistol"] = 7
weapons["deagle"] = 9
weapons["deserteagle"] = 9
weapons["shotgun"] = 10
weapons["baretta"] = 11
weapons["microuzi"] = 12
weapons["uzi"] = 12
weapons["mp5"] = 13
weapons["ak47"] = 14
weapons["m4"] = 15
weapons["sniper"] = 16
weapons["m40a1"] = 17
weapons["rpg"] = 18
weapons["rocketlauncher"] = 18


local function notice(src,text)
    TriggerClientEvent("fourm:notify",src,text)
end
local function freeroamAction(src,action,...)
    TriggerClientEvent("freeroam:action",src,action,...)
end
for _,command in ipairs({"clean","carwash","flip","repair","fix","hudon","hudoff","armor","armour","kill","suicide"}) do
    RegisterCommand(command,function(src)
        if src > 0 then freeroamAction(src,command) end
    end)
end
RegisterCommand("givewep",function(src,args)
    local id=weapons[string.lower(args[1] or "")]
    if id then freeroamAction(src,"weapon",id) else notice(src,"Unknown weapon name.") end
end)
RegisterCommand("vehcol",function(src,args)
    local a,b=tonumber(args[1]),tonumber(args[2])
    if not a or not b or a%1~=0 or b%1~=0 or a<0 or b<0 or a>255 or b>255 then
        return notice(src,"Usage: /vehcol <colour ID> <colour ID>")
    end
    freeroamAction(src,"colour",a,b)
end)
RegisterCommand("veh",function(src,args)
    local name=args[1]
    if not name or #name>30 or not name:match("^%w+$") then return notice(src,"Usage: /veh <model name>") end
    freeroamAction(src,"vehicle",name)
end)
RegisterCommand("commands",function(src)
    notice(src,"/car /veh /vehcol /flip /fix /repair /clean /carwash /heal /armour /givewep /kill /suicide /tp /goto /hudon /hudoff")
end)

RegisterCommand("moddedvehicles",function(src)
    notice(src,"Admiral, Ambulance, Annihilator, SuperGT, Faction, Infernus, Maverick, nstockade, Police, Police2, polpatriot, Sultan, Taxi, Turismo")
end)
