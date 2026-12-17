/* wasm-so.mjs BRIDGE.js WASM: shish over WASI preview1 on wasm.so (qjs-modules) through phalanx's lib/wasm-bridge.js.
 * Prints [stdout, exit code] as JSON. Bun needs the N-API adapter: matrix/bin/qjs-run bun tests/wasm/wasm-so.mjs ...
 */
import * as wasm from 'wasm';
import { readFileSync } from 'fs';

const argv = process.argv.slice(process.argv.findIndex(a => a.endsWith('wasm-so.mjs')) + 1);
const { runWasi } = await import(argv[0]);
const r = runWasi(wasm, new Uint8Array(readFileSync(argv[1])), { args: ['shish', '-c', 'echo hello'] });
console.log(JSON.stringify([r.stdout, r.code]));
