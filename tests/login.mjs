import vm from 'node:vm';
import {createInterface} from 'node:readline';
import {spawn} from 'node:child_process';
import * as fs from 'node:fs';
import {resolve} from 'node:path';
import {once} from 'node:events';
import {createSocket} from 'node:dgram';
import {setTimeout as delay} from 'node:timers/promises';
import assert from 'node:assert/strict';
const exe=resolve(process.argv[2] || 'builds/x64/server/Release/FourMServer.exe');
const dir=fs.mkdtempSync(resolve('builds/login-'));
fs.cpSync('dist/FourM-VKRP-Server/resources/login',dir+'/resources/login',{recursive:true});
fs.mkdirSync(dir+'/database/pass',{recursive:true});
const legacy = process.env.FOURM_LEGACY === '1';
if(legacy)fs.writeFileSync(dir+'/database/pass/TestLocal.password','DisposableOnly');
const full = process.env.FOURM_VKRP === '1';
if (full) {
 const root='dist/FourM-VKRP-Server';
 fs.cpSync(root+'/resources',dir+'/resources',{recursive:true,filter:p=>fs.statSync(p).isDirectory()||/\.(lua|html|json)$/i.test(p)});
 for (const sub of fs.readdirSync(root+'/database',{withFileTypes:true}))
  if (sub.isDirectory())fs.mkdirSync(dir+'/database/'+sub.name,{recursive:true});
}
if(full) fs.writeFileSync(dir+'/database/whitelists/TestLocal.txt','');
const port=32000+process.pid%5000;
fs.writeFileSync(dir+'/server.cfg','sv_bindip 127.0.0.1\nsv_port '+port+'\nensure login\n');
if (full) fs.writeFileSync(dir+'/citmp-server.yml',fs.readFileSync('dist/FourM-VKRP-Server/citmp-server.yml','utf8').replace(/^ListenPort:.*$/m,'BindIP: 127.0.0.1\nListenPort: '+port));
function str(s){const b=Buffer.from(s),n=Buffer.alloc(2);n.writeUInt16LE(b.length);return Buffer.concat([n,b])}
async function run(first){
 const proc=spawn(exe,full?['citmp-server.yml']:[],{cwd:dir,windowsHide:true});
 let client;
 let log='';
 proc.stdout.on('data',b=>log+=b);
 const sock=createSocket('udp4');
 let seq=0,ack=0,results=[],accepted=0,disconnected=0;
 function send(type,...fields){
  const body=Buffer.concat(fields.map(str)),h=Buffer.alloc(16);
  h.writeUInt32LE(0x464f5552);h.writeUInt16LE(2,4);h[6]=type;h[7]=type===4?0:1;
  h.writeUInt16LE(type===4?0:++seq,8);h.writeUInt16LE(ack,10);h.writeUInt16LE(body.length,12);
  sock.send(Buffer.concat([h,body]),port,'127.0.0.1');
 }
 sock.on('message',b=>{
  if(b[7]&1){const prev=ack;ack=Math.max(ack,b.readUInt16LE(8));send(4);if(prev===ack)return}
  if(b[6]===5)disconnected++;
  if(b[6]===2 && b[16]) accepted++;
  if(b[6]!==31)return;
  const end=18+b.readUInt16LE(16),name=b.toString('utf8',18,end);
  assert.notEqual(name,'updPassword');
  if(name==='ft_login:result')results.push(JSON.parse(b.toString('utf8',end+2))[0]);
 });
 async function wait(fn,label){for(let i=0;i<150;i++){if(fn())return;await delay(20)}throw Error(label+' timed out. '+log.slice(-450))}
 try{
  await wait(()=>log.includes('listening on UDP'),'start');
  if(full){
    send(1,'DeniedFixture','','1.0.8.0');
    await wait(()=>disconnected,'whitelist rejection');
    assert.equal(accepted,0);
    assert(!fs.existsSync(dir+'/database/pass/DeniedFixture.password'));
    seq=ack=0;
  }
  send(1,'TestLocal','','1.0.8.0');await wait(()=>accepted,'handshake');
  async function login(pass,result){send(31,'ft_login:submit',JSON.stringify([pass]));await wait(()=>results.length,'login');assert.equal(results.shift(),result)}
  const manifest=await (await fetch('http://127.0.0.1:'+port+'/resources.json')).json();
  assert(manifest.some(r=>r.name==='login'));
  const script=await (await fetch('http://127.0.0.1:'+port+'/files/login/client.lua')).text();
  assert(script.includes('ft_login:submit'));
  if(full) fs.cpSync(dir+'/resources/[system]/baseevents',dir+'/resources/baseevents',{recursive:true});
  fs.writeFileSync(dir+'/resources/resources_manifest.json', JSON.stringify(manifest.filter(r=>r.name==='login'||(full&&['rp','baseevents'].includes(r.name))).map(r=>r.name==='rp'?
    {...r,files:r.files.filter(f=>['main.lua','cursor.lua','reg.lua','util.lua','inventory.lua'].includes(f.path))}:r)));
  fs.writeFileSync(dir+'/resources/login/client.lua', script);
  client=spawn(resolve('builds/x86/client/game-integration/Release/FourMClientLuaTest.exe'),
    [resolve('dist/FourM-Launcher/natives_iv.lua'),dir+'/resources'],{cwd:dir,windowsHide:true,timeout:16000});
  const lines=[];
  createInterface({input:client.stdout}).on('line',line=>lines.push(line));
  const html=await (await fetch('http://127.0.0.1:'+port+'/files/login/html/index.html')).text();
  const bridge=fs.readFileSync('client/game-integration/src/nui_host.cpp','utf8').split('LR"JS(')[1].split(')JS"')[0];
  let submit;
  const fields={loginForm:{addEventListener:(_,fn)=>submit=fn},loginStatus:{},username:{value:'TestLocal'},password:{}};
  // JS harness supplies DOM and WebView endpoints only. Login uses real Lua and server decisions.
  const frame={URL,Response,document:{getElementById:id=>fields[id]},location:new URL('http://127.0.0.1/login/html/index.html'),
    addEventListener(){},clearTimeout(){},setTimeout(){},chrome:{webview:{postMessage(){throw Error('wrong frame')}}},
    top:{chrome:{webview:{postMessage(raw){
      const msg=JSON.parse(raw);
      assert.equal(msg.res,'login');assert.equal(msg.__fourm_cb,'ft_login:LoginServer');
      client.stdin.write(msg.body+'\n');
    }}}}};
  frame.window=frame;
  vm.runInNewContext(bridge+'\n'+html.split('<script>')[1].split('</script>')[0],frame);
  async function click(pass,result){
    fields.password.value=pass;submit({preventDefault(){}});
    await wait(()=>lines.length||client.exitCode!==null,'Lua submit');
    assert.equal(client.exitCode,null);
    const args=lines.shift();
    assert.deepEqual(JSON.parse(args),[pass]);
    if(result===undefined){client.stdin.write('timeout\n');return}
    send(31,'ft_login:submit',args);
    await wait(()=>results.length,'server result');
    const value=results.shift();
    assert.equal(value,result);
    client.stdin.write(JSON.stringify([value])+'\n');
    if(value>0){await wait(()=>lines.length||client.exitCode!==null,'Lua login');assert.equal(lines.shift(),'signed-in')}
  }
  await login('',0);
  await click('LostRequest');
  if(!first){await click('incorrect',0);await delay(800)}
  await click('DisposableOnly',first&&!legacy?1:2);
  await login('DisposableOnly',first&&!legacy?1:2);
  send(31,'ft_login:QuitServer','[]');
  await wait(()=>disconnected>0,'logout');
 }finally{
  if(client && client.exitCode===null){client.stdin.end();await once(client,'exit')}
  sock.close();if(proc.exitCode===null){const done=once(proc,'exit');proc.stdin.end('quit\n');const timer=setTimeout(()=>proc.kill(),2500);await done;clearTimeout(timer)}
 }
 assert.equal(proc.exitCode,0);assert.equal(client.exitCode,0);
}
await run(true);
assert.equal(fs.readFileSync(dir+'/database/pass/TestLocal.password','utf8').includes('DisposableOnly'),legacy);
await run(false);
const clientLog=fs.readFileSync(dir+'/fourm_client.log','utf8');
assert(!/\[(LuaErr|LuaThread|EventErr|NUI-CB)\]/.test(clientLog),'Client script errors in '+dir);
assert(!clientLog.includes('DisposableOnly'));
const log=fs.readFileSync(dir+'/logs/fourm_server.log','utf8');
assert(!log.includes('DisposableOnly')&&!log.includes('[ERROR]'));
console.log('PASS x86 login, retry, validation, '+(legacy?'legacy account':'registration')+', repeat, logout and restart'+(full?', VKRP whitelist and activation':''));
