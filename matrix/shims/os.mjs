// QuickJS `os` on Bun/Node/Deno, over node:fs and node:child_process. File descriptors are the real ones, so an fd from
// open() can be handed to exec() as a child's stdio. Calls return a negative errno (or [value, -errno]) as QuickJS does.
// Not provided: Worker.
import fs from 'node:fs';
import cp from 'node:child_process';
import tty from 'node:tty';
import { createRequire } from 'node:module';
import nodeOs from 'node:os';
import timers from 'node:timers';

const errno = (e) => -(nodeOs.constants.errno[e?.code] ?? 1);
const wrap = (fn) => (...a) => { try { return fn(...a) ?? 0; } catch(e) { return errno(e); } };
const pair = (fn) => (...a) => { try { return [fn(...a), 0]; } catch(e) { return [null, errno(e)]; } };

export const O_RDONLY = 0, O_WRONLY = 1, O_RDWR = 2, O_CREAT = 0o100, O_EXCL = 0o200, O_TRUNC = 0o1000, O_APPEND = 0o2000,
  O_NONBLOCK = 0o4000;
export const S_IFMT = 0o170000, S_IFIFO = 0o010000, S_IFCHR = 0o020000, S_IFDIR = 0o040000, S_IFBLK = 0o060000,
  S_IFREG = 0o100000, S_IFLNK = 0o120000, S_IFSOCK = 0o140000, S_ISGID = 0o2000, S_ISUID = 0o4000;
export const WNOHANG = 1, WUNTRACED = 2;
export const SIGHUP = 1, SIGINT = 2, SIGQUIT = 3, SIGILL = 4, SIGABRT = 6, SIGBUS = 7, SIGFPE = 8, SIGKILL = 9, SIGUSR1 = 10,
  SIGSEGV = 11, SIGUSR2 = 12, SIGPIPE = 13, SIGALRM = 14, SIGTERM = 15, SIGCHLD = 17, SIGCONT = 18, SIGSTOP = 19,
  SIGTSTP = 20, SIGTTIN = 21, SIGTTOU = 22, SIGWINCH = 28;
export const SEEK_SET = 0, SEEK_CUR = 1, SEEK_END = 2;
export const platform = process.platform === 'win32' ? 'win32' : process.platform;

const sigName = {};
for(const [n, v] of Object.entries(nodeOs.constants.signals)) sigName[v] ??= n;

// explicit read/write positions per fd, set by seek(): Node has no lseek
const pos = new Map();

export const open = wrap((path, flags = O_RDONLY, mode = 0o666) => fs.openSync(path, flags, mode));
export const close = wrap((fd) => { pos.delete(fd); fs.closeSync(fd); });
export const seek = (fd, off, whence = SEEK_SET) => {
  try {
    const base = whence === SEEK_END ? fs.fstatSync(fd).size : whence === SEEK_CUR ? (pos.get(fd) ?? 0) : 0;
    pos.set(fd, Number(off) + base);
    return pos.get(fd);
  } catch(e) { return errno(e); }
};
const view = (buf, off, len) => new Uint8Array(buf.buffer ?? buf, (buf.byteOffset ?? 0) + off, len);
export const read = (fd, buf, off = 0, len = buf.byteLength - off) => {
  try {
    const n = fs.readSync(fd, view(buf, off, len), 0, len, pos.get(fd) ?? null);
    if(pos.has(fd)) pos.set(fd, pos.get(fd) + n);
    return n;
  } catch(e) { return errno(e); }
};
export const write = (fd, buf, off = 0, len = buf.byteLength - off) => {
  try {
    const n = fs.writeSync(fd, view(buf, off, len), 0, len, pos.get(fd) ?? null);
    if(pos.has(fd)) pos.set(fd, pos.get(fd) + n);
    return n;
  } catch(e) { return errno(e); }
};
export const mkdir = wrap((p, mode = 0o777) => fs.mkdirSync(p, mode));
export const remove = wrap((p) => {
  try { fs.unlinkSync(p); } catch(e) { if(e.code === 'EISDIR' || e.code === 'EPERM') fs.rmdirSync(p); else throw e; }
});
export const rename = wrap((a, b) => fs.renameSync(a, b));
export const symlink = wrap((target, path) => fs.symlinkSync(target, path));
export const readlink = pair((p) => fs.readlinkSync(p));
export const realpath = pair((p) => fs.realpathSync(p));
export const getcwd = pair(() => process.cwd());
export const chdir = wrap((p) => process.chdir(p));
export const readdir = pair((p) => ['.', '..', ...fs.readdirSync(p)]);
export const utimes = wrap((p, a, m) => fs.utimesSync(p, a / 1000, m / 1000));

const st = (s) => ({ dev: s.dev, ino: s.ino, mode: s.mode, nlink: s.nlink, uid: s.uid, gid: s.gid, rdev: s.rdev, size: s.size,
  blocks: s.blocks, atime: s.atimeMs, mtime: s.mtimeMs, ctime: s.ctimeMs });
export const stat = pair((p) => st(fs.statSync(p)));
export const lstat = pair((p) => st(fs.lstatSync(p)));

export const getpid = () => process.pid;
export const kill = wrap((pid, sig) => process.kill(pid, sig));
export const isatty = (fd) => tty.isatty(fd);
export const ttyGetWinSize = (fd) => {
  if(!tty.isatty(fd)) return null;
  const s = fd === 0 ? process.stdin : fd === 1 ? process.stdout : process.stderr;
  return s.columns ? [s.columns, s.rows] : null;
};
export const ttySetRaw = (fd) => process.stdin.setRawMode?.(true);

// node:timers, not the global: a QuickJS library (timers.js) may replace the global with a version built on this os
export const setTimeout = (fn, ms) => timers.setTimeout(fn, ms);
export const clearTimeout = (t) => timers.clearTimeout(t);
export const sleep = (ms) => { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms); };
export const sleepAsync = (ms) => new Promise((r) => timers.setTimeout(r, ms));

// signal(sig, handler): a function installs it, `undefined` ignores the signal, `null` restores the default
const handlers = new Map();
export function signal(sig, fn) {
  const name = sigName[sig];
  if(!name) return;
  try {
    const old = handlers.get(sig);
    if(old) process.off(name, old);
    handlers.delete(sig);
    if(fn !== null) {
      const h = fn === undefined ? () => {} : () => fn();
      handlers.set(sig, h);
      process.on(name, h);
    }
  } catch {}
}

// exec(args, { block = true, stdin, stdout, stderr, cwd, env, usePath = true }): a blocking call returns the exit status,
// otherwise the pid, whose status waitpid() reports after the exit event
const children = new Map();
export function exec(args, o = {}) {
  const [file, ...rest] = args;
  const stdio = ['stdin', 'stdout', 'stderr'].map((k, i) => (o[k] === undefined ? 'inherit' : o[k]));
  const opts = { stdio, cwd: o.cwd, env: o.env ?? process.env, argv0: args[0] };
  if(o.block === false) {
    const c = cp.spawn(o.file ?? file, rest, opts);
    const rec = { done: false, status: 0 };
    children.set(c.pid, rec);
    c.on('error', () => { rec.done = true; rec.status = 127 << 8; });
    c.on('exit', (code, sig) => { rec.done = true; rec.status = sig ? sigNum(sig) : (code ?? 0) << 8; });
    return c.pid;
  }
  const r = cp.spawnSync(o.file ?? file, rest, opts);
  if(r.error) return -(nodeOs.constants.errno[r.error.code] ?? 1);
  return r.status ?? -sigNum(r.signal);
}
const sigNum = (n) => nodeOs.constants.signals[n] ?? 1;

// waitpid(pid, flags): [pid, status] once exited, [0, 0] while running with WNOHANG; a blocking wait polls /proc, since
// the exit event cannot fire while the thread is blocked
export function waitpid(pid, flags = 0) {
  const rec = children.get(pid);
  if(!rec) return [-1, 0];
  if(!rec.done && !(flags & WNOHANG)) {
    for(let i = 0; i < 6000 && !rec.done; i++) {
      let z = true;
      try { z = /\) Z/.test(fs.readFileSync(`/proc/${pid}/stat`, 'latin1')); } catch {}
      if(z) { rec.done = true; rec.status ||= SIGKILL; break; }
      sleep(10);
    }
  }
  if(!rec.done) return [0, 0];
  children.delete(pid);
  return [pid, rec.status];
}

// pipe(): [read, write] fds of an anonymous pipe, made by the adapter (Node has no pipe())
export const pipe = () => adapter.fdPipe();
export const dup2 = () => -1;

// setReadHandler(fd, fn | null) and setWriteHandler(fd, fn | null, flags): the handler runs on the event loop while the
// fd is readable (writable) and does its own read() (write()), as in QuickJS. Readiness comes from the adapter's watcher
// thread (qjs-napi.node fdWatch: poll(2), one entry per fd), because Bun gives a net.Socket made from an fd no handle to
// poll. One record {readFn, writeFn} per fd, so both directions share the single watch; clearing one leaves the other.
// The fd stays the caller's: nothing here closes it. `flags` is accepted and ignored (QuickJS defines none); a fd found
// invalid (closed behind our back) drops its handlers instead of firing them.
const adapter = createRequire(import.meta.url)('@ADAPTER@');
const watched = new Map();
let inited = false;
function setHandler(fd, which, fn) {
  if(!inited) {
    adapter.fdInit((fd, ready) => {
      const rec = watched.get(fd);
      if(!rec) return;
      if(ready & 4) { watched.delete(fd); adapter.fdWatch(fd, 0); return; }
      if(ready & 1) rec.readFn?.();
      if(ready & 2) watched.get(fd)?.writeFn?.();
    });
    inited = true;
  }
  const rec = watched.get(fd) ?? { readFn: null, writeFn: null };
  rec[which] = typeof fn === 'function' ? fn : null;
  const mask = (rec.readFn ? 1 : 0) | (rec.writeFn ? 2 : 0);
  if(mask) watched.set(fd, rec);
  else watched.delete(fd);
  adapter.fdWatch(fd, mask);
}
export const setReadHandler = (fd, fn) => setHandler(fd, 'readFn', fn);
export const setWriteHandler = (fd, fn, flags) => setHandler(fd, 'writeFn', fn);

export class Worker { constructor() { throw new Error('os.Worker is not available in the N-API matrix'); } }
export default { O_RDONLY, O_WRONLY, O_RDWR, O_CREAT, O_EXCL, O_TRUNC, O_APPEND, O_NONBLOCK, S_IFMT, S_IFIFO, S_IFCHR,
  S_IFDIR, S_IFBLK, S_IFREG, S_IFLNK, S_IFSOCK, S_ISGID, S_ISUID, WNOHANG, WUNTRACED, SIGHUP, SIGINT, SIGQUIT, SIGILL,
  SIGABRT, SIGBUS, SIGFPE, SIGKILL, SIGUSR1, SIGSEGV, SIGUSR2, SIGPIPE, SIGALRM, SIGTERM, SIGCHLD, SIGCONT, SIGSTOP,
  SIGTSTP, SIGTTIN, SIGTTOU, SIGWINCH, SEEK_SET, SEEK_CUR, SEEK_END, platform, open, close, seek, read, write, mkdir,
  remove, rename, symlink, readlink, realpath, getcwd, chdir, readdir, utimes, stat, lstat, getpid, kill, isatty,
  ttyGetWinSize, ttySetRaw, setTimeout, clearTimeout, sleep, sleepAsync, signal, exec, waitpid, pipe, dup2,
  setReadHandler, setWriteHandler, Worker };
