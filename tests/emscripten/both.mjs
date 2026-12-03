// sndobj and stk (qjs-sound, unmodified) linked into ONE wasm instance: both modules load, objects made before the
// second load are still finalized, an STK error is a catchable JS exception, and a live buffer mirror costs little.
// usage: node --expose-gc both.mjs <em-sound.js>
import { createRequire } from 'node:module';
import path from 'node:path';

const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const assert = (b, str) => { if (!b) throw Error('assertion failed: ' + str); };
const settle = async () => { for (let i = 0; i < 3; i++) { globalThis.gc?.(); await new Promise((r) => setTimeout(r, 30)); } };

const so = M.qjsLoad('sndobj');
const ht = new so.HarmTable(4096, 1, 1);
const make = (n) => { for (let i = 0; i < n; i++) { const t = new so.Oscili(ht, 100 + i, 0.5); t.process(); } };
make(500);
const stk = M.qjsLoad('stk');                    // the second load must not orphan the registries of the first
await settle();
const f0 = M.qjsStats().finalized;
make(500);
await settle();
assert(M.qjsStats().finalized - f0 >= 400, 'finalizers of both loads run: ' + (M.qjsStats().finalized - f0));

// STK errors are C++ exceptions: they must become JS exceptions, twice in a row, and leave the instance usable
for (let i = 0; i < 2; i++) {
  let e;
  try { new stk.Flute(); } catch (x) { e = x; }
  assert(e instanceof RangeError && /Flute/.test(e.message), 'StkError is a RangeError: ' + e);
}
assert(typeof new stk.SineWave().tick(0) === 'number', 'alive after the exceptions');

// the price of a buffer mirror: every call into C compares the live mirrors with their snapshots
const s = new stk.SineWave();
const time = (n) => { const t0 = performance.now(); for (let i = 0; i < n; i++) s.tick(0); return (performance.now() - t0) / n * 1000; };
time(2000);
const base = time(20000);
const big = new stk.StkFrames(44100, 1);
const mirror = new Float32Array(big.buffer);     // keeps a 44100-frame mirror alive
const loaded = time(2000);
M.qjsMirrorIn(false);
const outOnly = time(2000);
M.qjsMirrorIn(true);
console.log(`PASS tick: ${base.toFixed(2)} us without a mirror, ${loaded.toFixed(1)} us with one 44100-frame mirror alive, ${outOnly.toFixed(1)} us with qjsMirrorIn(false); ${JSON.stringify(M.qjsStats())}`);
