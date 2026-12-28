import * as fs from 'node:fs';
import {resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
const root=fileURLToPath(new URL('../',import.meta.url));
const target=resolve(process.argv[2]||'dist/FourM-VKRP-Server/resources/rp/util.lua');
const original=fs.readFileSync(target);
const start=original.indexOf('DrawWindow = function(title, items, colors)');
const end=original.indexOf('WorldToScreen = function',start);
if(start<0 || end<0)throw Error('Expected VKRP DrawWindow block not found');
const raw=fs.readFileSync(resolve(root,'scripts/vkrp_draw_window.lua'));
const replacement=raw.subarray(raw[0]===0xef && raw[1]===0xbb && raw[2]===0xbf ? 3 : 0);
if(original.includes('FourM overlay implementation of the VKRP DrawWindow interface'))throw Error('Already patched');
const backup=resolve(root,'builds','vkrp-menu-backup-'+Date.now()+'.lua');
fs.writeFileSync(backup,original,{flag:'wx'});
fs.writeFileSync(target,Buffer.concat([original.subarray(0,start),replacement,Buffer.from('\n'),original.subarray(end)]));
console.log('Updated '+target+'\nBackup '+backup);

