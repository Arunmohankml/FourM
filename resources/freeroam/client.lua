-- Client-side freeroam helper thread
CreateThread(function()
    Print("FourM Freeroam client script initialized")
end)

RegisterNetEvent("freeroam:action")
AddEventHandler("freeroam:action",function(action,a,b)
    local ped=GetPlayerChar(-1)
    if action=="weapon" then GiveWeaponToChar(ped,a,50000,false)
    elseif action=="armor" or action=="armour" then AddArmourToChar(ped,200)
    elseif action=="kill" or action=="suicide" then SetCharHealth(ped,0)
    elseif action=="hudon" or action=="hudoff" then
        local enabled=action=="hudon"
        DisplayHud(enabled)
        DisplayRadar(enabled)
    elseif action=="vehicle" then
        local model=GetHashKey(a)
        if not IsModelInCdimage(model) or not IsThisModelAVehicle(model) then return Notify("Unknown vehicle.") end
        local x,y,z=GetCharCoordinates(ped)
        local car=exports.fix:SpawnCar(model,x+3,y,z,GetCharHeading(ped))
        if car and DoesVehicleExist(car) then WarpCharIntoCar(ped,car) end
    else
        if not IsCharInAnyCar(ped) then return Notify("Enter a vehicle first.") end
        local car=GetCarCharIsUsing(ped)
        if action=="colour" then ChangeCarColour(car,a,b)
        elseif action=="repair" or action=="fix" then FixCar(car)
        elseif action=="clean" or action=="carwash" then
            SetVehicleDirtLevel(car,0.0)
            WashVehicleTextures(car,255)
        elseif action=="flip" then
            local heading=GetCarHeading(car)
            local x,y,z=GetCarCoordinates(car)
            SetCarCoordinates(car,x,y,z)
            SetCarHeading(car,heading)
        end
    end
end)
