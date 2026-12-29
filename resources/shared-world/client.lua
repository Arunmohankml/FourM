local pool={}
local subscribed=false
RegisterNetEvent('world:subscribed')
AddEventHandler('world:subscribed',function() subscribed=true end)
-- Only the selected simulator queries the local navigation mesh. The server
-- chooses the models, checks the location and assigns a stable network ID.
RegisterNetEvent('world:probe')
AddEventHandler('world:probe',function(ticket,kind,x,y,z)
    local ok,a,b,c,h
    if kind=='traffic' then
        ok,a,b,c,h=GetClosestCarNodeWithHeading(x+0.0,y+0.0,z+0.0)
    else
        ok,a,b,c=GetSafePositionForChar(x+0.0,y+0.0,z+0.0,true)
        h=0.0
    end
    if ok and a and b and c and h then TriggerServerEvent('world:node',ticket,a,b,c,h) end
end)
local exists={ped=DoesCharExist,traffic=DoesVehicleExist,prop=DoesObjectExist}
local remove={ped=DeleteChar,traffic=DeleteCar,prop=DeleteObject}
local function release(e)
    if e.ped and DoesCharExist(e.ped) then DeleteChar(e.ped) end
    if e.handle and exists[e.kind](e.handle) then remove[e.kind](e.handle) end
    if e.requested then
        MarkModelAsNoLongerNeeded(e.model)
        if e.kind=='traffic' then MarkModelAsNoLongerNeeded(e.driver) end
    end
    e.handle,e.ped,e.requested,e.applied=nil,nil,nil,nil
end
AddEventHandler('fourm:sessionEnding',function()
    subscribed=false
    for _,e in pairs(pool) do release(e) end
    pool={}
end)
RegisterNetEvent('world:out')
AddEventHandler('world:out',function(id)
    if pool[id] then release(pool[id]) pool[id]=nil end
end)
RegisterNetEvent('world:in')
AddEventHandler('world:in',function(id,kind,model,driver,x,y,z,h,speed,epoch,owner,ragdoll)
    if not exists[kind] then return end
    local e=pool[id] or {id=id,kind=kind,model=model,driver=driver}
    if e.epoch and epoch<e.epoch then return end
    e.x,e.y,e.z,e.h,e.speed=x+0.0,y+0.0,z+0.0,h+0.0,speed+0.0
    e.epoch,e.owner,e.time,e.ragdoll=epoch,owner,GetGameTimer(),ragdoll==true
    pool[id]=e
end)
RegisterNetEvent('world:motion')
AddEventHandler('world:motion',function(id,epoch,x,y,z,h,speed,ragdoll)
    local e=pool[id]
    if not e or e.owner or e.epoch~=epoch then return end
    e.x,e.y,e.z,e.h,e.speed=x+0.0,y+0.0,z+0.0,h+0.0,speed+0.0
    e.time,e.ragdoll=GetGameTimer(),ragdoll==true
end)
local function spawn(e,now)
    if now<(e.retry or 0) then return end
    if not e.requested then
        if not IsModelInCdimage(e.model) or
            (e.kind=='ped' and not IsThisModelAPed(e.model)) or
            (e.kind=='traffic' and (not IsThisModelACar(e.model) or not IsThisModelAPed(e.driver))) or
            (e.kind=='prop' and (IsThisModelAPed(e.model) or IsThisModelAVehicle(e.model))) then
            e.retry=now+10000
            return
        end
        RequestModel(e.model)
        if e.kind=='traffic' then RequestModel(e.driver) end
        e.requested=now
    end
    if now-e.requested>5000 then release(e) e.retry=now+3000 return end
    if not HasModelLoaded(e.model) or (e.kind=='traffic' and not HasModelLoaded(e.driver)) then return end
    if e.kind=='prop' then
        e.handle=CreateObject(e.model,e.x,e.y,e.z,true)
    elseif e.kind=='ped' then
        e.handle=CreateChar(4,e.model,e.x,e.y,e.z,true)
    else
        e.handle=CreateCar(e.model,e.x,e.y,e.z,true)
        if e.handle and DoesVehicleExist(e.handle) then
            if ChangeCarColour then ChangeCarColour(e.handle,(e.id*17)%128,(e.id*31+3)%128) end
            e.ped=CreateCharInsideCar(e.handle,4,e.driver,0)
        end
    end
    if not e.handle or not exists[e.kind](e.handle) or
        (e.kind=='traffic' and (not e.ped or not DoesCharExist(e.ped))) then
        release(e) e.retry=now+1000 return
    end
    if e.kind=='ped' and SetCharAsMissionChar then SetCharAsMissionChar(e.handle)
    elseif e.kind=='traffic' then
        if SetCarAsMissionCar then SetCarAsMissionCar(e.handle) end
        if SetCharAsMissionChar and e.ped then SetCharAsMissionChar(e.ped) end
    end
    MarkModelAsNoLongerNeeded(e.model)
    if e.kind=='traffic' then MarkModelAsNoLongerNeeded(e.driver) end
    e.requested=nil
end
local function update(id,e,now)
    if e.owner and e.applied==e.epoch and e.next and now<e.next then return end
    if e.handle and (not exists[e.kind](e.handle) or (e.ped and not DoesCharExist(e.ped))) then release(e) end
    if not e.handle then spawn(e,now) end
    local a=e.handle
    if not a then return end
    local car=e.kind=='traffic'
    if car and GetDriverOfCar then
        local drv=GetDriverOfCar(a)
        if drv and drv~=0 and drv~=e.ped then
            if e.owner then TriggerServerEvent('world:hijacked',id,e.epoch) end
            return
        end
    end
    if e.applied~=e.epoch then
        e.applied=e.epoch
        e.report=nil
        e.next=nil
        if e.kind=='prop' then
            SetObjectCoordinates(a,e.x,e.y,e.z)
            SetObjectHeading(a,e.h)
            FreezeObjectPosition(a,true)
            return
        end
        local ped=e.ped or a
        SetCharInvincible(ped,false)
        SetBlockingOfNonTemporaryEvents(ped, car)
        ClearCharTasks(ped)
        if car then
            SetCarCoordinatesNoOffset(a,e.x,e.y,e.z)
            SetCarHeading(a,e.h)
            if e.owner then TaskCarDriveWander(ped,a,10.0,0) end
        else
            SetCharCoordinatesNoOffset(a,e.x,e.y,e.z)
            SetCharHeading(a,e.h)
            if e.owner then TaskWanderStandard(a) end
        end
    end
    if e.kind=='prop' then return end
    local x,y,z=(car and GetCarCoordinates or GetCharCoordinates)(a)
    local h=(car and GetCarHeading or GetCharHeading)(a)
    if not (x and y and z and h) then return end
    if e.owner then
        if now>=(e.next or 0) then
            e.next=now+125
            local speed=(car and GetCarSpeed or GetCharSpeed)(a)
            if speed then
                local ragdoll=not car and IsPedRagdoll(a) or false
                local previous=e.report
                -- Keep the simulation lease alive while parked. Compare with
                -- the last transmitted pose so small movements accumulate.
                if not previous or now-previous.time>=1000 or
                    (x-previous.x)^2+(y-previous.y)^2+(z-previous.z)^2>=0.03^2 or
                    math.abs((h-previous.h+180)%360-180)>=0.5 or
                    math.abs(speed-previous.speed)>=0.05 or
                    (speed==0)~=(previous.speed==0) or ragdoll~=previous.ragdoll then
                    TriggerServerEvent('world:pose',id,e.epoch,x,y,z,h,speed,ragdoll)
                    e.report={x=x,y=y,z=z,h=h,speed=speed,ragdoll=ragdoll,time=now}
                end
            end
        end
        return
    end
    if not car and e.ragdoll then
        if now>=(e.nextRag or 0) then
            if not IsPedRagdoll(a) then SwitchPedToRagdoll(a,100,750,0,true,true,false) end
            local dx,dy,dz=e.x-x,e.y-y,e.z-z
            local d=math.sqrt(dx*dx+dy*dy+dz*dz)
            if d>5 then SetCharCoordinatesNoOffset(a,e.x,e.y,e.z)
            elseif d>.3 then
                local gain=math.min(3.0,3.0/d)
                SetCharVelocity(a,dx*gain,dy*gain,dz*gain)
            end
            e.nextRag=now+100
        end
        return
    elseif e.nextRag then
        SwitchPedToAnimated(a,true)
        e.nextRag=nil
    elseif not car and IsPedRagdoll(a) then
        return
    end
    local age=math.max(0,now-e.time)
    local s=age<450 and e.speed or 0.0
    local angle=math.rad(e.h)
    local dx,dy=-math.sin(angle),math.cos(angle)
    local lead=s*math.min(age,150)*.001
    local tx,ty=e.x+dx*lead,e.y+dy*lead
    local ex,ey=tx-x,ty-y
    local large=ex*ex+ey*ey+(e.z-z)^2>16
    local dt=math.min(100,math.max(1,now-(e.updated or (now-33))))
    e.updated=now
    local blend=1-math.exp(-dt*.011)
    local heading=h+((e.h-h+540.0)%360.0-180.0)*blend
    if car then
        if large then SetCarCoordinatesNoOffset(a,tx,ty,e.z)
        else
            local side=dy*ex-dx*ey
            if math.abs(side)>.15 then SetCarCoordinatesNoOffset(a,x+dy*side*blend,y-dx*side*blend,z) end
        end
        SetCarHeading(a,heading)
        SetCarForwardSpeed(a,s+math.max(-2.0,math.min(2.0,(dx*ex+dy*ey)*2.0)))
    else
        if large then SetCharCoordinatesNoOffset(a,tx,ty,e.z) end
        if s>.2 and now>=(e.walk or 0) then
            TaskGoStraightToCoord(a,tx+dx*2.0,ty+dy*2.0,e.z,s>2 and 3 or 2,500)
            e.walk=now+350
        end
        SetCharHeading(a,heading)
        SetCharVelocity(a,dx*s+ex*1.8,dy*s+ey*1.8,(e.z-z)*1.8)
    end
end
CreateThread(function()
    local nextSubscribe=0
    while true do
        local now=GetGameTimer()
        if not subscribed and now>=nextSubscribe then
            TriggerServerEvent('world:ready',2)
            nextSubscribe=now+2000
        end
        for id,e in pairs(pool) do update(id,e,now) end
        Wait(25)
    end
end)
