/* emsh.mjs DIR NAME [ARG...]: runs an Emscripten build of shish (DIR/NAME.js with DIR/NAME.wasm) on the engine's own
 * WebAssembly. Written for qjs-sm, qjs-v8 and qjs-jsc, runs on node as well.
 *
 *   qjs-sm tests/wasm/emsh.mjs ~/Sources/shish/build/emscripten-all shish -c 'echo hello'
 *
 * Emscripten's glue takes the node path when process.versions.node is set (the web path wants fetch), and V8 and JSC
 * finish an async WebAssembly.instantiate only when the host pumps the engine's tasks, which the runners do not: the
 * module is compiled synchronously through instantiateWasm instead. Exit status: the one of main().
 */
import { readFileSync } from 'fs';
import { createRequire } from 'module';

/* Bun and node have no require in an ES module; the glue wants it for fs, path and crypto */
globalThis.require ??= createRequire(import.meta.url);
const [dir, name, ...args] = process.argv.slice(process.argv.findIndex(a => a.endsWith('emsh.mjs')) + 1);
Object.defineProperty(process, 'versions', { value: { ...process.versions, node: '22.0.0' }, configurable: true });
let ready; const up = new Promise(r => (ready = r));
globalThis.Module = {
  /* synchronous compile: V8 and JSC finish an async WebAssembly.instantiate only when the host pumps the engine's tasks */
  instantiateWasm: (imports, receive) => {
    const mod = new WebAssembly.Module(new Uint8Array(readFileSync(`${dir}/${name}.wasm`, null)));
    receive(new WebAssembly.Instance(mod, imports), mod);
    return {};
  },
  onRuntimeInitialized: () => ready(),
  print: s => console.log(s),
  printErr: s => (process.stderr?.write ? process.stderr.write(s + '\n') : console.error(s)),
  quit: c => process.exit(c),
};
globalThis.__filename = `${dir}/${name}.js`; globalThis.__dirname = dir;
(0, eval)(readFileSync(`${dir}/${name}.js`, 'utf8'));
await Promise.race([up, new Promise((_, rej) => setTimeout(() => rej(new Error('runtime not ready')), 20000))]);
let rc = 1;
try { rc = Module.callMain(args) ?? 0; } catch(e) { console.error(e?.message ?? e); }
process.exit(rc);
