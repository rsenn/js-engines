// QuickJS `std` on Bun/Node/Deno: only what the qjs-* tests use (exit, gc, open, loadFile, getenv, puts, err)
import fs from 'node:fs';

export const exit = (code = 0) => (globalThis.Deno ? Deno.exit(code) : process.exit(code));
export const gc = () => globalThis.gc?.();
export const getenv = (k) => (globalThis.Deno ? Deno.env.get(k) : process.env[k]);
export const puts = (s) => process.stdout.write(String(s));
export const loadFile = (p) => {
  try { return fs.readFileSync(p, 'utf8'); } catch { return null; }
};

export function open(path, mode = 'r') {
  let fd;
  try { fd = fs.openSync(path, mode.replace('b', '').replace('+', mode.startsWith('r') ? '+' : mode[0] === 'w' ? '' : '+') || 'r'); } catch { return null; }
  return {
    puts: (s) => fs.writeSync(fd, String(s)),
    write: (buf, off = 0, len = buf.byteLength) => fs.writeSync(fd, new Uint8Array(buf), off, len),
    readAsString: () => fs.readFileSync(fd, 'utf8'),
    flush: () => {},
    close: () => { fs.closeSync(fd); return 0; },
  };
}

export const err = { puts: (s) => process.stderr.write(String(s)), flush() {} };
export const out = { puts, flush() {} };
export default { exit, gc, getenv, puts, loadFile, open, err, out };
