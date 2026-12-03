// qjs-sound's quickjs-stk.cpp (unmodified) compiled to WASM by qjs-api-wrap/emscripten.mk, run under node.
// usage: node --expose-gc stk.mjs <em-stk.js>
import { createRequire } from 'node:module';
import path from 'node:path';

const require = createRequire(import.meta.url);
const M = await require(path.resolve(process.argv[2]))();
const stk = M.qjsLoad('stk');

function assert(b, str) {
  if (!b) throw Error('assertion failed: ' + str);
}
const tag = (o) => Object.prototype.toString.call(o);
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

const s = new stk.SineWave(44100, 1);
assert(tag(s) === '[object SineWave]', 'SineWave tag');
s.tick(0);
let sum = 0;
for (let i = 0; i < 64; i++) sum += Math.abs(s.tick(0));
assert(sum > 0 && typeof s.tick(0) === 'number', 'SineWave.tick');

const e = new stk.Echo(0.3);
assert(tag(e) === '[object Echo]' && typeof e.tick(0.1) === 'number', 'Echo');
assert(tag(new stk.BiQuad()) === '[object BiQuad]', 'BiQuad');

// StkFrames: copy in/out, and the zero-copy `buffer` view of C memory
const f = new stk.StkFrames(4, 1);
f.fromFloat32(new Float32Array([0.5, 0.25, 0.125, 1]));
const f32 = f.toFloat32();
assert(tag(f32) === '[object Float32Array]' && same(Array.from(f32), [0.5, 0.25, 0.125, 1]), 'toFloat32 round trip');
const src = new stk.StkFrames(4, 1);
src.fromFloat32(new Float32Array([0.25, 0.5, 0.75, 1]));
const dst = new stk.StkFrames(4, 2);
dst.setChannel(1, src, 0);
assert(same(Array.from(dst.toFloat32()).filter((v, i) => i % 2 == 1), [0.25, 0.5, 0.75, 1]), 'setChannel');
let err;
try { f.setChannel(0, [0.1, 0.2, 0.3, 0.4], 0); } catch (x) { err = x; }
assert(err instanceof TypeError, 'setChannel rejects a non-StkFrames');
const g = new stk.StkFrames(4, 1);
g.fromFloat32(new Float32Array([0, 1, 2, 3]));
assert(Math.abs(g.interpolate(1.5) - 1.5) < 1e-6, 'interpolate');

const view = f.sampleType === 'f64' ? new Float64Array(f.buffer) : new Float32Array(f.buffer);
assert(view.length === 4 && view[0] === 0.5, 'buffer view ' + Array.from(view));
f.fromFloat32(new Float32Array([9, 8, 7, 6]));
assert(view[0] === 9, 'the view shows the frames after a call');
view[1] = 42; assert(f.toFloat32()[1] === 42, 'JS write reaches the frames');

// the same memory asked for again is the same ArrayBuffer: no mirror per access
const m0 = M.qjsStats().mirrors;
for (let i = 0; i < 100; i++) assert(f.buffer === f.buffer, 'buffer identity');
assert(M.qjsStats().mirrors === m0, 'repeated .buffer adds no mirrors');

// copies that hand a malloc'd block over to JS (toFloat32) are plain ArrayBuffers: no mirror either
for (let i = 0; i < 100; i++) f.toFloat32();
assert(M.qjsStats().mirrors === m0, 'toFloat32 adds no mirrors');

globalThis.gc?.();
await new Promise((r) => setTimeout(r, 50));
console.log('PASS');
