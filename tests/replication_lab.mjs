// Multi-client replication test for OneSync-inspired CloneCreate/CloneBatch/CloneRemove,
// incremental SyncTree deltas, spatial culling, packet loss baseline recovery, and authority migration.
import { spawn } from 'node:child_process';
import { createSocket } from 'node:dgram';
import { resolve } from 'node:path';
import * as fs from 'node:fs';
import assert from 'node:assert/strict';
import { setTimeout as delay } from 'node:timers/promises';

const dir = fs.mkdtempSync(resolve('builds/rep-'));
const port = 42000 + (process.pid % 7000);
fs.writeFileSync(dir + '/server.cfg', `sv_bindip 127.0.0.1\nsv_port ${port}\nsv_maxclients 32\n`);
const server = spawn(resolve(process.argv[2] || 'builds/x64/server/Release/FourMServer.exe'), [], {
    cwd: dir,
    windowsHide: true,
});
let log = '';
server.stdout.on('data', b => { log += b; });
server.stderr.on('data', b => { log += b; });
const sockets = [];

async function wait(check, label) {
    for (let i = 0; i < 240; i++) {
        if (check()) return;
        await delay(15);
    }
    throw Error(`${label} timed out: ${log.slice(-500)}`);
}

function str(s) {
    const b = Buffer.from(s);
    const n = Buffer.alloc(2);
    n.writeUInt16LE(b.length);
    return Buffer.concat([n, b]);
}

function playerState(t, x, flags = 0) {
    const s = Buffer.alloc(81);
    s.writeUInt32LE(t, 2);
    s.writeFloatLE(x, 6);
    s.writeFloatLE(100, 46);
    s.writeUInt32LE(7, 58);
    s.writeUInt32LE(0xffffffff, 66);
    s[70] = 255;
    s.writeUInt16LE(flags, 71);
    return s;
}

async function joinRep(name, x) {
    const sock = createSocket('udp4');
    sockets.push(sock);
    const peer = {
        ack: 0,
        remoteAck: 0,
        creates: [],
        deltas: [],
        removes: [],
        events: [],
        bytesIn: 0,
        id: 0,
    };
    peer.send = (type, seq, body = Buffer.alloc(0), flags = 5) => {
        const h = Buffer.alloc(16);
        h.writeUInt32LE(0x464f5552);
        h.writeUInt16LE(2, 4);
        h[6] = type;
        h[7] = flags;
        h.writeUInt16LE(seq, 8);
        h.writeUInt16LE(peer.ack, 10);
        h.writeUInt16LE(body.length, 12);
        sock.send(Buffer.concat([h, body]), port, '127.0.0.1');
    };
    sock.on('message', b => {
        peer.bytesIn += b.length;
        peer.remoteAck = Math.max(peer.remoteAck, b.readUInt16LE(10));
        if (b[7] & 1) {
            const seq = b.readUInt16LE(8);
            if (seq !== peer.ack + 1) {
                peer.send(4, 0, undefined, 0);
                return;
            }
            peer.ack = seq;
            peer.send(4, 0, undefined, 0);
        }
        const type = b[6];
        if (type === 2) peer.id = b.readUInt16LE(17);
        else if (type === 40) peer.creates.push(b.subarray(16));
        else if (type === 41) peer.deltas.push(b.subarray(16));
        else if (type === 42) peer.removes.push(b.readUInt32LE(16));
        else if (type === 43) peer.events.push(b.subarray(16));
        else if (type === 44) {
            for (let i = 16; i + 2 <= b.length;) {
                const len = b.readUInt16LE(i);
                i += 2;
                if (len === 0 || i + len > b.length) break;
                peer.deltas.push(b.subarray(i, i + len));
                i += len;
            }
        }
    });
    // PF_RELIABLE(1) | PF_ORDERED(4) | PF_BATCH(8) | PF_REPLICATION(16) = 29
    peer.send(1, 1, Buffer.concat([str(name), str(''), str('1.0.7.0')]), 29);
    await wait(() => peer.id > 0, `${name} handshake`);
    peer.send(12, 2, playerState(1, x));
    await wait(() => peer.remoteAck >= 2, `${name} spawn`);
    return peer;
}

try {
    await wait(() => log.includes('listening on UDP'), 'server');
    const a = await joinRep('Alpha', 0);
    const b = await joinRep('Beta', 15);
    const far = await joinRep('Gamma', 500);

    // Alpha & Beta see each other via CloneCreate; Gamma (500m) is culled
    await wait(() => b.creates.some(c => c[0] === 1), 'CloneCreate player');
    assert.equal(far.creates.length, 0, 'Far player should receive 0 clones');

    // Alpha spawns a vehicle and toggles only its door state -> verify tiny delta record (< 36 bytes)
    const car = Buffer.alloc(110);
    car.writeUInt32LE(0x4b5c5320, 4);
    car.writeUInt32LE(1000, 12);
    car.writeFloatLE(5, 16);
    car.writeFloatLE(1000, 80);
    car.writeFloatLE(1000, 84);
    a.send(20, 3, car, 5);
    await wait(() => b.creates.some(c => c[0] === 2), 'CloneCreate vehicle');

    const vehNetId = b.creates.find(c => c[0] === 2).readUInt32LE(1);
    const vehId = b.creates.find(c => c[0] === 2).readUInt32LE(19);
    b.deltas = [];
    car.writeUInt32LE(vehId, 0);
    car.writeUInt32LE(1040, 12);
    car[104] = 0x05; // doorOpenMask changed only!
    a.send(22, 10, car, 2);
    await wait(() => b.deltas.some(d => d[0] === 2 && d.readUInt32LE(1) === vehNetId), 'Vehicle door delta');
    const doorDelta = b.deltas.find(d => d[0] === 2 && d.readUInt32LE(1) === vehNetId);
    const dirtyMask = doorDelta.readUInt16LE(13);
    assert(doorDelta.length <= 36, `Expected compact door delta, got ${doorDelta.length}B`);
    assert(dirtyMask & 0x0080, 'Expected VSG_DOORS dirty bit');

    // BaselineReq (46) triggers full-group reconciliation (VSG_ALL = 0x0FFF)
    b.deltas = [];
    const req = Buffer.alloc(4);
    req.writeUInt32LE(vehNetId, 0);
    b.send(46, 3, req, 5);
    await wait(() => b.deltas.some(d => d.readUInt32LE(1) === vehNetId && (d.readUInt16LE(13) & 0x0FFF) === 0x0FFF), 'BaselineReq recovery');

    // Gamma moves into streaming range (< 220m) -> CloneCreate, then back out (> 260m) -> CloneRemove
    far.send(13, 1, playerState(1080, 10), 2);
    await wait(() => far.creates.length >= 2, 'Gamma stream-in');
    far.send(13, 2, playerState(1120, 450), 2);
    await wait(() => far.removes.length >= 2, 'Gamma stream-out');

    // Alpha disconnects -> vehicle authority migrates reliably to Beta via GameEvent (AuthorityChange = 15)
    a.send(5, 4, Buffer.alloc(0), 5);
    await wait(() => b.events.some(e => e.readUInt16LE(0) === 15 && e.readUInt32LE(2) === vehNetId), 'AuthorityChange migration');

    console.log({
        doorDeltaBytes: doorDelta.length,
        dirtyMask: '0x' + dirtyMask.toString(16),
        betaBytesIn: b.bytesIn,
        gammaCreatesAfterReturn: far.creates.length,
        gammaRemovesAfterLeave: far.removes.length,
    });
    console.log('PASS OneSync/RAGE:MP hybrid replication, delta compression, spatial culling, recovery, and migration');
} finally {
    for (const s of sockets) s.close();
    server.stdin.end('quit\n');
    if (server.exitCode === null) await Promise.race([new Promise(r => server.once('exit', r)), delay(1500)]);
    if (server.exitCode === null) server.kill();
}
