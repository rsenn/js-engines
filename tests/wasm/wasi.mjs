/* wasi.mjs WASM [ARG...]: runs a WASI preview1 build of shish on node:wasi (Bun, node), exit status of the program.
 *   bun tests/wasm/wasi.mjs ~/Sources/shish/build/wasi/shish.wasm -c 'echo hello'
 */
import { WASI } from 'node:wasi';
import { readFileSync } from 'node:fs';

const [file, ...args] = process.argv.slice(process.argv.findIndex(a => a.endsWith('wasi.mjs')) + 1);
const wasi = new WASI({ version: 'preview1', args: ['shish', ...args], env: {}, preopens: { '/': '/' } });
const inst = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(file)), { wasi_snapshot_preview1: wasi.wasiImport });
process.exit(wasi.start(inst));
