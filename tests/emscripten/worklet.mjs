// Runs the worklet build of quickjs-sndobj.cpp in a bare context that looks like an AudioWorkletGlobalScope: no window,
// document, process, fetch, TextDecoder, setTimeout or require; the wasm bytes come in as Module.wasmBinary.
// usage: node worklet.mjs <em-sndobj-worklet.js>   (the .wasm next to it)
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';

const js = path.resolve(process.argv[2]);
const wasm = fs.readFileSync(js.replace(/\.js$/, '.wasm'));
const sandbox = { console };      // a vm context has the ECMAScript builtins and WebAssembly, nothing of the host
const ctx = vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(js, 'utf8') + '\nglobalThis.createQjs = createQjs;', ctx, { filename: js });
for (const g of ['window', 'document', 'process', 'fetch', 'TextDecoder', 'setTimeout', 'require'])
  if (vm.runInContext(`typeof ${g}`, ctx) !== 'undefined') throw Error(`the context still has ${g}`);

const M = await ctx.createQjs({ wasmBinary: wasm, print: console.log, printErr: console.log });
const so = M.qjsLoad('sndobj');
const ht = new so.HarmTable(4096, 1, 1);
const o = new so.Oscili(ht, 220, 0.5);
o.process();
const b = o.block();
let peak = 0;
for (const x of b) peak = Math.max(peak, Math.abs(x));
if (!(b.length === 256 && peak > 0.3)) throw Error('no signal in the worklet scope: peak ' + peak);
console.log('PASS (worklet-like scope) peak=' + peak.toFixed(3), JSON.stringify(M.qjsStats()));
