// QuickJS `std` on Bun/Node/Deno, over node:fs and node:child_process: process control, environment, FILE objects
// (open, fdopen, popen, in/out/err) and loadFile. A FILE keeps its own position, since Node has no lseek.
import fs from 'node:fs';
import { Buffer } from 'node:buffer';
import nodeOs from 'node:os';
import cp from 'node:child_process';

export const SEEK_SET = 0, SEEK_CUR = 1, SEEK_END = 2;
export const exit = (code = 0) => (globalThis.Deno ? Deno.exit(code) : process.exit(code));
export const gc = () => globalThis.gc?.();
export const getenv = (k) => (globalThis.Deno ? Deno.env.get(k) : process.env[k]);
export const setenv = (k, v) => { process.env[k] = String(v); };
export const unsetenv = (k) => { delete process.env[k]; };
export const getenviron = () => ({ ...process.env });
export const loadFile = (p) => {
  try { return fs.readFileSync(p, 'utf8'); } catch { return null; }
};

const enc = new TextEncoder(), dec = new TextDecoder();

// write all of `bytes` to fd at `pos` (null: the kernel offset), retrying a full non-blocking pipe
function writeAll(fd, bytes, pos) {
  for(let off = 0; off < bytes.length;) {
    try {
      off += fs.writeSync(fd, bytes, off, bytes.length - off, pos === null ? null : pos + off);
    } catch(e) {
      if(e.code !== 'EAGAIN') throw e;
      Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 2);
    }
  }
}

function fmt(f, args) {
  let i = 0;
  return String(f).replace(/%([-+ 0#]*)(\d+)?(?:\.(\d+))?([sdifxXoeEgGc%])/g, (m, fl, w, p, c) => {
    if(c === '%') return '%';
    const v = args[i++];
    let s = c === 's' ? String(v) : c === 'c' ? String.fromCharCode(v)
      : c === 'x' ? (v >>> 0).toString(16) : c === 'X' ? (v >>> 0).toString(16).toUpperCase() : c === 'o' ? (v >>> 0).toString(8)
      : c === 'd' || c === 'i' ? String(Math.trunc(+v)) : /[eE]/.test(c) ? (+v).toExponential(p === undefined ? 6 : +p)
      : p === undefined ? String(+v) : (+v).toFixed(+p);
    if(c === 's' && p !== undefined) s = s.slice(0, +p);
    if(w) s = fl.includes('-') ? s.padEnd(+w) : s.padStart(+w, fl.includes('0') && c !== 's' ? '0' : ' ');
    return s;
  });
}

// FILE over an fd: `pos` is the file offset of the next read or write, null for a pipe or tty
class File {
  #fd; #pos; #rbuf = new Uint8Array(0); #rpos = 0; #eof = false; #own; #append; #close;
  constructor(fd, mode = 'r', own = true, close) {
    this.#fd = fd;
    this.#own = own;
    this.#close = close;
    this.#append = mode.includes('a');
    let regular = false;
    try { regular = fs.fstatSync(fd).isFile(); } catch {}
    this.#pos = regular && !this.#append ? 0 : null;
    if(regular && this.#append) this.#pos = null;
  }
  #fill() {
    if(this.#rpos < this.#rbuf.length) return true;
    const b = new Uint8Array(65536);
    let n = 0;
    for(;;) {
      try { n = fs.readSync(this.#fd, b, 0, b.length, this.#pos); break; } catch(e) {
        if(e.code === 'EAGAIN') { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 2); continue; }
        if(e.code === 'EOF') break;
        throw e;
      }
    }
    if(this.#pos !== null) this.#pos += n;
    this.#rbuf = b.subarray(0, n);
    this.#rpos = 0;
    if(!n) this.#eof = true;
    return n > 0;
  }
  #unread() {
    if(this.#pos !== null) this.#pos -= this.#rbuf.length - this.#rpos;
    this.#rbuf = new Uint8Array(0);
    this.#rpos = 0;
  }
  fileno() { return this.#fd; }
  eof() { return this.#eof ? 1 : 0; }
  error() { return false; }
  flush() {}
  setvbuf() {}
  tell() { return this.#pos === null ? -1 : this.#pos - (this.#rbuf.length - this.#rpos); }
  tello() { return BigInt(this.tell()); }
  seek(off, whence = SEEK_SET) {
    if(this.#pos === null) return -29;
    const cur = this.tell();
    this.#rbuf = new Uint8Array(0);
    this.#rpos = 0;
    this.#eof = false;
    this.#pos = Number(off) + (whence === SEEK_END ? fs.fstatSync(this.#fd).size : whence === SEEK_CUR ? cur : 0);
    return 0;
  }
  seeko(off, whence) { return this.seek(Number(off), whence); }
  read(buf, off = 0, len = buf.byteLength - off) {
    const out = new Uint8Array(buf.buffer ?? buf, (buf.byteOffset ?? 0) + off, len);
    let n = 0;
    while(n < len && this.#fill()) {
      const k = Math.min(len - n, this.#rbuf.length - this.#rpos);
      out.set(this.#rbuf.subarray(this.#rpos, this.#rpos + k), n);
      this.#rpos += k;
      n += k;
    }
    return n;
  }
  write(buf, off = 0, len = buf.byteLength - off) {
    this.#unread();
    const b = new Uint8Array(buf.buffer ?? buf, (buf.byteOffset ?? 0) + off, len);
    writeAll(this.#fd, b, this.#pos);
    if(this.#pos !== null) this.#pos += len;
    return len;
  }
  puts(s) { this.write(enc.encode(String(s))); }
  printf(f, ...a) { this.puts(fmt(f, a)); }
  putByte(c) { this.write(Uint8Array.of(c)); return 1; }
  getByte() { return this.#fill() ? this.#rbuf[this.#rpos++] : -1; }
  getline() {
    const parts = [];
    for(;;) {
      if(!this.#fill()) return parts.length ? dec.decode(Buffer.concat(parts)) : null;
      const i = this.#rbuf.indexOf(10, this.#rpos);
      if(i >= 0) {
        parts.push(this.#rbuf.subarray(this.#rpos, i));
        this.#rpos = i + 1;
        return dec.decode(Buffer.concat(parts));
      }
      parts.push(this.#rbuf.subarray(this.#rpos));
      this.#rpos = this.#rbuf.length;
    }
  }
  readAsArrayBuffer(max = Infinity) {
    const parts = [];
    let n = 0;
    while(n < max && this.#fill()) {
      const k = Math.min(max - n, this.#rbuf.length - this.#rpos);
      parts.push(this.#rbuf.slice(this.#rpos, this.#rpos + k));
      this.#rpos += k;
      n += k;
    }
    const b = new Uint8Array(n);
    let o = 0;
    for(const p of parts) { b.set(p, o); o += p.length; }
    return b.buffer;
  }
  readAsString(max) { return dec.decode(this.readAsArrayBuffer(max)); }
  close() {
    if(this.#close) return this.#close();
    if(this.#own) try { fs.closeSync(this.#fd); } catch { return -9; }
    return 0;
  }
}

const flagsOf = (mode) => {
  const plus = mode.includes('+');
  return mode[0] === 'w' ? (plus ? 'w+' : 'w') : mode[0] === 'a' ? (plus ? 'a+' : 'a') : plus ? 'r+' : 'r';
};

export function open(path, mode = 'r') {
  let fd;
  try { fd = fs.openSync(path, flagsOf(mode)); } catch { return null; }
  return new File(fd, mode);
}
export const fdopen = (fd, mode = 'r') => new File(fd, mode, false);
export const tmpfile = () => {
  const p = `${process.env.TMPDIR ?? '/tmp'}/.qjs-tmp-${process.pid}-${Math.random().toString(36).slice(2)}`;
  const fd = fs.openSync(p, 'w+');
  fs.unlinkSync(p);
  return new File(fd, 'w+');
};

// popen: the command runs to completion first ('r'), or when the FILE is closed ('w'); close() returns the wait status
export function popen(cmd, mode = 'r') {
  if(mode[0] === 'r') {
    const r = cp.spawnSync('/bin/sh', ['-c', cmd], { stdio: ['inherit', 'pipe', 'inherit'], maxBuffer: 1 << 30 });
    const f = tmpfile();
    f.write(r.stdout ?? new Uint8Array(0));
    f.seek(0, SEEK_SET);
    const status = r.signal ? (cp.constants?.signals?.[r.signal] ?? 9) : (r.status ?? 0) << 8;
    f.close = () => status;
    return f;
  }
  const f = tmpfile();
  const real = f.close.bind(f);
  f.close = () => {
    const n = f.tell();
    f.seek(0, SEEK_SET);
    const data = new Uint8Array(f.readAsArrayBuffer());
    real();
    return (cp.spawnSync('/bin/sh', ['-c', cmd], { input: data, stdio: ['pipe', 'inherit', 'inherit'] }).status ?? 0) << 8;
  };
  return f;
}

export const out = new File(1, 'w', false);
export const err = new File(2, 'w', false);
const stdin = new File(0, 'r', false);
export { stdin as in };
export const puts = (s) => out.puts(s);
export const printf = (f, ...a) => out.puts(fmt(f, a));
export const sprintf = (f, ...a) => fmt(f, a);
export const parseExtJSON = (s) => JSON.parse(s);
export const strerror = (n) => `errno ${n}`;
// std.Error: the errno constants (EINVAL, ENOENT, ...) that std functions return negated
const StdError = { ...nodeOs.constants.errno, strerror };
export { StdError as Error };
export const evalScript = (s) => (0, eval)(s);
export const loadScript = (p) => (0, eval)(fs.readFileSync(p, 'utf8'));
export default { SEEK_SET, SEEK_CUR, SEEK_END, exit, gc, getenv, setenv, unsetenv, getenviron, loadFile, open, fdopen, tmpfile,
  popen, out, err, in: stdin, Error: StdError, puts, printf, sprintf, parseExtJSON, strerror, evalScript, loadScript };
