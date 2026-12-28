import {spawn} from 'node:child_process';
import {createSocket} from 'node:dgram';
import {resolve} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
import * as fs from 'node:fs';
import assert from 'node:assert/strict';
const dir=fs.mkdtempSync(resolve('builds/clock-')),port=48000+process.pid%5000;
fs.mkdirSync(dir+'/resources/clock',{recursive:true});
fs.writeFileSync(dir+'/server.cfg','sv_bindip 127.0.0.1\nsv_port '+port+'\nsv_time 23 59\nsv_clock_millis_per_minute 100\nensure clock\n');
fs.writeFileSync(dir+'/resources/clock/fxmanifest.lua',"fx_version 'fourm-v1'\nserver_script 'server.lua'\n");
fs.writeFileSync(dir+'/resources/clock/server.lua',"SetTimeout(1000,function() SetWeather(3) end)\nSetTimeout(2000,function() SetTime(12,34) end)\n");
const server=spawn(resolve('builds/x64/server/Release/FourMServer.exe'),[],{cwd:dir,windowsHide:true});
let output='';
server.stdout.on('data',b=>output+=b);
server.stderr.on('data',b=>output+=b);
const sock=createSocket('udp4'),world=[];let ack=0;
function str(s){const b=Buffer.from(s),n=Buffer.alloc(2);n.writeUInt16LE(b.length);return Buffer.concat([n,b])}
function send(type,seq,body,flags){
 const h=Buffer.alloc(16);h.writeUInt32LE(0x464f5552);h.writeUInt16LE(2,4);
 h[6]=type;h[7]=flags;h.writeUInt16LE(seq,8);h.writeUInt16LE(ack,10);h.writeUInt16LE(body.length,12);
 sock.send(Buffer.concat([h,body]),port,'127.0.0.1');
}
sock.on('message',b=>{
 if(b[7]&1){assert.equal(b.readUInt16LE(8),ack+1);ack++;send(4,0,Buffer.alloc(0),0)}
 if(b[6]===32)world.push([b.readInt32LE(16),b.readInt32LE(20),b.readInt32LE(24)]);
});
async function wait(fn){for(let i=0;i<350;i++){if(fn())return;await delay(10)}throw Error('Clock test timeout '+dir)}
try{
 await wait(()=>output.includes('listening on UDP'));
 send(1,1,Buffer.concat([str('Clock'),str(''),str('1.0.7.0')]),13);
 await wait(()=>world.length>0);
 assert.equal(world[0][2],0);
 await wait(()=>world.some(w=>w[2]===3));
 const weather=world.find(w=>w[2]===3);
 assert(weather[0]===0 && weather[1]>0,'Clock should advance across midnight');
 await wait(()=>world.some(w=>w[0]===12 && w[1]===34 && w[2]===3));
 console.log('PASS shared clock rollover, weather update and time reset',world);
}finally{
 sock.close();server.stdin.end('quit\n');
 if(server.exitCode===null)await Promise.race([new Promise(r=>server.once('exit',r)),delay(1500)]);
 if(server.exitCode===null)server.kill();
}

