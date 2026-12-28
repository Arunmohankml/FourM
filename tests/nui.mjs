import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import { repairInventory } from '../scripts/repair-vkrp-nui.mjs';

const source = fs.readFileSync(new URL('../client/game-integration/src/nui_host.cpp', import.meta.url), 'utf8');
const host = source.match(/R"HTML\([\s\S]*?<script>([\s\S]*?)<\/script>[\s\S]*?\)HTML"/)[1];
const listeners = {}, frames = {}, classes = new Set();
const body = {
  classList: { toggle(name, on) { if (on) classes.add(name); else classes.delete(name); } },
  appendChild(f) { frames[f.id.slice(4)] = f; }
};
const webview = { addEventListener(name, fn) { listeners[name] = fn; }, postMessage() {} };
const window = { chrome: { webview } };
const document = { body, createElement() {
  const f = { style: {}, setAttribute() {}, focused: 0, focus() { this.focused++; } };
  f.contentWindow = { messages: [], focus() {}, postMessage(m) { this.messages.push(m); } };
  return f;
} };
vm.runInNewContext(host, { window, document });
const send = data => listeners.message({ data });
const message = (target, payload) => send({ __fourm_target: target, payload });
const focus = (owner, keyboard = true, cursor = true) => send({ __fourm_focus: !!owner, owner, keyboard: !!owner && keyboard, cursor: !!owner && cursor });
window.__fourmAddFrame('inventory', '/inventory/index.html');
window.__fourmAddFrame('phone', '/phone/index.html');
window.__fourmAddFrame('chat', '/chat/index.html');
for (const f of Object.values(frames)) f.onload();
message('inventory', { action: 'openInventory' });
assert.equal(frames.inventory.style.display, 'none');
focus('inventory');
assert.equal(frames.inventory.style.pointerEvents, 'auto');
assert.equal(frames.inventory.style.display, 'block');
const focused = frames.inventory.focused;
message('phone', { action: 'update' });
message('chat', { text: 'hello' });
message('inventory', { action: 'update' });
focus('inventory');
assert.equal(frames.inventory.focused, focused);
focus('inventory', true, false);
assert.equal(frames.inventory.style.pointerEvents, 'none');
focus('inventory', true, true);
assert.equal(frames.inventory.style.pointerEvents, 'auto');
assert.equal(frames.inventory.focused, focused);
assert.equal(frames.phone.style.pointerEvents, 'none');
assert.equal(frames.chat.style.pointerEvents, 'none');
assert.equal(frames.chat.style.display, 'block');
assert.equal(frames.inventory.contentWindow.messages.length, 2);
focus('chat');
assert.equal(frames.inventory.style.display, 'none');
assert.equal(frames.chat.style.pointerEvents, 'auto');
focus('');
assert.equal(frames.chat.style.pointerEvents, 'none');
assert.equal(frames.chat.style.display, 'block');
message('inventory', { action: 'closeInventory' });
assert.equal(frames.inventory.style.display, 'none');
assert.equal(classes.has('fourm-modal-active'), false);
message('late', { value: 1 });
window.__fourmAddFrame('late', '/late/index.html');
focus('late');
frames.late.onload();
assert.equal(frames.late.contentWindow.messages[0].value, 1);
assert.equal(frames.late.style.pointerEvents, 'auto');

const raw = fs.readFileSync(new URL('../dist/FourM-VKRP-Server/resources/inventory/html/index.html', import.meta.url), 'utf8');
const html = repairInventory(raw);
const script = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/gi)].at(-1)[1];
const events = {}, elements = {}, posts = [];
const doc = { getElementById(id) { return elements[id] ||= { style: {}, innerHTML: '' }; },
  addEventListener(name, fn) { events[name] = fn; } };
const win = { innerWidth: 800, innerHeight: 600, addEventListener(name, fn) { events[name] = fn; } };
const context = vm.createContext({ document: doc, window: win, $: { post(...args) { posts.push(args); } } });
vm.runInContext(script, context);
events.message({ data: { action: 'openInventory', inventory: [], maxweight: 100 } });
events.message({ data: { action: 'closeInventory' } });
assert.equal(posts.length, 0);
events.message({ data: { action: 'openInventory', inventory: [], maxweight: 100 } });
context.closeInv(); context.closeInv();
assert.equal(posts.length, 2);
assert.equal(elements['inventory-wrapper'].style.display, 'none');
console.log('NUI focus and inventory interaction tests passed');

events.message({data:{action:'openInventory',inventory:[],maxweight:100}});
for(let i=0;i<100;i++) events.click({target:{},clientX:i,clientY:513-i});
assert.equal(elements['inventory-wrapper'].style.display,'flex');
assert.equal(posts.length,2);
events.keydown({code:'Escape',preventDefault(){}});
assert.equal(posts.length,4);

const chatSource=fs.readFileSync(new URL('../dist/FourM-VKRP-Server/resources/[system]/chat/html/chat.js',import.meta.url),'utf8');
const handlers={}, sent=[];
let visible=false, focusedCount=0;
const input={doFocus(){focusedCount++}, getTextBox(){return input},onPress(fn){handlers.press=fn}};
function jquery(el) {
  if(typeof el==='function'){el();return}
  return {0:input,fakeTextbox(){},keyup(fn){handlers.keyup=fn},keypress(){},
    css(){},val(){return 'hello'},hide(){visible=false},show(){visible=true}};
}
jquery.post=(url,data)=>sent.push([url,JSON.parse(data)]);
vm.runInNewContext(chatSource,{$:jquery,document:{},window:{addEventListener(key,fn){handlers[key]=fn}},
  setTimeout(){},clearTimeout(){}});
handlers.message({data:{meta:'openChatBox'}});
for(let i=0;i<100;i++) handlers.click({target:{},clientX:i+25,clientY:730-i});
assert(visible && focusedCount>0 && sent.length===0);
handlers.press.call(input,{which:13});
assert(!visible && sent.length===1 && sent[0][1].message==='hello');
handlers.message({data:{meta:'openChatBox'}});
handlers.keyup({keyCode:27});
handlers.keyup({keyCode:27});
assert(!visible && sent.length===2);
console.log('PASS background clicks, explicit submit and cancel');

const bridge=source.split('LR"JS(')[1].split(')JS"')[0];
const requests=[];
webview.postMessage=raw=>requests.push(JSON.parse(raw));
class Xhr extends EventTarget {open(){} send(){throw Error('unexpected HTTP request')}}
const page={location:new URL('http://127.0.0.1/rp/html/index.html'),top:window,XMLHttpRequest:Xhr};
vm.runInNewContext(bridge,{window:page,URL,Response,Event,setTimeout,clearTimeout});
const response=page.fetch('http://rp/updateClothing',{method:'POST',body:'{}'});
const xhr=new page.XMLHttpRequest();
xhr.open('POST','http://inventory/closeInventory');
const loaded=new Promise(resolve=>xhr.addEventListener('load',resolve));
xhr.send('{}');
assert.equal(requests.length,2);
message('__fourm_reply',{id:requests[1].request,data:{success:true}});
message('__fourm_reply',{id:requests[0].request,data:{maxTextures:8}});
await loaded;
assert.equal(JSON.parse(xhr.responseText).success,true);
assert.equal((await (await response).json()).maxTextures,8);
assert.equal(window.__fourmReplies.size,0);
console.log('PASS concurrent XHR and fetch replies in reverse order');

