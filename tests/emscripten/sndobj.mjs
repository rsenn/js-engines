// qjs-sound's quickjs-sndobj.cpp (unmodified) compiled to WASM by qjs-api-wrap/emscripten.mk, run under node.
// usage: node --expose-gc sndobj.mjs <em-sndobj.js>
import { createRequire } from 'node:module';
import path from 'node:path';

const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const so = M.qjsLoad('sndobj');

function assert(b, str) {
  if (!b) throw Error('assertion failed: ' + str);
}
const tag = (o) => Object.prototype.toString.call(o);

assert(so.HarmTable.prototype.SINE === 1, 'SINE constant is on the prototype');
const ht = new so.HarmTable(4096, 1, so.HarmTable.prototype.SINE);
assert(tag(ht) === '[object HarmTable]', 'HarmTable tag ' + tag(ht));
assert(ht.len === 4096, 'len');

const o = new so.Oscili(ht, 220, 0.5);
assert(tag(o) === '[object Oscili]', 'Oscili tag');
assert(o.sr === 44100 && o.vecsize === 256 && o.error === 0, 'getters');

o.process();
const block = o.block();
assert(tag(block) === '[object Float32Array]', 'block is ' + tag(block));
assert(block.length === 256, 'block length ' + block.length);
let peak = 0, nonzero = 0;
for (const x of block) { peak = Math.max(peak, Math.abs(x)); if (x !== 0) nonzero++; }
assert(peak > 0.3 && peak <= 0.5001, 'peak ' + peak);
assert(typeof o.output(0) === 'number', 'output(0)');
assert(Math.abs(o.output(0) - block[0]) < 1e-6, 'output(0) equals block[0]');

// a second block continues the phase: compare with sin
o.process();
const b2 = o.block();
let maxerr = 0;
for (let i = 0; i < 256; i++) maxerr = Math.max(maxerr, Math.abs(b2[i] - 0.5 * Math.sin(2 * Math.PI * 220 * (256 + i) / 44100)));
assert(maxerr < 0.01, 'sine error ' + maxerr);

// setters and a second class
o.setFreq(440); o.setAmp(0.8);
o.process();
assert(o.block().length === 256, 'after setFreq');
const b = new so.Buzz(440, 0.5);
b.process();
assert(b.block().length === 256, 'Buzz');

// errors surface as exceptions, wrong this is a TypeError
let threw = false;
try { so.Oscili.prototype.process.call({}); } catch (e) { threw = e instanceof TypeError; }
assert(threw, 'process() on a wrong this throws TypeError');

// finalizers and handles: construct and drop many objects; after a collection the registry callbacks have freed the
// C side and the handle table does not grow with the number of rounds
const round = (n) => { for (let i = 0; i < n; i++) { const t = new so.Oscili(ht, 100 + i, 0.5); t.process(); t.block(); } };
const settle = async () => { for (let i = 0; i < 3; i++) { globalThis.gc?.(); await new Promise((r) => setTimeout(r, 30)); } };
round(50); await settle();
const a = M.qjsStats();
round(2000); await settle();
const z = M.qjsStats();
assert(z.finalized - a.finalized >= 1500, 'finalizers ran: ' + (z.finalized - a.finalized) + ' of 2000');
assert(z.handles - a.handles <= 10, 'handle table is stable: ' + a.handles + ' -> ' + z.handles);
console.log('PASS peak=' + peak.toFixed(3) + ' sine-error=' + maxerr.toExponential(2) + ' ' + JSON.stringify(z));
