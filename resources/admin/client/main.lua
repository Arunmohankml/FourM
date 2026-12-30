local optiTimerCar = 1000;

local admin = 0
local function refreshAdminPlayers()
    local users = GetPlayers()
    for k in pairs(config.playersList) do
        config.playersList[k] = nil
    end
    for _, i in ipairs(users) do
        table.insert(config.playersList, {name = GetPlayerName(i), serverID = GetPlayerServerId(i), targetIndex = i})
    end
end
local function toggleAdminMenu()
    if admin ~= 1 then
        TriggerServerEvent('trainer:requestAccess')
        return
    end
    Menu.isOpen = not Menu.isOpen
    if Menu.isOpen then
        refreshAdminPlayers()
        PlaySoundFrontend(-1, "FRONTEND_MENU_TOGGLE_ON")
    else
        SetPlayerControl(GetPlayerId(), true)
        PlaySoundFrontend(-1, "FRONTEND_MENU_TOGGLE_OFF")
    end
end
RegisterNetEvent('updAdmin')
AddEventHandler('updAdmin', function(padmin)
    admin = tonumber(padmin) or 0
end)
RegisterNetEvent('admin:toggleMenu')
AddEventHandler('admin:toggleMenu', function()
    toggleAdminMenu()
end)
AddEventHandler('playerSpawned', function()
    TriggerServerEvent('trainer:requestAccess')
end)
Citizen.CreateThread(function()
    local attempts = 0
    while admin ~= 1 and attempts < 20 do
        TriggerServerEvent('trainer:requestAccess')
        attempts = attempts + 1
        Citizen.Wait(1500)
    end
end)

Citizen.CreateThread(function()

    while true do
        Citizen.Wait((admin == 1) and 0 or 150)
        if(admin == 1) then
            config.localPlayer = GetPlayerChar(-1);
            config.player.getActualCar = GetCarCharIsUsing(config.localPlayer);
    
            -- Open / close the menu (F12 = DIK 88):
            if IsGameKeyboardKeyJustPressed(88) or IsButtonJustPressed(0, 13) then
                toggleAdminMenu()
            end
    
            if Menu.isOpen then --> load features.
                Menu.Update();
                MainMenu();
                CarsMenu();
            end
    
            if (config.player.isNeverWantedOn) then --> Disable cops when needed. 
                disableCops();
            end
    
            if (config.player.isNoClipOn) then --> Action when no clip is enabled or disabled.
                NoClip(); --> Enable noclip mode.
                showHUD(false); --> Disable hud.
            else
                showHUD(true);  --> Enable hud.
            end
    
            SetCharInvincible(config.localPlayer, config.player.isGodMode); --> Set the player into godmode.
        end
    end
end)

--> Loop for cars option : 
Citizen.CreateThread(function()
    while true do
        optiTimerCar = 1000;

        config.localPlayer = GetPlayerChar(-1);
        config.player.getActualCar = GetCarCharIsUsing(config.localPlayer);

        if (IsCharInAnyCar(config.localPlayer)) then
            optiTimerCar = (config.vehicle.isGodMode or config.vehicle.isBoostOn) and 0 or 150;

            if (config.vehicle.isGodMode) then
                SetCarCanBeVisiblyDamaged(config.player.getActualCar, false);
                SetCarCanBeDamaged(config.player.getActualCar, false);
            end
        
            if (config.vehicle.isBoostOn) then  --> If boost mode is enanled then we allow action to make a boost using car.
                if IsGameKeyboardKeyJustPressed(18) or IsButtonJustPressed(0, 18) then --> E / Klaxon
                    boostCar(config.player.getActualCar);
                end
            end
        end
        Citizen.Wait(optiTimerCar)
    end
end)

Draw3dText = function(x, y, z, text, radius)
	if(IsPlayerNearCoords(x, y, z, 50)) then
		local px,py,pz = GetCharCoordinates(GetPlayerChar(GetPlayerId()))
		local dist = GetDistanceBetweenCoords3d(x, y, z, px, py, pz)
		local model = GetHashKey("cj_can_drink_1")
		if(not DoesObjectExist(tempobj)) then
			RequestModel(model)
			while not HasModelLoaded(model) do
				Wait(0)
			end
			tempobj = CreateObject(model, x, y, z, 1)
			SetObjectVisible(tempobj, false)
		end
		if(dist < radius) then
			SetObjectCoordinates(tempobj, x, y, z)
			if(IsObjectOnScreen(tempobj)) then
				local bv,cx,cy = GetViewportPositionOfCoord(x, y, z, GetGameViewportId())
				local sx,sy = GetScreenResolution()
				if(cx>0 and cx<sx) then
					cx = cx/sx
				else
					cx = 0
				end
				if(cy>0 and cy<sy) then
					cy = cy/sy
				else
					cy = 0
				end
				if(cx>0 and cy>0) then
					local mult = radius - dist
					SetTextScale(0.1500000/radius*mult, 0.3000000/radius*mult)
					SetTextDropshadow(0, 0, 0, 0, 0)
					SetTextEdge(1, 0, 0, 0, 255)
					SetTextWrap(0.0, cx)
					SetTextCentre(1)
					DisplayTextWithLiteralString(cx, cy, "STRING", "" .. text)
				end
			end
		end
	end
end

Draw3dMark = function(txt, x, y, z, radius)
	if(IsPlayerNearCoords(x, y, z, 30)) then
		local px,py,pz = GetCharCoordinates(GetPlayerChar(GetPlayerId()))
		local dist = GetDistanceBetweenCoords3d(x, y, z, px, py, pz)
		local model = GetHashKey("cj_can_drink_1")
		if(not DoesObjectExist(tempobj)) then
			RequestModel(model)
			while not HasModelLoaded(model) do
				Wait(0)
			end
			tempobj = CreateObject(model, x, y, z, 1)
			SetObjectVisible(tempobj, false)
		end
		if(dist < radius) then
			SetObjectCoordinates(tempobj, x, y, z)
			if(IsObjectOnScreen(tempobj)) then
				local bv,cx,cy = GetViewportPositionOfCoord(x, y, z, GetGameViewportId())
				local sx,sy = GetScreenResolution()
				if(cx>0 and cx<sx) then
					cx = cx/sx
				else
					cx = 0
				end
				if(cy>0 and cy<sy) then
					cy = cy/sy
				else
					cy = 0
				end
				if(cx>0 and cy>0) then
					RequestStreamedTxd("interface")
					while not HasStreamedTxdLoaded("interface") do
						Citizen.Wait(0)
					end
					mark = GetTextureFromStreamedTxd("interface", txt)
					local mult = radius - dist
					DrawSprite(mark, cx, cy, 0.025+0.015/radius*mult, 0.05+0.015/radius*mult, 0.0, 255, 255, 255, 255)
				end
			end
		end
	end
end
function IsPlayerNearCoords(x, y, z, radius)
    local pos = table.pack(GetCharCoordinates(GetPlayerChar(-1), _f, _f, _f))
    local dist = GetDistanceBetweenCoords3d(x, y, z, pos[1], pos[2], pos[3], _f)

    if(dist < radius) then return true
    else return false
    end
end

function ShowText(text, timeout)
    if(timeout == nil) then PrintStringWithLiteralStringNow("STRING", text, 2000, 1)
    else PrintStringWithLiteralStringNow("STRING", text, timeout, 1)
    end
end
