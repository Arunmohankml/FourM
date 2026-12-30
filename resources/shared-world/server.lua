-- Trusted server scripts register entities. Clients report only the pose of
-- a leased AI. Keep a small pool because this resource uses reliable events.
local entities, ready, nextId, count, tick = {}, {}, 0, 0, 0
FourMWorld = {}
local VEHICLES={0xC703DB5F,0x4B5C5320,0x506434F6,0xCFCFEB3B,0x8FB66F9B,0x50732C82,0xD7278283,0xEB70965F,0x69F06B57,0x705A3E41,0x480DAF95,0x79FBB0C5}
local PEDS={0xDA0E92D1,0x976C0D95,0xCA5194CB,0x110C2243,0x57D62FD6,0x1B0DCC86,0x6892A334,0xA7ABA2BA,0x3F688D84,0xD4F6DA2A,0x15556BF3,0x5B404032}
local DRIVERS={0xDA0E92D1,0x976C0D95,0x3F688D84,0x15556BF3,0x1B0DCC86,0x0085DCEE}
local function valid(n) return type(n)=='number' and math.abs(n)<20000 end
function FourMWorld.create(kind, model, x,y,z,h, driver)
    assert(kind=='ped' or kind=='traffic' or kind=='prop')
    assert(valid(x) and valid(y) and valid(z) and valid(h))
    assert(math.tointeger(model) and (kind~='traffic' or math.tointeger(driver)))
    if count>=40 then return nil end
    nextId, count = nextId+1, count+1
    entities[nextId]={kind=kind,model=model,driver=driver or 0,x=x,y=y,z=z,h=h,
        speed=0,owner=0,epoch=0,seen={},revision=1,last=tick}
    return nextId
end
function FourMWorld.remove(id)
    local e=entities[id]
    if not e then return end
    if RemoveWorldEntity then RemoveWorldEntity(e.kind, id) end
    for p in pairs(e.seen) do TriggerClientEvent('world:out',p,id) end
    entities[id],count=nil,count-1
end
function FourMWorld.move(id,x,y,z,h)
    local e=assert(entities[id])
    assert(valid(x) and valid(y) and valid(z) and valid(h))
    e.x,e.y,e.z,e.h,e.speed=x,y,z,h,0
    e.revision,e.epoch,e.last=e.revision+1,e.epoch+1,tick
end
RegisterNetEvent('world:ready')
AddEventHandler('world:ready',function(version)
    ready[source]=version==2 and 2 or 1
    TriggerClientEvent('world:subscribed',source)
end)
AddEventHandler('playerDropped',function()
    ready[source]=nil
    for _,e in pairs(entities) do e.seen[source]=nil end
end)
RegisterNetEvent('world:pose')
AddEventHandler('world:pose',function(id,epoch,x,y,z,h,speed,ragdoll,vx,vy,vz,pitch,roll,hp,flags)
    local e=entities[id]
    if not e or e.owner~=source or source==0 or e.epoch~=epoch or e.last==tick then return end
    local limit=e.kind=='ped' and 9 or 55
    if not (valid(x) and valid(y) and valid(z) and valid(h) and valid(speed)) or speed<0 or speed>limit then return end
    local reach=2+limit*.125*math.max(1,tick-e.last)
    if (x-e.x)^2+(y-e.y)^2+(z-e.z)^2>reach^2 then return end
    e.last=tick
    ragdoll=e.kind=='ped' and ragdoll==true
    local hasExtra=(vx~=nil or vy~=nil or vz~=nil or pitch~=nil or roll~=nil or hp~=nil or flags~=nil)
    vx=type(vx)=='number' and vx or 0
    vy=type(vy)=='number' and vy or 0
    vz=type(vz)=='number' and vz or 0
    pitch=type(pitch)=='number' and pitch or 0
    roll=type(roll)=='number' and roll or 0
    hp=type(hp)=='number' and hp or (e.kind=='ped' and 100 or 1000)
    flags=type(flags)=='number' and flags or 0
    if e.x~=x or e.y~=y or e.z~=z or e.h~=h or e.speed~=speed or (e.ragdoll or false)~=ragdoll or
        (hasExtra and ((e.vx or 0)~=vx or (e.vy or 0)~=vy or (e.vz or 0)~=vz or
        (e.hp or 0)~=hp or (e.flags or 0)~=flags)) then
        e.ragdoll=ragdoll
        e.x,e.y,e.z,e.h,e.speed=x,y,z,h,speed
        e.hasExtra=hasExtra or e.hasExtra
        e.vx,e.vy,e.vz,e.pitch,e.roll,e.hp,e.flags=vx,vy,vz,pitch,roll,hp,flags
        e.revision=e.revision+1
        if e.kind=='ped' and SyncWorldPedState then
            SyncWorldPedState(id, e.owner, e.model, x, y, z, h, vx, vy, vz, speed, flags, e.epoch, ragdoll, hp)
        elseif e.kind=='traffic' and SyncWorldTrafficState then
            SyncWorldTrafficState(id, e.owner, e.model, x, y, z, h, pitch, roll, vx, vy, vz, hp, flags, e.epoch)
        end
    end
end)
-- Bound ambient traffic to two pedestrians and one car per populated area.
-- Never replace explicitly registered mission entities.
local ticket,probes=0,{}
RegisterNetEvent('world:node')
AddEventHandler('world:node',function(serial,x,y,z,h)
    local q=probes[source]
    if not q or q.serial~=serial or tick>q.deadline or not ready[source] then return end
    probes[source]=nil
    if not(valid(x) and valid(y) and valid(z) and valid(h)) then return end
    if (x-q.x)^2+(y-q.y)^2+(z-q.z)^2>24^2 then return end
    for p in pairs(ready) do
        local a,b,c=GetPlayerPosition(p)
        if a and (a-x)^2+(b-y)^2+(c-z)^2<20^2 then return end
    end
    for _,e in pairs(entities) do
        if (x-e.x)^2+(y-e.y)^2+(z-e.z)^2<10^2 then return end
    end
    local car=q.kind=='traffic'
    local model=car and VEHICLES[(ticket%#VEHICLES)+1] or PEDS[(ticket%#PEDS)+1]
    local drv=car and DRIVERS[((ticket+3)%#DRIVERS)+1] or 0
    local id=FourMWorld.create(q.kind,model,x,y,z,h,drv)
    if id then entities[id].ambient=tick end
end)
RegisterNetEvent('world:hijacked')
AddEventHandler('world:hijacked',function(id,epoch)
    local e=entities[id]
    if e and e.ambient and e.kind=='traffic' and e.owner==source and e.epoch==epoch then
        FourMWorld.remove(id)
    end
end)
AddEventHandler('playerDropped',function() probes[source]=nil end)
local lastProbePlayer=0
local function populate(players)
    for id,e in pairs(entities) do
        if e.ambient then
            if next(e.seen) then e.ambient=tick
            elseif tick-e.ambient>40 then FourMWorld.remove(id) end
        end
    end
    if count>=40 then return end
    local candidates={}
    for p in pairs(players) do candidates[#candidates+1]=p end
    table.sort(candidates)
    local start=1
    for i,p in ipairs(candidates) do
        if p>lastProbePlayer then start=i break end
    end
    for i=0,#candidates-1 do
        local p=candidates[(start+i-1)%#candidates+1]
        local pos=players[p]
        local x,y,z=pos[1],pos[2],pos[3]
        if x*x+y*y+z*z>1 then
            local cars,peds=0,0
            for _,e in pairs(entities) do
                if e.ambient and (x-e.x)^2+(y-e.y)^2+(z-e.z)^2<120^2 then
                    if e.kind=='traffic' then cars=cars+1 else peds=peds+1 end
                end
            end
            if cars<1 or peds<6 or cars<4 then
                ticket=ticket+1
                local dir=ticket*2.39996323
                local wantKind=(cars<1) and 'traffic' or ((peds<6) and 'ped' or 'traffic')
                local dist=(wantKind=='traffic') and 52 or 42
                local q={serial=ticket,kind=wantKind,deadline=tick+7,
                         x=x+dist*math.cos(dir),y=y+dist*math.sin(dir),z=z}
                probes[p]=q
                lastProbePlayer=p
                TriggerClientEvent('world:probe',p,ticket,q.kind,q.x,q.y,q.z)
                return
            end
        end
    end
end
local function stream()
    tick=tick+1
    local players={}
    for p in pairs(ready) do
        local x,y,z=GetPlayerPosition(p)
        if x then players[p]={x,y,z} end
    end
    for id,e in pairs(entities) do
        local viewers,best,distance={},0,math.huge
        if e.owner~=0 and tick-e.last>32 then
            e.skip,e.untilTick=e.owner,tick+20
        end
        for p,v in pairs(players) do
            local d=(v[1]-e.x)^2+(v[2]-e.y)^2+(v[3]-e.z)^2
            if d<(e.seen[p] and 200 or 165)^2 then
                viewers[p]=true
                if e.kind~='prop' and not (e.skip==p and tick<e.untilTick) then
                    if e.owner==p then d=d*.5 end
                    if d<distance or (d==distance and p<best) then best,distance=p,d end
                end
            end
        end
        if best~=e.owner then
            e.owner,e.epoch,e.last,e.revision=best,e.epoch+1,tick,e.revision+1
        end
        for p in pairs(e.seen) do
            if not viewers[p] then TriggerClientEvent('world:out',p,id) e.seen[p]=nil end
        end
        for p in pairs(viewers) do
            if e.seen[p]~=e.revision then
                if p~=e.owner or e.sentEpoch~=e.epoch or not e.seen[p] then
                    if ready[p]==2 and e.seen[p] and e.sentEpoch==e.epoch then
                        if not (IsPlayerReplication and IsPlayerReplication(p)) then
                            if e.hasExtra then
                                TriggerClientEvent('world:motion',p,id,e.epoch,e.x,e.y,e.z,e.h,e.speed,e.ragdoll or false,
                                    e.vx or 0,e.vy or 0,e.vz or 0,e.pitch or 0,e.roll or 0,e.hp or -1,e.flags or 0)
                            else
                                TriggerClientEvent('world:motion',p,id,e.epoch,e.x,e.y,e.z,e.h,e.speed,e.ragdoll or false)
                            end
                        end
                    else
                        if e.hasExtra then
                            TriggerClientEvent('world:in',p,id,e.kind,e.model,e.driver,e.x,e.y,e.z,e.h,
                                e.speed,e.epoch,p==e.owner,e.ragdoll or false,
                                e.vx or 0,e.vy or 0,e.vz or 0,e.pitch or 0,e.roll or 0,e.hp or -1,e.flags or 0)
                        else
                            TriggerClientEvent('world:in',p,id,e.kind,e.model,e.driver,e.x,e.y,e.z,e.h,
                                e.speed,e.epoch,p==e.owner,e.ragdoll or false)
                        end
                    end
                end
                e.seen[p]=e.revision
            end
        end
        e.sentEpoch=e.epoch
    end
    if tick%10==0 then populate(players) end
    SetTimeout(50,stream)
end
SetTimeout(50,stream)
