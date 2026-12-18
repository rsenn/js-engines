// shish-web.wasm (wasi_tty build) through shish's own JS host, with scripted keys: prints `rc 0 "...echo hi..."` on success
//   <runner> tests/wasm/tty.mjs   (~/Sources/shish/web/wasi-host.js and build/wasi-tty/shish-web.wasm; ok on bun node qjsm qjs-sm qjs-v8 qjs-jsc; interactive: tests/wasm/shish-tty.mjs)
import { readFileSync } from 'fs';
import { createVfs, createHost, scriptedInput } from '/home/roman/Sources/shish/web/wasi-host.js';
const p = '/home/roman/Sources/shish/build/wasi-tty/shish-web.wasm';
const say = (...a) => console.log(...a);
let bytes = readFileSync(p);
bytes = new Uint8Array(bytes.buffer ?? bytes, bytes.byteOffset ?? 0, bytes.byteLength);
let mod;
try { mod = new WebAssembly.Module(bytes); say('compile ok, imports', WebAssembly.Module.imports(mod).length); } catch(e) { say('COMPILE FAIL', e.message); process.exit(1); }
const out = [];
try {
  const host = createHost({ vfs: createVfs({ '/etc/motd': 'hello\n' }), input: scriptedInput(['echo hi\n', '\x04']), onStdout: b => out.push(new TextDecoder().decode(b)), onStderr: b => out.push(new TextDecoder().decode(b)) });
  say('host ok');
  const inst = await host.spawn(mod, { args: ['shish', '-i'], tty: true });
  say('spawn ok');
  const rc = inst.start();
  say('rc', rc, JSON.stringify(out.join('')).slice(0, 160));
} catch(e) { say('RUN FAIL', e?.message ?? e, (e?.stack ?? '').split('\n').slice(0,3).join(' | ')); }
process.exit(0);
