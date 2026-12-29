// Three independent UDP endpoints and a disposable loopback server.
import {spawn,spawnSync} from 'node:child_process';
import {createSocket} from 'node:dgram';
import {resolve} from 'node:path';
import * as fs from 'node:fs';
import assert from 'node:assert/strict';
import {setTimeout as delay} from 'node:timers/promises';
const dir=fs.mkdtempSync(resolve('builds/sync-'));
const port=40000+process.pid%8000;
fs.cpSync('resources/shared-world',dir+'/resources/shared-world',{recursive:true});
fs.appendFileSync(dir+'/resources/shared-world/server.lua', '\n'+[
 "FourMWorld.create('ped',100,8.0,0,0,0)",
 "FourMWorld.create('traffic',101,8.0,0,0,0,102)",
 "FourMWorld.create('prop',103,8.0,0,0,0)"
].join('\n'));
fs.writeFileSync(dir+'/server.cfg','sv_bindip 127.0.0.1\nsv_port '+port+'\nsv_maxclients 32\nensure shared-world\n');
const server=spawn(resolve(process.argv[2]||'builds/x64/server/Release/FourMServer.exe'),[],{cwd:dir,windowsHide:true});
let log='';
server.stdout.on('data',b=>log+=b);
server.stderr.on('data',b=>log+=b);
const sockets=[];
async function wait(check,label){
 for(let i=0;i<200;i++){if(check())return;await delay(15)}
 throw Error(label+' timed out '+log.slice(-500));
}
function str(s){
 const b=Buffer.from(s),n=Buffer.alloc(2);
 n.writeUInt16LE(b.length);return Buffer.concat([n,b]);
}
function state(t,x,flags=0){
 const s=Buffer.alloc(81);
 s.writeUInt32LE(t,2);s.writeFloatLE(x,6);s.writeFloatLE(100,46);
 s.writeUInt32LE(7,58);s.writeUInt32LE(0xffffffff,66);s[70]=255;s.writeUInt16LE(flags,71);
 return s;
}
async function join(name,x,drop=false){
 const sock=createSocket('udp4');sockets.push(sock);
 const peer={ack:0,seen:[],gaps:0,remoteAck:0};
 peer.send=(type,seq,body=Buffer.alloc(0),flags=5)=>{
  const h=Buffer.alloc(16);h.writeUInt32LE(0x464f5552);h.writeUInt16LE(2,4);
  h[6]=type;h[7]=flags;h.writeUInt16LE(seq,8);h.writeUInt16LE(peer.ack,10);h.writeUInt16LE(body.length,12);
  sock.send(Buffer.concat([h,body]),port,'127.0.0.1');
 };
 sock.on('message',b=>{
  peer.remoteAck=Math.max(peer.remoteAck,b.readUInt16LE(10));
  if(b[7]&1){
   assert(b[7]&4);
   const seq=b.readUInt16LE(8);
   if(drop && seq===1){drop=false;return}
   if(seq!==peer.ack+1){peer.gaps++;peer.send(4,0,undefined,0);return}
   peer.ack=seq;peer.send(4,0,undefined,0);
  }
  if(b[6]===2)peer.id=b.readUInt16LE(17);
  assert(b.length<=1400);
  if(b[6]===35){
   peer.batches=(peer.batches||0)+1;
   for(let i=16;i<b.length;){
    const n=b[i+1],h=Buffer.from(b.subarray(0,16));
    assert(n && i+2+n<=b.length && (b[i]===13 || b[i]===22));
    h[6]=b[i];h.writeUInt16LE(n,12);
    peer.seen.push(Buffer.concat([h,b.subarray(i+2,i+2+n)]));
    i+=2+n;
   }
  }else peer.seen.push(b);
 });
 peer.send(1,1,Buffer.concat([str(name),str(''),str('1.0.7.0')]),process.env.FOURM_BATCH==='0'?5:13);
 await wait(()=>peer.id && peer.seen.some(b=>b[6]===32),name);
 peer.send(12,2,state(1,x));
 await wait(()=>peer.remoteAck>=2,'spawn');
 return peer;
}
try{
 await wait(()=>log.includes('listening on UDP'),'server');
 const manifest=await (await fetch('http://127.0.0.1:'+port+'/resources.json')).json();
 fs.writeFileSync(dir+'/resources/resources_manifest.json',JSON.stringify(manifest.filter(r=>r.name==='shared-world')));
 const vm=spawnSync(resolve('builds/x86/client/game-integration/Release/FourMClientLuaTest.exe'),
    [resolve('dist/FourM-Launcher/natives_iv.lua'),dir+'/resources','--world'],{cwd:dir,windowsHide:true,timeout:8000,encoding:'utf8'});
 console.log(vm.stdout);
 assert.equal(vm.status,0,'World VM failure '+dir+' '+vm.stderr);
 const a=await join('Source',0,true), near=await join('Near',5), far=await join('Far',500);
 assert(a.gaps>0);
 const shots=()=>near.seen.filter(b=>b[6]===33);
 const fire=Buffer.alloc(28);fire.writeFloatLE(20,12);fire.writeUInt32LE(7,24);
 a.send(33,4,fire);await delay(100);assert.equal(a.remoteAck,2);assert.equal(shots().length,0);
 const bad=Buffer.from(fire);bad.writeFloatLE(500,0);
 a.send(33,3,bad);await wait(()=>a.remoteAck===3,'gap filled');
 a.send(33,4,fire);a.send(33,4,fire);
 await wait(()=>shots().length===1,'shot');
 a.send(34,5,Buffer.alloc(10));
 const received=p=>p.seen.filter(b=>b[6]===13 && b.readUInt16LE(16)===a.id);
 let seq=0;
 async function sample(moving){
  const n=received(near).length,f=received(far).length;
  for(let i=1;i<=40;i++){
   a.send(13,++seq,state(40*seq,moving?i*.2:0,moving?(i>=12 && i<=16?8:2):0),2);
   await delay(40);
  }
  await delay(90);
  return [received(near).length-n,received(far).length-f];
 }
 const idle=await sample(false),active=await sample(true);
 console.log({idle,active,bytesPerSnapshot:received(near)[0]?.length,reliableGaps:a.gaps});
 assert(idle[0]<9 && active[0]>22 && active[1]<active[0]*.8 && active[1]>=8);
 for(const p of [near,far]) {
  assert(received(p).some(b=>b.readUInt16LE(87)===8));
  assert.equal(received(p).at(-1).readFloatLE(22),8);
  assert(!p.seen.some(b=>b[6]===34));
 }
 assert.equal(shots().length,1);
 // Strike metadata and ragdoll transitions must reach both interest bands,
 // including consecutive actions with no intervening movement.
 function clipKey(name) {
  let h=0;
  for(const c of Buffer.from(name)){h=(h+c)|0;h=(h+(h<<10))|0;h^=h>>>6}
  h=(h+(h<<3))|0;h^=h>>>11;return (h+(h<<15))>>>0;
 }
 for(const name of ['hook_l','hook_r']){
  const s=Buffer.concat([state(40*(++seq),8,512),Buffer.alloc(8)]);
  s.writeUInt32LE(0,58); s.writeUInt32LE(clipKey('melee_player_unarmed'),73);
  s.writeUInt32LE(clipKey(name),77);s.writeUInt32LE(0x314d5046,81);
  s.writeUInt16LE(25000,85); s.writeUInt16LE(65535,87);
  a.send(13,seq,s,2);
  await wait(()=>[near,far].every(p=>received(p).some(b=>b.length===105 &&
    b.readUInt32LE(93)===clipKey(name) && b.readUInt16LE(101)===25000)),name);
 }
 a.send(13,++seq,state(seq*40,8,32768),2);
 await wait(()=>[near,far].every(p=>received(p).at(-1).readUInt16LE(87)===32768),'ragdoll');
 a.send(13,++seq,state(seq*40,8),2);
 await wait(()=>[near,far].every(p=>received(p).at(-1).readUInt16LE(87)===0),'recovery');
 console.log('PASS strike metadata and ragdoll entry/recovery in both distance bands');
 function event(peer,seq,name,...args){
  peer.send(31,seq,Buffer.concat([str(name),str(JSON.stringify(args))]));
 }
 function events(p,name){
  return p.seen.filter(b=>b[6]===31 && b.toString('utf8',18,18+b.readUInt16LE(16))===name)
    .map(b=>JSON.parse(b.toString('utf8',20+b.readUInt16LE(16))));
 }
 const incoming=(p,id)=>events(p,'world:in').filter(e=>e[0]===id);
 const motion=(p,id)=>events(p,'world:motion').filter(e=>e[0]===id);
 event(a,6,'world:ready');event(near,3,'world:ready',2);event(far,3,'world:ready');
 await wait(()=>incoming(a,3).length && incoming(near,3).length,'world subscription');
 for(const id of [1,2,3]){
  assert.equal(incoming(a,id).at(-1)[10],id!==3);
  assert.equal(incoming(near,id).at(-1)[10],false);
  assert.equal(incoming(far,id).length,0);
 }
 const epoch=incoming(a,1).at(-1)[9];
 await delay(145);
 event(near,4,'world:pose',1,epoch,10,0,0,0,1);
 event(a,7,'world:pose',1,epoch,900,0,0,0,1);
 event(a,8,'world:pose',1,epoch,8.2,0,0,0,1);
 await wait(()=>motion(near,1).at(-1)?.[2]===8.2,'leased ped update');
 assert.deepEqual(motion(near,1).at(-1),[1,epoch,8.2,0,0,0,1,false]);
 assert.equal(incoming(near,1).length,1);
 far.send(13,1,state(3000,12),2);
 await wait(()=>incoming(far,1).length,'stream-in');
 assert.equal(incoming(far,1).at(-1)[4],8.2);
 a.send(5,9);
 await wait(()=>incoming(near,1).at(-1)[10]===true,'AI reassignment');
 assert(incoming(near,1).at(-1)[9]>epoch);
 far.send(13,2,state(3040,500),2);
 await wait(()=>events(far,'world:out').length===3,'stream-out');
 console.log('PASS ped, traffic and prop interest, pose rejection, late state, authority migration');
 // Put both observers back in the same area. Answer fresh navigation queries
 // with a synthetic road / pavement point and check both see the same IDs.
 far.send(13,3,state(3080,12),2);
 await wait(()=>incoming(far,1).length>=2,'return to streaming range');
 const nextSeq=new Map([[near,5],[far,4]]);
 const sendWorld=(p,name,...args)=>{
  event(p,nextSeq.get(p),name,...args);
  nextSeq.set(p,nextSeq.get(p)+1);
 };
 const probes=()=>[near,far].flatMap(p=>events(p,'world:probe').map(q=>[p,...q]));
 for(const [id,expected] of [[4,'traffic'],[5,'ped']]){
  const previous=probes().length;
  await wait(()=>probes().length>previous,'navigation query');
  const [p,ticket,kind,x,y,z]=probes().sort((a,b)=>a[1]-b[1]).at(-1);
  assert.equal(kind,expected);
  sendWorld(p,'world:node',ticket,x,y,z,0);
  await wait(()=>[near,far].every(q=>incoming(q,id).length),'shared '+expected);
  const first=incoming(near,id).at(-1),second=incoming(far,id).at(-1);
  assert.equal(first[1],expected);
  assert.deepEqual(first.slice(0,10),second.slice(0,10));
  assert.notEqual(first[10],second[10]);
  if(kind==='ped'){
   const [owner,observer]=first[10]?[near,far]:[far,near];
   for(const rag of [true,false]){
    await delay(165);
    sendWorld(owner,'world:pose',id,first[9],...first.slice(4,8),0,rag);
    await wait(()=>(observer===near ? motion(near,id).at(-1)?.[7] : incoming(far,id).at(-1)[11])===rag,'ped ragdoll transition');
   }
  }
 }
 console.log('PASS ambient traffic and pedestrian creation, shared IDs and NPC ragdoll recovery');
 console.log('PASS ordered retries, shot filtering, damage isolation, distance, idle and jump delivery');
 if(process.env.FOURM_LOAD==='1'){
  const peers=[near,far];
  for(let i=2;i<32;i++) peers.push(await join('Lab'+i,i));
  await delay(400);
  for(const p of peers)p.seen=[];
  const began=performance.now();
  for(let n=1;n<=265;n++){
   peers.forEach((p,i)=>p.send(13,100+n,state(4000+40*n,i+n*.08,2),2));
   await delay(Math.max(1,began+40*n-performance.now()));
  }
  const snapshots=peers.map(p=>p.seen.filter(b=>b[6]===13));
  for(const packets of snapshots){
   const latest=new Map(packets.map(b=>[b.readUInt16LE(16),b.readUInt32LE(18)]));
   assert.equal(latest.size,31);
   assert(Math.min(...latest.values())>=14000);
  }
  if(process.env.FOURM_BATCH!=='0')assert(peers.every(p=>p.batches>100));
  console.log('PASS 32 UDP peers, states received',snapshots.reduce((a,b)=>a+b.length,0));
 }
 // Two simulators with unrelated game clocks, followed by a parked car.
 const reliable=(p,type,data)=>{
  p.send(type,nextSeq.get(p),data);
  nextSeq.set(p,nextSeq.get(p)+1);
 };
 const car=Buffer.alloc(110);
 car.writeUInt32LE(0x4b5c5320,4);
 car.writeUInt32LE(8000000,12);
 car.writeFloatLE(1,52);
 car.writeFloatLE(10,56);
 car.writeFloatLE(1000,80);
 car.writeFloatLE(1000,84);
 reliable(near,20,car);
 const created=()=>far.seen.find(b=>b[6]===20);
 await wait(created,'vehicle creation');
 const id=created().readUInt32LE(16);
 car.writeUInt32LE(id);
 const observed=(p,owner)=>p.seen.filter(b=>b[6]===22 && b.readUInt32LE(16)===id &&
     b.readUInt16LE(24)===owner).at(-1);
 car.writeUInt32LE(8000040,12);
 car.writeFloatLE(8,16);
 near.send(22,500,car,2);
 await wait(()=>observed(far,near.id)?.readFloatLE(32)===8,'first driver');
 const firstStamp=observed(far,near.id).readUInt32LE(28);
 reliable(near,24);
 await wait(()=>observed(far,65535),'unowned car');
 assert.equal(observed(far,65535).readFloatLE(72),0);
 reliable(far,23,Buffer.from(car.subarray(0,5)).fill(0,4));
 await wait(()=>observed(near,far.id),'driver changed');
 car.writeUInt32LE(40,12);
 car.writeFloatLE(9,16);
 far.send(22,501,car,2);
 await wait(()=>observed(near,far.id)?.readFloatLE(32)===9,'second driver');
 const secondStamp=observed(near,far.id).readUInt32LE(28);
 assert((secondStamp-firstStamp|0)>0);
 car.writeUInt32LE(80,12);
 car.writeFloatLE(10,16);
 far.send(22,502,car,2);
 await wait(()=>observed(near,far.id)?.readFloatLE(32)===10,'continued drive');
 assert.equal((observed(near,far.id).readUInt32LE(28)-secondStamp)>>>0,40);
 console.log('PASS vehicle clock handoff, parked velocity and new driver cadence');
}finally{
 for(const s of sockets)s.close();
 server.stdin.end('quit\n');
 if(server.exitCode===null)await Promise.race([new Promise(r=>server.once('exit',r)),delay(1500)]);
 if(server.exitCode===null)server.kill();
}
if(process.env.FOURM_LOAD==='1'){
 // The server flushes informational diagnostics when it closes its log.
 const rows=fs.readFileSync(dir+'/logs/fourm_server.log','utf8').split('\n').filter(s=>s.includes('players=32')&&s.includes('tickHz='));
 assert(rows.length>0);
 console.log(rows.at(-1));
}
