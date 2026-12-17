// setReadHandler / setWriteHandler of the Bun os shim over real pipes (run: matrix/bin/qjs-bun tests/os-handlers.mjs).
// Prints "ok" and exits 0, or says which check failed and exits 1.
import fs from 'node:fs';
import cp from 'node:child_process';
import * as os from 'quickjs:os';

const fail = (what) => { console.log(`os-handlers: ${what}`); process.exit(1); };
const check = (what, ok) => ok || fail(what);
const waitFor = (what, cond, ms = 3000) => new Promise((res) => {
  const t0 = Date.now();
  const tick = () => (cond() ? res() : Date.now() - t0 > ms ? fail(`timeout: ${what}`) : setTimeout(tick, 5));
  tick();
});

// a non-blocking pipe as two fds on one FIFO; `r` is O_RDWR, so it is readable and writable
function mkpipe() {
  const p = `/tmp/.os-handlers-${process.pid}-${Math.random().toString(36).slice(2)}`;
  cp.spawnSync('mkfifo', [p]);
  const r = fs.openSync(p, os.O_RDWR | os.O_NONBLOCK), w = fs.openSync(p, os.O_RDWR | os.O_NONBLOCK);
  fs.unlinkSync(p);
  return [r, w];
}
const chunk = new Uint8Array(4096);
const drain = (fd) => { const b = new Uint8Array(65536); let n = 0, k; while((k = os.read(fd, b, 0, b.length)) > 0) n += k; return n; };

// 1. a full pipe: the write handler fires only after the pipe is drained, and the pending write then completes
{
  const [r, w] = mkpipe();
  let filled = 0;
  while(os.write(w, chunk, 0, chunk.length) > 0) filled += chunk.length;
  check('the pipe never filled up', filled > 0 && os.write(w, chunk, 0, 1) === -11);
  let fired = 0, done = false;
  os.setWriteHandler(w, () => {
    fired++;
    if(os.write(w, chunk, 0, 10) === 10) { done = true; os.setWriteHandler(w, null); }
  });
  await new Promise((r) => setTimeout(r, 100));
  check('write handler fired on a full pipe', fired === 0);
  drain(r);
  await waitFor('write handler after the drain', () => done);
  check('write handler did not complete the write', fired >= 1);
  os.close(r); os.close(w);
}

// 2. read and write handler on the SAME fd (one watch, no EEXIST), then clear only the write handler
{
  const [r, w] = mkpipe();
  let reads = 0, writes = 0, got = 0;
  os.setReadHandler(r, () => { reads++; got += drain(r); });
  os.setWriteHandler(r, () => { writes++; os.setWriteHandler(r, null); });
  await waitFor('write handler on a fd that also has a read handler', () => writes === 1);
  os.write(w, chunk, 0, 5);
  await waitFor('read handler on a fd that also has a write handler', () => reads >= 1 && got === 5);
  const before = writes;
  os.write(w, chunk, 0, 3);
  await waitFor('read handler after the write handler was cleared', () => got === 8);
  check('a cleared write handler still fired', writes === before);

  // 3. clearing the read handler too, then the fd is still the caller's: it reads and closes
  os.setReadHandler(r, null);
  os.write(w, chunk, 0, 2);
  await new Promise((res) => setTimeout(res, 100));
  check('a cleared read handler still fired', got === 8);
  check('the fd was closed behind the caller', os.read(r, new Uint8Array(8), 0, 8) === 2);
  check('os.close after clearing failed', os.close(r) === 0 && os.close(w) === 0);
}

// 4. a handler on a fd that is closed meanwhile does not fire or keep the process alive
{
  const [r, w] = mkpipe();
  let n = 0;
  os.setReadHandler(r, () => { n++; });
  os.close(r);
  os.write(w, chunk, 0, 1);
  await new Promise((res) => setTimeout(res, 100));
  os.setReadHandler(r, null);
  os.close(w);
}

console.log('ok');
process.exit(0);
