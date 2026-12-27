// shish (the wasi-tty build, build/wasi-tty/shish-web.wasm) on a real terminal: the JS host of shish (web/wasi-host.js) with
// the terminal as its input and output.
//   <runner> tests/wasm/shish-tty.mjs [--db=FILE] [-c CMD | ARGS...]      SHISH=dir (default ~/Sources/shish)
// --db=FILE keeps the file system in an SQLite file, see vfs-store-dbi.mjs, qjsm only: saved whenever the shell waits
// for a key and when it ends
// Runners: qjsm, qjs-sm, qjs-v8, qjs-jsc, qjs-bun (quickjs:os and misc), Node (node:fs and process.stdin).
// The host's tty is a line discipline written in JS, so the real terminal is raw and every key goes to the guest. The guest
// runs on the main thread and blocks, so there is no event loop to wait for keys: input is read non-blocking and polled
// every 5 ms, a changed window size is sent as the ESC [ 8 ; rows ; cols t report the host expects, and Ctrl-C while the
// guest computes (its interrupted() asks the host) is found by looking at the keys waiting on stdin. The file system is
// the host's in-memory VFS (empty without --db): `ls /`, `cat file` of the real file system need a VFS over it (TODO.md 22.8).
const home = (globalThis.process?.env ?? {}).HOME;
const shish = (globalThis.process?.env ?? {}).SHISH ?? `${home}/Sources/shish`;
const { createVfs, createHost } = await import(`${shish}/web/wasi-host.js`);

const enc = new TextEncoder();
const EMPTY = new Uint8Array(0);

// the terminal, over quickjs:os + misc (QuickJS runners and Bun's shim) or over node
async function terminal() {
  try {
    const os = await import('quickjs:os');
    const misc = await import('misc');
    const buf = new Uint8Array(4096);
    const tty = os.isatty(0) && os.isatty(1);
    let flags0 = null;
    return {
      tty,
      raw() {
        if(!tty) return;
        misc.ttySetRaw(0, false, true); /* raw, and ^C is the byte 3, no SIGINT */
        flags0 = misc.fcntl(0, misc.F_GETFL);
        misc.fcntl(0, misc.F_SETFL, flags0 | 0o4000);
      },
      restore() {
        if(flags0 !== null) misc.fcntl(0, misc.F_SETFL, flags0);
        if(tty) misc.ttySetRaw(0, true);
      },
      /* bytes (maybe none), or null at end of input */
      read() {
        const n = os.read(0, buf.buffer, 0, buf.length);
        return n > 0 ? buf.slice(0, n) : n === 0 ? null : EMPTY;
      },
      write(b) {
        for(let o = 0; o < b.length;) {
          const n = os.write(1, b.buffer, b.byteOffset + o, b.length - o);
          if(n > 0) o += n;
          else if(n === -11) os.sleep(1);
          else return;
        }
      },
      size: () => os.ttyGetWinSize(1) ?? [80, 24],
      sleep: (ms) => os.sleep(ms),
    };
  } catch(e) {
    const fs = await import('node:fs');
    const buf = Buffer.alloc(4096);
    const tty = process.stdin.isTTY && process.stdout.isTTY;
    return {
      tty,
      raw() { if(tty) process.stdin.setRawMode(true); },
      restore() { if(tty) process.stdin.setRawMode(false); },
      read() {
        try {
          const n = fs.readSync(0, buf, 0, buf.length, null);
          return n > 0 ? Uint8Array.from(buf.subarray(0, n)) : null;
        } catch(e) {
          if(e.code === 'EAGAIN') return EMPTY;
          if(e.code === 'EOF') return null;
          throw e;
        }
      },
      write(b) {
        for(let o = 0; o < b.length;) {
          try { o += fs.writeSync(1, b, o, b.length - o); } catch(e) { if(e.code !== 'EAGAIN') return; }
        }
      },
      size: () => [process.stdout.columns ?? 80, process.stdout.rows ?? 24],
      sleep: (ms) => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms),
    };
  }
}

const T = await terminal();
const q = []; /* keys read ahead */
let eof = false, intr = 0, size = T.size().join('x');
const report = () => {
  const [cols, rows] = T.size();
  size = `${cols}x${rows}`;
  return enc.encode(`\x1b[8;${rows};${cols}t`);
};
let sent = false;

// read what is waiting. busy: the guest is computing, so a Ctrl-C is the interrupt flag, not a key
function pump(busy) {
  for(;;) {
    let b = T.read();
    if(b === null) { eof = true; return; }
    if(!b.length) return;
    if(busy && b.includes(3)) { intr = 1; b = b.filter((x) => x !== 3); }
    if(b.length) q.push(b);
  }
}

const take = (max) => {
  const b = q[0];
  if(b.length <= max) return q.shift();
  q[0] = b.subarray(max);
  return b.slice(0, max);
};

const input = {
  read(max, ms) {
    const t0 = Date.now();
    for(;;) {
      if(!sent || T.size().join('x') !== size) { sent = true; return report(); }
      pump(false);
      if(q.length) return take(max);
      if(eof) return null;
      if(ms === 0 || (ms > 0 && Date.now() - t0 >= ms)) return EMPTY;
      T.sleep(5);
    }
  },
  ready(ms) {
    const t0 = Date.now();
    for(;;) {
      pump(false);
      if(q.length || eof || T.size().join('x') !== size) return true;
      if(ms === 0 || (ms > 0 && Date.now() - t0 >= ms)) return false;
      T.sleep(5);
    }
  },
  sleep(ms) {
    const t0 = Date.now();
    while(Date.now() - t0 < ms) {
      pump(true);
      if(intr) return true;
      T.sleep(Math.min(5, ms));
    }
    return false;
  },
  flag: {
    peek: () => (pump(true), intr !== 0),
    take: () => { pump(true); const v = intr !== 0; intr = 0; return v; },
    raise: () => { intr = 1; },
  },
};

const args = globalThis.scriptArgs?.slice(1) ?? process.argv.slice(2);
const db = args[0]?.startsWith('--db=') ? args.shift().slice(5) : null;
const store = db && (await (await import('./vfs-store-dbi.mjs')).dbiStore(db));
const vfs = createVfs({});
const snap = await store?.load();
if(snap) vfs.restore(snap);
const { readFileSync } = await import(globalThis.process?.versions?.node && !globalThis.Bun ? 'node:fs' : 'fs');
const wasm = readFileSync(`${shish}/build/wasi-tty/shish-web.wasm`);
const mod = new WebAssembly.Module(new Uint8Array(wasm.buffer ?? wasm, wasm.byteOffset ?? 0, wasm.byteLength));
const host = createHost({ vfs, onPersist: store?.save, input, onStdout: (b) => T.write(b), onStderr: (b) => T.write(b) });
const inst = await host.spawn(mod, { args: ['shish', ...(args.length ? args : ['-i'])], tty: T.tty, env: { PATH: '/bin', HOME: '/', PWD: '/', TERM: globalThis.process?.env?.TERM ?? 'xterm' } });
let rc = 1;
T.raw();
try {
  rc = inst.start();
} finally {
  T.restore();
  await store?.close();
}
globalThis.process ? process.exit(rc) : (await import('std')).exit(rc);
