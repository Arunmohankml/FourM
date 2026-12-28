import {spawn,spawnSync} from 'node:child_process';
import {once} from 'node:events';
import {connect} from 'node:net';
import {setTimeout as delay} from 'node:timers/promises';
import {resolve} from 'node:path';
import * as fs from 'node:fs';
import assert from 'node:assert/strict';

const root=resolve(process.argv[2]),cwd=fs.mkdtempSync(resolve('builds/smoke-'));
const server=root+'/FourM-Server/FourMServer.exe';
const opts={cwd,windowsHide:true,timeout:12000,encoding:'utf8'};
const check=spawnSync(root+'/FourM-Launcher/FourMLauncher.exe',['--headless-check'],opts);
assert.equal(check.status,0);
const result=JSON.parse(check.stdout);
assert(result.uiFound && result.gtaCompatible);
console.log('PASS launcher UI and GTA detection',result.gtaVersion);
fs.writeFileSync(cwd+'/invalid.cfg','sv_port abc\n');
const invalid=spawnSync(server,['invalid.cfg'],opts);
assert.equal(invalid.status,1);
assert(invalid.stdout.includes('Invalid numeric'));
console.log('PASS config error with clean startup refusal');

const port=38000+process.pid%4000;
const cfg=fs.readFileSync(root+'/FourM-Server/server.cfg','utf8').replace(/^sv_port .*$/m,'sv_port '+port);
fs.writeFileSync(cwd+'/server.cfg',cfg+'\nsv_bindip 127.0.0.1\n');
fs.cpSync(root+'/FourM-Server/resources',cwd+'/resources',{recursive:true});
const p=spawn(server,[],{cwd,windowsHide:true});
let log='';
p.stdout.on('data',data=>log+=data);
try{
 for(let i=0;i<100&&!log.includes('listening on UDP/TCP');i++)await delay(30);
 assert(log.includes('listening on UDP/TCP'),log);
 const s=connect(port,'127.0.0.1');
 s.setTimeout(4000,()=>s.destroy(Error('HTTP timeout')));
 await once(s,'connect');
 let data='';
 s.on('data',b=>data+=b);
 s.write('GET /info.');
 await delay(120);
 s.write('json HTTP/1.1\r\nHost: localhost\r\n\r\n');
 await once(s,'end');
 assert(JSON.parse(data.split('\r\n\r\n')[1]).hostname);
 console.log('PASS fragmented HTTP request');
 const cli=spawnSync(resolve('builds/x64/tools/fourm-cli-test/Release/FourMTestClient.exe'),['127.0.0.1',String(port)],opts);
 console.log(cli.stdout.trim().split('\n').at(-1));
 assert.equal(cli.status,0);
}finally{
 if(p.exitCode===null){
  const exited=once(p,'exit');
  p.stdin.end('quit\n');
  const timer=setTimeout(()=>p.kill(),4000);
  await exited;
  clearTimeout(timer);
 }
}
assert.equal(p.exitCode,0);
console.log('PASS packaged server shutdown');
