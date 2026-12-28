import fs from 'node:fs';
import path from 'node:path';
import {createHash,randomUUID} from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {repairInventory} from './repair-vkrp-nui.mjs';

const root=fileURLToPath(new URL('../',import.meta.url));
process.chdir(root);
const stage='builds/sync-update-'+randomUUID();
const entries=[];
const sha=data=>createHash('sha256').update(data).digest('hex');
function add(target,data,group='vkrp'){
    const original=fs.existsSync(target)?sha(fs.readFileSync(target)):null;
    if(original===sha(data)) return;
    const payload='payload/'+target;
    fs.mkdirSync(path.dirname(stage+'/'+payload),{recursive:true});
    fs.writeFileSync(stage+'/'+payload,data);
    entries.push({target,payload,original,hash:sha(data),group});
}
const vkrp='dist/FourM-VKRP-Server/resources/';
function repair(name,edits){
    const target=vkrp+name;
    const raw=fs.readFileSync(target,'utf8');
    let s=raw.replace(/\r\n/g,'\n');
    for(const [pattern,change] of edits) {
        const next=s.replace(pattern,change);
        if(next===s) throw Error('Missing pattern in '+target+' '+pattern);
        s=next;
    }
    add(target,raw.includes('\r\n')?s.replace(/\n/g,'\r\n'):s);
}
const dll=fs.readFileSync('builds/x86/client/game-integration/Release/FourMClient.dll');
const server=fs.readFileSync('builds/x64/server/Release/FourMServer.exe');
const symbols='builds/x64/server/Release/FourMServer.pdb';
if(fs.existsSync(symbols)) add('dist/FourM-VKRP-Server/FourMServer.pdb',fs.readFileSync(symbols));
for(const folder of ['FourM-Launcher','FourM-Client']) add('dist/'+folder+'/FourMClient.dll',dll,'client');
for(const folder of ['FourM-Launcher','FourM-Server','FourM-VKRP-Server']){
    const group=folder==='FourM-VKRP-Server'?'vkrp':'core';
    add('dist/'+folder+'/FourMServer.exe',server,group);
    if(folder==='FourM-Launcher') continue;
    for(const file of ['fxmanifest.lua','server.lua','client.lua'])
        add('dist/'+folder+'/resources/shared-world/'+file,fs.readFileSync('resources/shared-world/'+file),group);
}
const cfg='dist/FourM-Server/server.cfg';
const config=fs.readFileSync(cfg,'utf8');
if(!/^ensure shared-world\s*$/m.test(config)) add(cfg,config.trimEnd()+'\r\nensure shared-world\r\n','core');
const yaml='dist/FourM-VKRP-Server/citmp-server.yml';
const original=fs.readFileSync(yaml,'utf8');
if(!/^\s*-\s*shared-world\s*$/m.test(original)){
    const seen=new Set();
    const updated=original.replace(/^([ \t]+-[ \t]+(cleanup|fix))[ \t]*\r?\n/gm,(line,_,key)=>{
        if(seen.has(key)) return '';
        seen.add(key);
        return line;
    }).replace(/^([ \t]+- phone[ \t]*)(\r?\n)/m,'$1$2    - shared-world$2');
    if(!updated.includes('- shared-world')) throw Error('Missing VKRP autostart section');
    add(yaml,updated);
}
const inv=vkrp+'inventory/html/index.html';
add(inv,repairInventory(fs.readFileSync(inv,'utf8')));
const chat='[system]/chat/html/chat.js';
if(!fs.readFileSync(vkrp+chat,'utf8').includes('Keep chat open')){
    repair(chat,[
        [/    window\.addEventListener\('click', function \(event\) \{[\s\S]*?\n    \}\);\n    function startHideChat/, 
            "    // Keep chat open on background clicks. Enter submits and Escape cancels.\n    window.addEventListener('click', function () {\n        if (inputShown) $('#chatInput')[0].doFocus();\n    });\n    function startHideChat"],
        [/handleResult = function \(elem, wasEnter\) \{\n(?!        if \(!inputShown)/, 'handleResult = function (elem, wasEnter) {\n        if (!inputShown) return;\n']
    ]);
}
if(!fs.readFileSync(vkrp+'rp/util.lua','utf8').includes('nearbyPosition')){
    repair('rp/util.lua',[
        [/IsPlayerNearCoords = function\(x, y, z, radius, id\)[\s\S]*?\nend\n/, [
            'local nearbyAt,nearX,nearY,nearZ',
            'local function nearbyPosition(id)',
            '    if id and id ~= -1 and id ~= GetPlayerId() then return GetCharCoordinates(GetPlayerChar(id)) end',
            '    local now=GetGameTimer()',
            '    if nearbyAt~=now then',
            '        nearX,nearY,nearZ=GetCharCoordinates(GetPlayerChar(-1))',
            '        nearbyAt=now',
            '    end',
            '    return nearX,nearY,nearZ',
            'end',
            'IsPlayerNearCoords = function(x,y,z,radius,id)',
            '    local a,b,c=nearbyPosition(id)',
            '    if not (a and b and c and x and y and z and radius) or radius<=0 then return false end',
            '    local dx,dy,dz=a-x,b-y,c-z',
            '    return dx*dx+dy*dy+dz*dz < radius*radius',
            'end',''].join('\n')],
        [/DrawTextAtCoord = function\(x, y, z, text, radius\)\n\s*local px,py,pz = GetCharCoordinates\(GetPlayerChar\(-1\)\)\n\s*local dist = GetDistanceBetweenCoords3d\(x, y, z, px, py, pz\)/,
            'DrawTextAtCoord = function(x, y, z, text, radius)\n    if not IsPlayerNearCoords(x,y,z,radius) then return end\n    local px,py,pz = nearbyPosition()\n    local dist = GetDistanceBetweenCoords3d(x,y,z,px,py,pz)']
    ]);
    repair('rp/house.lua',[[/Wait\(0\)\n(\s*for i=1,#doors,1 do)/,'Wait(500)\n$1']]);
    repair('rp/gas.lua',[[/Wait\(0\)\n(\s*if isRefueling then)/,'Wait(isRefueling and 0 or 100)\n$1']]);
    repair('rp/biz.lua',[[/^([ \t]*)(DrawTextAtCoord\(bizinfo\[i\].*)$/m,
        '$1if IsPlayerNearCoords(bizinfo[i][2][1],bizinfo[i][2][2],bizinfo[i][2][3],20) then\n$1    $2\n$1end']]);
    repair('admin/client/main.lua',[
        [/Citizen\.Wait\(0\)\n(\s*if\(GetPlayerName)/,'Citizen.Wait(500)\n$1'],
        [/Citizen\.Wait\(0\)\n(\s*if\(admin == 1 or helper == 1\))/, 'Citizen.Wait((admin == 1 or helper == 1) and 0 or 150)\n$1'],
        ['optiTimerCar = 0;', 'optiTimerCar = (config.vehicle.isGodMode or config.vehicle.isBoostOn) and 0 or 150;']
    ]);
}
if (fs.readFileSync(vkrp+'rp/carshop.lua','utf8').includes('SetNuiFocus(true, true)')) {
    repair('rp/carshop.lua',[
        [/^[ \t]*SetNuiFocus\(true, true\)\n(?=\s*OpenCarShop\(\))/m,''],
        [/^[ \t]*SetNuiFocus\(false, false\)[ \t]*\n/gm,''],
        ['    DeleteCar(carinshowroom)\n\tSetCharCoordinates(GetPlayerChar(-1), carshopcoords[ci]', '    if carinshowroom and DoesVehicleExist(carinshowroom) then DeleteCar(carinshowroom) end\n\tSetCharCoordinates(GetPlayerChar(-1), carshopcoords[ci]']
    ]);
}
if(!fs.readFileSync(vkrp+'rp/subway.lua','utf8').includes('local drivingTrain = false')) {
    repair('rp/subway.lua',[
        [/while true do\n\t\tWait\(0\)\n\t\tif\(not IsCarDead\(train\)\) then\n\t\t\tif\(IsCharInCar\(GetPlayerChar\(-1\), train\)\) then/,
            'local drivingTrain = false\n\twhile true do\n\t\tWait(drivingTrain and 0 or 150)\n\t\tif train and DoesVehicleExist(train) and not IsCarDead(train) and IsCharInCar(GetPlayerChar(-1),train) then\n\t\t\tdrivingTrain = true'],
        [/\t\t\telse\n\t\t\t\tSetCamActive\(traincam, false\)[\s\S]*?\n\t\telse\n\t\t\tSetCamActive\(traincam, false\)/,
            '\t\telseif drivingTrain then\n\t\t\tdrivingTrain = false\n\t\t\tSetCamActive(traincam, false)']
    ]);
}
fs.mkdirSync(stage,{recursive:true});
fs.writeFileSync(stage+'/manifest.json',JSON.stringify(entries,null,2));
fs.copyFileSync('scripts/apply-sync-update.ps1',stage+'/apply.ps1');
console.log(stage);
