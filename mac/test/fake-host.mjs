// Plays the Windows computer with the mouse. The protocol is written again from src/core/Link.cpp and src/core/Crypto.cpp,
// so a mistake in the Swift version cannot hide. Usage: node mac/test/fake-host.mjs (after swift build)
import { createCipheriv, createDecipheriv, createHmac, pbkdf2Sync, randomBytes } from 'node:crypto';
import { spawn } from 'node:child_process';
import { createServer } from 'node:net';
import { fileURLToPath } from 'node:url';

const T = { Hello: 1, Ping: 2, Enter: 3, Leave: 4, Move: 5, Button: 6, Wheel: 7, Pong: 8, Key: 9 };
const masterFor = (code) => pbkdf2Sync(code, 'InputHop/2 master', 1_000_000, 32, 'sha256');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function pack(type, a = 0, b = 0, x = 0, y = 0) {
  const m = Buffer.alloc(12);
  m[0] = type; m[1] = a; m[2] = b;
  m.writeInt32LE(x, 4); m.writeInt32LE(y, 8);
  return m;
}

function nonce(counter) {
  const n = Buffer.alloc(12);
  n.writeBigUInt64LE(counter, 4);
  return n;
}

async function serve(socket, master) {
  let buffer = Buffer.alloc(0), wake = () => {}, closed = false;
  socket.on('data', (d) => { buffer = Buffer.concat([buffer, d]); wake(); });
  socket.on('error', () => {});
  socket.on('close', () => { closed = true; wake(); });
  const read = async (n) => {
    while (buffer.length < n) {
      if (closed) return null;
      await new Promise((r) => { wake = r; });
    }
    const out = buffer.subarray(0, n);
    buffer = buffer.subarray(n);
    return out;
  };

  const mine = randomBytes(16);
  socket.write(Buffer.concat([Buffer.from('MBR2'), mine]));
  const greeting = await read(20);
  if (greeting?.subarray(0, 4).toString() !== 'MBR2') throw new Error('bad greeting');
  const key = (label) => createHmac('sha256', master).update(label).update(mine).update(greeting.subarray(4)).digest();
  const txKey = key('host->guest'), rxKey = key('guest->host');
  let txCounter = 0n, rxCounter = 0n;
  const send = (...args) => {
    const c = createCipheriv('aes-256-gcm', txKey, nonce(txCounter++));
    socket.write(Buffer.concat([c.update(pack(...args)), c.final(), c.getAuthTag()]));
  };
  const receive = async () => {
    const frame = await read(28);
    if (!frame) return null;
    const d = createDecipheriv('aes-256-gcm', rxKey, nonce(rxCounter++));
    d.setAuthTag(frame.subarray(12));
    const m = Buffer.concat([d.update(frame.subarray(0, 12)), d.final()]);
    return { type: m[0], x: m.readInt32LE(4), y: m.readInt32LE(8) };
  };
  send(T.Hello);
  if ((await receive())?.type !== T.Hello) throw new Error('bad hello');
  return { send, receive, socket };
}

const guest = spawn(fileURLToPath(new URL('../.build/debug/InputHopChecks', import.meta.url)), ['connect', '45990']);
let output = '';
guest.stdout.on('data', (d) => { output += d; });
guest.stderr.pipe(process.stderr);

const sockets = [];
let arrived = () => {};
const server = createServer((s) => { sockets.push(s); arrived(); });
server.listen(45990, '127.0.0.1');
const accept = async () => {
  while (!sockets.length) await new Promise((r) => { arrived = r; });
  return sockets.shift();
};

let failed = false;
const check = (name, ok) => { failed ||= !ok; console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}`); };
const timeout = setTimeout(() => { console.log('FAIL timeout\n' + output); guest.kill(); process.exit(1); }, 40_000);

// 0. InputHop 1.0.0 on the computer with the mouse.
const old = await accept();
old.on('error', () => {});
old.write(Buffer.concat([Buffer.from('MBR1'), randomBytes(16)]));
await sleep(300);
check('another version is reported', output.includes('status wrongVersion'));
old.destroy();

// 1. Another code.
await serve(await accept(), masterFor('ZZZZZZZZZZZZZZ')).then(() => check('wrong code is refused', false), () => {});
await sleep(300);
check('wrong code is reported', output.includes('status wrongCode'));

// 2. The right code, input, ping, leaving.
let host = await serve(await accept(), masterFor('ABCDEFGHJKLMNP'));
const seen = { pings: 0, pong: null, leave: null };
(async () => {
  for (let m; (m = await host.receive());) {
    if (m.type === T.Ping) { seen.pings++; host.send(T.Pong, 0, 0, m.x, 0); }
    if (m.type === T.Pong) seen.pong = m;
    if (m.type === T.Leave) seen.leave = m;
  }
})();
host.send(T.Ping, 0, 0, 123456);
host.send(T.Enter, 0, 0, 32768);
host.send(T.Move, 0, 0, 100, 0);
host.send(T.Key, 1, 1, 0x5b, 0x5b);
host.send(T.Key, 0, 1, 0x2e, 0x43);
host.send(T.Key, 0, 0, 0x2e, 0x43);
host.send(T.Key, 1, 0, 0x5b, 0x5b);
host.send(T.Move, 0, 0, -500, 0);
await sleep(1000);
check('connected', output.includes('status connected'));
check('input is replayed', output.includes('move 104,399\nmodifier 55 cmd\nkey 8 down cmd\nkey 8 up cmd\nmodifier 55\n'));
check('guest pings about 10 times a second', seen.pings >= 7 && seen.pings <= 13);
check('pong returns the time and a small wait', seen.pong?.x === 123456 && seen.pong.y >= 0 && seen.pong.y < 50_000);
check('cursor comes back', Math.abs(seen.leave?.x - 32768) < 100);

// 3. The link breaks while a key is held.
host.send(T.Enter, 0, 0, 32768);
host.send(T.Key, 0, 1, 0x1e, 0x41);
await sleep(200);
host.socket.destroy();
await sleep(300);
check('held key is released when the link breaks', output.trimEnd().includes('key 0 down\nkey 0 up'));
host = await serve(await accept(), masterFor('ABCDEFGHJKLMNP'));
check('reconnects', true);

// 4. The host goes silent without closing the connection.
const start = Date.now();
while (await host.receive());
check('silent host is dropped after about 3.5 s', Math.abs(Date.now() - start - 3500) < 1000);

clearTimeout(timeout);
guest.kill();
server.close();
console.log(failed ? output : 'All checks passed.');
process.exit(failed ? 1 : 0);
