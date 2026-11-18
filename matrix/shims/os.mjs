// QuickJS `os` on Bun/Node/Deno: timers, sleep, a few fs calls; Worker is not provided (tests using it are skipped)
import fs from 'node:fs';

export const setTimeout = (fn, ms) => globalThis.setTimeout(fn, ms);
export const clearTimeout = (t) => globalThis.clearTimeout(t);
export const sleep = (ms) => { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms); };
export const sleepAsync = (ms) => new Promise((r) => globalThis.setTimeout(r, ms));
export const getpid = () => process.pid;
export const readdir = (p) => { try { return [['.', '..', ...fs.readdirSync(p)], 0]; } catch { return [[], -1]; } };
export const remove = (p) => { try { fs.unlinkSync(p); return 0; } catch { return -1; } };
export const S_IFMT = 0o170000, S_IFDIR = 0o040000;
export const stat = (p) => { try { const s = fs.statSync(p); return [{ mode: s.mode, size: s.size }, 0]; } catch { return [null, -1]; } };
export class Worker { constructor() { throw new Error('os.Worker is not available in the N-API matrix'); } }
export default { setTimeout, clearTimeout, sleep, sleepAsync, getpid, readdir, remove, S_IFMT, S_IFDIR, stat, Worker };
