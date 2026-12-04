// QuickJS C API on the JS engine of an Emscripten host (browser, AudioWorklet, node): the JS half.
// Linked with `--js-library emscripten-qjs-lib.js`; the C++ half is emscripten-qjs-wrap.cpp.
//
// No window, document, fetch or TextDecoder is used, so this runs in an AudioWorkletGlobalScope.
//
// A JSValue is a 64-bit NaN-boxed value (wasm32, quickjs.h JS_NAN_BOXING). Numbers, booleans, null
// and undefined are unboxed. A string, symbol, bigint or object is a pointer to a Box in linear
// memory (refcount at ptr-4, as the header's inline JS_DupValue/JS_FreeValue expect) whose first
// word is the handle of the real JS value in the table H below.
//
// Every library function takes pointers to JSValue (never a JSValue itself: an i64 reaches JS as a
// BigInt) and writes a result through an `out` pointer. Memory views are read fresh on every access.

addToLibrary({
  $QJS__deps: ['malloc', 'free', '$UTF8ToString', '$stringToUTF8', '$lengthBytesUTF8'],
  $QJS__postset: "Module['qjsLoad'] = QJS.load; Module['qjsStats'] = QJS.stats; Module['qjsMirrorIn'] = (on) => { QJS.mirrorIn = !!on; };",
  $QJS: {
    H: [undefined],            // handle table, slot 0 unused
    F: [],                     // free slots of H
    A: [undefined],            // atom table: property key (string, number or symbol) by index
    AM: new Map(),
    OPQ: new WeakMap(),        // class instance -> { id, p }: class id and opaque pointer
    HINT: new Set(),           // pointers announced by qjs_mirror_hint, consumed by the next qjs_new_extbuf
    DIRTY: new Set(),          // hinted mirrors touched by the running C call, synced on leave
    MIR: [],                   // mirrors: ArrayBuffers that show C memory handed to JS, { w: WeakRef(ab), ptr, len, snap }
    DEFP: new WeakMap(),       // constructor function -> its default prototype object (see qjs_get)
    PST: new WeakMap(),        // promise -> { s: 0 pending / 1 fulfilled / 2 rejected, v } for promises made by JS_NewPromiseCapability
    dead: [],                  // see rel()
    MBY: new Map(),            // C address -> the live mirror there: asking for the same memory again returns the same ArrayBuffer
    EXT: new WeakMap(),        // mirrored ArrayBuffer -> { ptr, len }
    kinds: new Map(),
    exc: undefined, has: false,
    cur: '',                   // string of the last qjs_tostr*, read by qjs_tostr_write
    depth: 0, shadows: [],
    f64: null,                 // typed arrays are made in init(): a library object literal is serialized, an array would become {}
    u32: null,
    fin: null, extfin: null,

    init() {
      if (QJS.fin) return;                    // once: a second Module.qjsLoad must keep the registries of the first
      QJS.H = [undefined];                    // slot 0 stays unused (a serialized `[undefined]` in the $QJS literal comes out empty)
      QJS.f64 = new Float64Array(1);
      QJS.u32 = new Uint32Array(QJS.f64.buffer);
      // the held value never references the target, so collection stays possible
      QJS.fin = new FinalizationRegistry((r) => { if (r.p) { const p = r.p; r.p = 0; QJS.nfin++; QJS.enter(); wasmExports['qjs_finalize'](r.id, p); QJS.leave(); } });
      QJS.extfin = new FinalizationRegistry((h) => { if (QJS.MBY.get(h.ptr) === h.m) QJS.MBY.delete(h.ptr); QJS.enter(); wasmExports['qjs_ext_free'](h.rec); QJS.leave(); });
    },

    // Module.qjsLoad('name'): the exports object of a linked module (QJS_MODULE_LIST)
    load(name) {
      const n = lengthBytesUTF8(name) + 1, np = _malloc(n), out = _malloc(8);
      stringToUTF8(name, np, n);
      QJS.enter();
      wasmExports['qjs_load_module'](np, out);
      const exc = HEAP32[(out >> 2) + 1] === 6, r = QJS.rd(out);
      QJS.rel(out);
      QJS.leave();
      _free(np); _free(out);
      if (exc) throw QJS.has ? QJS.takeexc() : new Error('module load failed');
      return r;
    },

    nfin: 0,
    // live handles, finalizers run, mirrored buffers: a leak check from a test
    stats() { return { handles: QJS.H.length - QJS.F.length - 1, finalized: QJS.nfin, mirrors: QJS.MIR.filter((m) => m.w.deref()).length, atoms: QJS.A.length - 1 }; },

    put(v) { const h = QJS.F.length ? QJS.F.pop() : QJS.H.length; QJS.H[h] = v; return h; },
    drop(h) { QJS.H[h] = undefined; QJS.F.push(h); },

    // ---- JSValue in memory <-> JS value
    // read a JSValue (borrowed)
    rd(p) {
      const lo = HEAPU32[p >> 2], tag = HEAP32[(p >> 2) + 1];
      switch (tag) {
        case 0: return lo | 0;
        case 1: return lo !== 0;
        case 2: return null;
        case 3: return undefined;
        case 4: return undefined;
        case 6: return undefined;
        case -1: case -7: case -8: case -9: return QJS.H[HEAP32[lo >> 2]];
      }
      QJS.u32[0] = lo;
      QJS.u32[1] = (tag + 0x7ff8000a) >>> 0;
      return QJS.f64[0];
    },
    tagof(p) { return HEAP32[(p >> 2) + 1]; },
    // write a JSValue holding a new reference
    wr(p, v) {
      let lo = 0, hi = 3;
      switch (typeof v) {
        case 'undefined': break;
        case 'boolean': lo = v ? 1 : 0; hi = 1; break;
        case 'number':
          if ((v | 0) === v && !Object.is(v, -0)) { lo = v; hi = 0; }
          else if (v !== v) { lo = 0; hi = (0x7ff80000 - 0x7ff8000a) >>> 0; }
          else { QJS.f64[0] = v; lo = QJS.u32[0]; hi = (QJS.u32[1] - 0x7ff8000a) >>> 0; }
          break;
        case 'string': case 'symbol': case 'bigint': case 'object': case 'function': {
          if (v === null) { hi = 2; break; }
          const b = _malloc(24);
          HEAP32[b >> 2] = 0; HEAP32[(b >> 2) + 1] = 1; HEAP32[(b >> 2) + 2] = QJS.put(v);
          HEAP32[(b >> 2) + 3] = 0; HEAP32[(b >> 2) + 4] = 0; HEAP32[(b >> 2) + 5] = 0;
          lo = b + 8;
          hi = typeof v === 'string' ? -7 : typeof v === 'symbol' ? -8 : typeof v === 'bigint' ? -9 : -1;
          break;
        }
      }
      HEAPU32[p >> 2] = lo >>> 0; HEAPU32[(p >> 2) + 1] = hi >>> 0;
    },
    wrexc(p) { HEAPU32[p >> 2] = 0; HEAPU32[(p >> 2) + 1] = 6; },
    // drop the reference a JSValue in memory holds (JS_FreeValue)
    rel(p) {
      const tag = HEAP32[(p >> 2) + 1];
      if (tag === -1 || tag === -7 || tag === -8 || tag === -9) {
        const lo = HEAPU32[p >> 2];
        if (--HEAP32[(lo - 4) >> 2] <= 0) {
          // C code reads a value after freeing the reference it got when another reference still keeps the object alive
          // (qjs-modules deep.c does); here the box would be gone, so inside a C call it is released when the call returns
          if (QJS.depth > 0) { if (!HEAP32[(lo - 8) >> 2]) { HEAP32[(lo - 8) >> 2] = 1; QJS.dead.push(lo); } }
          else QJS.kill(lo);
        }
      }
    },
    kill(lo) {
      if (HEAP32[(lo + 4) >> 2] === 0) QJS.drop(HEAP32[lo >> 2]);
      _free(lo - 8);
    },
    // boxes whose last reference was dropped during the outermost C call: freed when it returns, unless C took a new one
    drain() {
      const d = QJS.dead; QJS.dead = [];
      for (const lo of d) {
        if (HEAP32[(lo - 4) >> 2] > 0) HEAP32[(lo - 8) >> 2] = 0;
        else QJS.kill(lo);
      }
    },

    // ---- exceptions
    setexc(e) { QJS.exc = e; QJS.has = true; },
    takeexc() { const e = QJS.exc; QJS.exc = undefined; QJS.has = false; return e; },
    // run f(); an exception becomes the pending one and the result -1 (JS_EXCEPTION for the caller)
    guard(f) { try { return f(); } catch (e) { QJS.setexc(e); return undefined; } },
    mkerr(kind, msg) {
      const C = [TypeError, RangeError, Error, SyntaxError, ReferenceError, Error][kind] || Error;
      const e = new C(msg);
      if (kind === 5) e.name = 'InternalError';
      return e;
    },

    // entering C from JS: what JS wrote into a mirrored ArrayBuffer since the last sync goes to C memory (word-wise compare with the
    // snapshot; Module.qjsMirrorIn(false) skips this direction: JS writes into a mirror then never reach C);
    // hinted mirrors (qjs_mirror_hint) are left to qjs_mirror_touch
    mirrorIn: true,
    pull(m, ab) {
      const w = m.len >> 2, cur = new Uint32Array(ab, 0, w), snap = m.snap32;
      for (let i = 0; i < w; i++) {
        if (cur[i] === snap[i]) continue;
        const j = i << 2, c8 = new Uint8Array(ab, j, 4);
        for (let k = 0; k < 4; k++) { HEAPU8[m.ptr + j + k] = c8[k]; m.snap[j + k] = c8[k]; }
      }
      for (let i = w << 2; i < m.len; i++) { const c = new Uint8Array(ab)[i]; if (c !== m.snap[i]) { HEAPU8[m.ptr + i] = c; m.snap[i] = c; } }
    },
    enter() {
      if (QJS.depth++ > 0) return;
      const live = [];
      for (const m of QJS.MIR) {
        const ab = m.w.deref();
        if (!ab) continue;                         // collected: its finalizer frees the C side
        live.push(m);
        if (!QJS.mirrorIn || m.hinted) continue;
        QJS.pull(m, ab);
      }
      QJS.MIR = live;
    },
    // leaving the outermost C call: C memory goes to the mirrors, the shadows of JS ArrayBuffers are copied back and freed
    leave() {
      if (--QJS.depth > 0) return;
      QJS.drain();
      wasmExports['qjs_drain']();
      for (const m of QJS.MIR) {
        if (m.hinted && !QJS.DIRTY.has(m)) continue;   // C never touched it in this call
        const ab = m.w.deref();
        if (!ab) continue;
        const mem = HEAPU8.subarray(m.ptr, m.ptr + m.len);
        new Uint8Array(ab).set(mem);
        m.snap.set(mem);
      }
      QJS.DIRTY.clear();
      const s = QJS.shadows; QJS.shadows = [];
      for (const sh of s) { new Uint8Array(sh.ab).set(HEAPU8.subarray(sh.ptr, sh.ptr + sh.len)); _free(sh.ptr); }
    },

    // a JS function that dispatches to C function record `rec`
    mkfn(rec, name, length, ctor) {
      const call = (self, nt, args) => {
        const n = args.length, blk = _malloc(8 * (n + 2));
        QJS.enter();
        QJS.wr(blk, nt !== undefined ? nt : self);
        for (let i = 0; i < n; i++) QJS.wr(blk + 8 * (i + 1), args[i]);
        const out = blk + 8 * (n + 1);
        QJS.curf = f;
        wasmExports['qjs_dispatch'](rec, nt !== undefined ? 1 : 0, n, blk, out);
        const exc = HEAP32[(out >> 2) + 1] === 6;
        const r = QJS.rd(out);
        QJS.rel(out);
        for (let i = 0; i <= n; i++) QJS.rel(blk + 8 * i);
        _free(blk);
        QJS.leave();
        if (exc) throw QJS.has ? QJS.takeexc() : new Error('native function failed');
        return r;
      };
      let f;
      if (ctor) { f = function (...a) { return call(this, new.target, a); }; QJS.DEFP.set(f, f.prototype); }
      else f = ({ [name || 'f'](...a) { return call(this, undefined, a); } })[name || 'f'];
      Object.defineProperty(f, 'length', { value: length, configurable: true });
      Object.defineProperty(f, 'name', { value: name || '', configurable: true });
      return f;
    },
    atomOf(k) {
      let i = QJS.AM.get(k);
      if (i === undefined) { i = QJS.A.length; QJS.A.push(k); QJS.AM.set(k, i); }
      return i;
    },
    obj(v) { return (typeof v === 'object' && v !== null) || typeof v === 'function' ? v : Object(v); },
    flags(f, o) { o.enumerable = !!(f & 4); o.configurable = !!(f & 1); return o; },
  },

  // ---- setup
  qjs_init__deps: ['$QJS'],
  qjs_init: () => QJS.init(),
  qjs_drop__deps: ['$QJS'],
  qjs_drop: (h) => QJS.drop(h),

  // ---- exceptions
  qjs_throw__deps: ['$QJS'],
  qjs_throw: (kind, ptr, len) => QJS.setexc(QJS.mkerr(kind, UTF8ToString(ptr, len))),
  qjs_throw_value__deps: ['$QJS'],
  qjs_throw_value: (pv) => QJS.setexc(QJS.rd(pv)),
  qjs_get_exception__deps: ['$QJS'],
  qjs_get_exception: (out) => { const had = QJS.has; QJS.wr(out, had ? QJS.takeexc() : null); },
  qjs_has_exception__deps: ['$QJS'],
  qjs_has_exception: () => QJS.has ? 1 : 0,

  // ---- creation
  qjs_new_object__deps: ['$QJS'],
  qjs_new_object: (out) => QJS.wr(out, {}),
  qjs_new_array__deps: ['$QJS'],
  qjs_new_array: (out) => QJS.wr(out, []),
  qjs_new_string__deps: ['$QJS'],
  qjs_new_string: (ptr, len, out) => QJS.wr(out, UTF8ToString(ptr, len)),
  qjs_new_error__deps: ['$QJS'],
  qjs_new_error: (out) => QJS.wr(out, new Error('')),
  qjs_global__deps: ['$QJS'],
  qjs_global: (out) => QJS.wr(out, globalThis),
  qjs_new_object_proto__deps: ['$QJS'],
  qjs_new_object_proto: (pp, out) => {
    const p = QJS.rd(pp);
    if (p !== null && (typeof p !== 'object' && typeof p !== 'function')) { QJS.setexc(new TypeError('not an object')); QJS.wrexc(out); return; }
    QJS.wr(out, Object.create(p));
  },
  // an object of class `id`: opaque pointer slot and finalizer registration
  qjs_new_object_class__deps: ['$QJS'],
  qjs_new_object_class: (pp, id, out) => {
    const p = QJS.rd(pp);
    const o = Object.create(typeof p === 'object' || typeof p === 'function' ? p : Object.prototype);
    const r = { id, p: 0 };
    QJS.OPQ.set(o, r);
    QJS.fin.register(o, r);
    QJS.wr(out, o);
  },
  // an object of a class with a call hook is a function whose prototype is the class prototype
  qjs_new_callable__deps: ['$QJS'],
  qjs_new_callable: (rec, id, pp, out) => {
    const p = QJS.rd(pp), f = QJS.mkfn(rec, '', 0, true);
    Object.setPrototypeOf(f, typeof p === 'object' && p !== null || typeof p === 'function' ? p : Function.prototype);
    const r = { id, p: 0 };
    QJS.OPQ.set(f, r);
    QJS.fin.register(f, r);
    QJS.wr(out, f);
  },
  qjs_cur_func__deps: ['$QJS'],
  qjs_cur_func: (out) => QJS.wr(out, QJS.curf),
  qjs_set_opaque__deps: ['$QJS'],
  qjs_set_opaque: (po, p) => { const r = QJS.OPQ.get(QJS.rd(po)); if (r) r.p = p; },
  qjs_get_opaque__deps: ['$QJS'],
  qjs_get_opaque: (po, id) => { const r = QJS.OPQ.get(QJS.rd(po)); return r && r.id === id ? r.p : 0; },
  // class id of an object: its own, else a stable id per builtin kind (Object.prototype.toString tag)
  qjs_class_id__deps: ['$QJS'],
  qjs_class_id: (po) => {
    const o = QJS.rd(po);
    if ((typeof o !== 'object' && typeof o !== 'function') || o === null) return 0;
    const r = QJS.OPQ.get(o);
    if (r) return r.id;
    const k = Object.prototype.toString.call(o);
    let id = QJS.kinds.get(k);
    if (!id) QJS.kinds.set(k, id = 0x10000 + QJS.kinds.size + 1);
    return id;
  },

  // ---- atoms
  qjs_atom__deps: ['$QJS'],
  qjs_atom: (ptr, len) => QJS.atomOf(UTF8ToString(ptr, len)),
  qjs_atom_symbol__deps: ['$QJS'],      // "[Symbol.iterator]" style names of a function list: pass "iterator"
  qjs_atom_symbol: (ptr, len) => QJS.atomOf(Symbol[UTF8ToString(ptr, len)]),
  qjs_atom_u32__deps: ['$QJS'],
  qjs_atom_u32: (n) => QJS.atomOf(n >>> 0),
  qjs_atom_value__deps: ['$QJS'],
  qjs_atom_value: (pv) => {
    const v = QJS.rd(pv);
    if (typeof v === 'number' && Number.isInteger(v) && v >= 0) return QJS.atomOf(v);
    if (typeof v === 'symbol') return QJS.atomOf(v);
    return QJS.guard(() => QJS.atomOf(String(v))) || 0;
  },
  qjs_atom_to_value__deps: ['$QJS'],
  qjs_atom_to_value: (a, out) => QJS.wr(out, QJS.A[a]),

  // ---- strings and numbers
  qjs_tostr__deps: ['$QJS'],        // ToString of a value into the scratch string; byte length or -1
  qjs_tostr: (pv) => {
    const s = QJS.guard(() => { const v = QJS.rd(pv); return typeof v === 'symbol' ? v.toString() : String(v); });
    if (s === undefined) return -1;
    QJS.cur = s;
    return lengthBytesUTF8(s);
  },
  qjs_tostr_atom__deps: ['$QJS'],
  qjs_tostr_atom: (a) => { const k = QJS.A[a]; QJS.cur = typeof k === 'symbol' ? k.toString() : String(k); return lengthBytesUTF8(QJS.cur); },
  qjs_tostr_write__deps: ['$QJS'],
  qjs_tostr_write: (ptr, cap) => stringToUTF8(QJS.cur, ptr, cap),
  qjs_tonum__deps: ['$QJS'],        // ToNumber into *out; 0, or -1 with a pending exception
  qjs_tonum: (pv, out) => {
    const r = QJS.guard(() => { const v = QJS.rd(pv); if (typeof v === 'symbol' || typeof v === 'bigint') throw new TypeError('cannot convert to number'); return +v; });
    if (r === undefined) return -1;
    HEAPF64[out >> 3] = r;
    return 0;
  },
  qjs_tobool__deps: ['$QJS'],
  qjs_tobool: (pv) => QJS.rd(pv) ? 1 : 0,

  // ---- properties
  qjs_get__deps: ['$QJS'],
  qjs_get: (po, a, out) => {
    const r = QJS.guard(() => { const o = QJS.rd(po); if (o === undefined || o === null) throw new TypeError('cannot read property of ' + o);
      const k = QJS.A[a];
      // a QuickJS C constructor has no own `prototype` until JS_SetConstructor: report the default one of the JS function as absent,
      // so a binding that reads new_target.prototype falls back to the class prototype like it does on QuickJS
      if (k === 'prototype' && typeof o === 'function' && QJS.DEFP.has(o) && QJS.DEFP.get(o) === o.prototype) return { v: undefined };
      return { v: o[k] }; });
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_set__deps: ['$QJS'],
  qjs_set: (po, a, pv) => {
    const r = QJS.guard(() => { const o = QJS.rd(po); if (o === undefined || o === null) throw new TypeError('cannot set property of ' + o); QJS.obj(o)[QJS.A[a]] = QJS.rd(pv); return 1; });
    return r === undefined ? -1 : 1;
  },
  qjs_has__deps: ['$QJS'],
  qjs_has: (po, a) => { const r = QJS.guard(() => QJS.A[a] in QJS.obj(QJS.rd(po))); return r === undefined ? -1 : r ? 1 : 0; },
  qjs_delete__deps: ['$QJS'],
  qjs_delete: (po, a) => { const r = QJS.guard(() => delete QJS.obj(QJS.rd(po))[QJS.A[a]]); return r === undefined ? -1 : r ? 1 : 0; },
  qjs_define__deps: ['$QJS'],
  qjs_define: (po, a, pv, flags) => {
    const r = QJS.guard(() => { Object.defineProperty(QJS.obj(QJS.rd(po)), QJS.A[a], QJS.flags(flags, { value: QJS.rd(pv), writable: !!(flags & 2) })); return 1; });
    return r === undefined ? -1 : 1;
  },
  qjs_define_getset__deps: ['$QJS'],
  qjs_define_getset: (po, a, pg, ps, flags) => {
    const r = QJS.guard(() => {
      const d = QJS.flags(flags, {}), g = QJS.rd(pg), s = QJS.rd(ps);
      if (typeof g === 'function') d.get = g;
      if (typeof s === 'function') d.set = s;
      Object.defineProperty(QJS.obj(QJS.rd(po)), QJS.A[a], d);
      return 1;
    });
    return r === undefined ? -1 : 1;
  },
  qjs_is_array__deps: ['$QJS'],
  qjs_is_array: (pv) => Array.isArray(QJS.rd(pv)) ? 1 : 0,
  qjs_is_function__deps: ['$QJS'],
  qjs_is_function: (pv) => typeof QJS.rd(pv) === 'function' ? 1 : 0,
  qjs_get_proto__deps: ['$QJS'],
  qjs_get_proto: (pv, out) => { const r = QJS.guard(() => ({ v: Object.getPrototypeOf(QJS.obj(QJS.rd(pv))) })); if (r) QJS.wr(out, r.v); else QJS.wrexc(out); },
  qjs_set_proto__deps: ['$QJS'],
  qjs_set_proto: (pv, pp) => QJS.guard(() => Object.setPrototypeOf(QJS.rd(pv), QJS.rd(pp))) === undefined ? -1 : 1,
  qjs_instanceof__deps: ['$QJS'],
  qjs_instanceof: (pv, pc) => { const r = QJS.guard(() => QJS.rd(pv) instanceof QJS.rd(pc)); return r === undefined ? -1 : r ? 1 : 0; },
  qjs_set_constructor__deps: ['$QJS'],
  qjs_set_constructor: (pf, pp) => {
    const f = QJS.rd(pf), p = QJS.rd(pp);
    QJS.guard(() => {
      const d = Object.getOwnPropertyDescriptor(f, 'prototype');
      if (d && !d.configurable) f.prototype = p;          // a plain function's own prototype property
      else Object.defineProperty(f, 'prototype', { value: p, writable: true, configurable: true });
      Object.defineProperty(p, 'constructor', { value: f, writable: true, configurable: true });
    });
  },

  // ---- functions and calls
  qjs_new_function__deps: ['$QJS'],
  qjs_new_function: (rec, name, length, ctor, out) => QJS.wr(out, QJS.mkfn(rec, name ? UTF8ToString(name) : '', length, ctor)),
  qjs_call__deps: ['$QJS'],
  qjs_call: (pf, pt, argc, argv, out) => {
    const args = [];
    for (let i = 0; i < argc; i++) args.push(QJS.rd(argv + 8 * i));
    const r = QJS.guard(() => { const f = QJS.rd(pf); if (typeof f !== 'function') throw new TypeError('not a function'); return { v: Reflect.apply(f, QJS.rd(pt), args) }; });
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_construct__deps: ['$QJS'],
  qjs_construct: (pf, argc, argv, out) => {
    const args = [];
    for (let i = 0; i < argc; i++) args.push(QJS.rd(argv + 8 * i));
    const r = QJS.guard(() => {
      const C = QJS.rd(pf);
      return { v: Reflect.construct(C, args) };
    });
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },

  // ---- Promise: the host runs the microtasks (JS_ExecutePendingJob has nothing to run), so a state is known only for promises
  // made here through JS_NewPromiseCapability; any other promise reads as pending
  qjs_new_promise__deps: ['$QJS'],
  qjs_new_promise: (pp, pres, prej) => {
    const st = { s: 0, v: undefined };
    let rs, rj;
    const p = new Promise((a, b) => { rs = a; rj = b; });
    QJS.PST.set(p, st);
    QJS.wr(pp, p);
    QJS.wr(pres, (v) => { if (!st.s) { st.s = 1; st.v = v; } rs(v); });
    QJS.wr(prej, (e) => { if (!st.s) { st.s = 2; st.v = e; } rj(e); });
  },
  qjs_promise_state__deps: ['$QJS'],
  qjs_promise_state: (pv) => { const st = QJS.PST.get(QJS.rd(pv)); return st ? st.s : 0; },
  qjs_promise_result__deps: ['$QJS'],
  qjs_promise_result: (pv, out) => { const st = QJS.PST.get(QJS.rd(pv)); QJS.wr(out, st ? st.v : undefined); },

  // ---- BigInt: 64-bit values travel as two 32-bit halves (an i64 import would arrive as a BigInt)
  qjs_new_bigint__deps: ['$QJS'],
  qjs_new_bigint: (lo, hi, uns, out) => {
    const v = (BigInt(hi >>> 0) << 32n) | BigInt(lo >>> 0);
    QJS.wr(out, uns ? v : BigInt.asIntN(64, v));
  },
  // BigInt (or boolean, or numeric string) to the low 64 bits at `p` (two words); -1 when it is none of them
  qjs_to_bigint__deps: ['$QJS'],
  qjs_to_bigint: (pv, p) => {
    const r = QJS.guard(() => {
      const v = QJS.rd(pv);
      if (typeof v === 'bigint') return { b: v };
      if (typeof v === 'boolean') return { b: v ? 1n : 0n };
      if (typeof v === 'string') return { b: BigInt(v) };
      throw new TypeError('cannot convert to BigInt');
    });
    if (!r) return -1;
    const u = BigInt.asUintN(64, r.b);
    HEAPU32[p >> 2] = Number(u & 0xffffffffn); HEAPU32[(p >> 2) + 1] = Number(u >> 32n);
    return 0;
  },

  // ---- Eval, JSON, misc
  // global code only (modules are not supported), through indirect eval; `compile` (JS_EVAL_FLAG_COMPILE_ONLY) returns a
  // function that JS_EvalFunction runs. The host's CSP may forbid eval.
  qjs_eval__deps: ['$QJS'],
  qjs_eval: (src, len, flags, out) => {
    const r = QJS.guard(() => {
      if ((flags & 3) === 1) throw new SyntaxError('module evaluation is not supported');
      const code = UTF8ToString(src, len);
      return { v: (flags & 32) ? () => (0, eval)(code) : (0, eval)(code) };
    });
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_eval_function__deps: ['$QJS'],
  qjs_eval_function: (pf, out) => {
    const r = QJS.guard(() => ({ v: QJS.rd(pf)() }));
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_json_parse__deps: ['$QJS'],
  qjs_json_parse: (p, len, out) => {
    const r = QJS.guard(() => ({ v: JSON.parse(UTF8ToString(p, len)) }));
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_json_stringify__deps: ['$QJS'],
  qjs_json_stringify: (po, pr, ps, out) => {
    const r = QJS.guard(() => ({ v: JSON.stringify(QJS.rd(po), QJS.rd(pr), QJS.rd(ps)) }));
    if (r) QJS.wr(out, r.v); else QJS.wrexc(out);
  },
  qjs_is_constructor__deps: ['$QJS'],
  qjs_is_constructor: (pv) => {
    const f = QJS.rd(pv);
    if (typeof f !== 'function') return 0;
    try { Reflect.construct(Object, [], f); return 1; } catch (e) { return 0; }
  },
  qjs_is_error__deps: ['$QJS'],
  qjs_is_error: (pv) => QJS.rd(pv) instanceof Error ? 1 : 0,
  qjs_new_date__deps: ['$QJS'],
  qjs_new_date: (ms, out) => QJS.wr(out, new Date(ms)),
  // own property names as atoms (flags: 1 strings, 2 symbols, 16 enumerable only); `out` is an array of
  // { enumerable, atom } the C side copies into a JSPropertyEnum table. Returns the count, -1 with the exception pending.
  qjs_own_names__deps: ['$QJS'],
  qjs_own_names: (pv, flags, ptab) => {
    const r = QJS.guard(() => {
      const o = QJS.obj(QJS.rd(pv)), keys = [];
      for (const k of Reflect.ownKeys(o)) {
        const sym = typeof k === 'symbol';
        if (sym ? !(flags & 2) : !(flags & 1)) continue;
        const en = Object.prototype.propertyIsEnumerable.call(o, k);
        if ((flags & 16) && !en) continue;
        keys.push([QJS.atomOf(k), en ? 1 : 0]);
      }
      return { keys };
    });
    if (!r) return -1;
    const n = r.keys.length, t = _malloc(8 * (n || 1));
    for (let i = 0; i < n; i++) { HEAP32[(t >> 2) + 2 * i] = r.keys[i][1]; HEAP32[(t >> 2) + 2 * i + 1] = r.keys[i][0]; }
    HEAPU32[ptab >> 2] = t;
    return n;
  },

  // ---- ArrayBuffer, TypedArray
  qjs_new_arraybuffer_copy__deps: ['$QJS'],
  qjs_new_arraybuffer_copy: (ptr, len, out) => { const ab = new ArrayBuffer(len); new Uint8Array(ab).set(HEAPU8.subarray(ptr, ptr + len)); QJS.wr(out, ab); },
  // C memory handed to JS: an ArrayBuffer that mirrors it (copied now, synced when C is entered and left); `rec` is freed
  // through qjs_ext_free when the ArrayBuffer is collected
  qjs_new_extbuf__deps: ['$QJS'],
  qjs_new_extbuf: (ptr, len, rec, live, out) => {
    // same memory handed out again (StkFrames.buffer on every access): reuse the live mirror instead of growing the list
    const hinted = QJS.HINT.delete(ptr);
    const old = QJS.MBY.get(ptr), oab = old && old.len === len ? old.w.deref() : undefined;
    if (oab) { wasmExports['qjs_ext_free'](rec); QJS.wr(out, oab); return; }
    const ab = new ArrayBuffer(len), mem = HEAPU8.slice(ptr, ptr + len);
    new Uint8Array(ab).set(mem);
    if (!live) { QJS.extfin.register(ab, { rec, ptr: -1, m: null }); QJS.wr(out, ab); return; }   // handed over: a plain copy
    QJS.EXT.set(ab, { ptr, len });
    const m = { w: new WeakRef(ab), ptr, len, snap: mem, snap32: new Uint32Array(mem.buffer, 0, len >> 2), hinted };
    QJS.MIR.push(m);
    QJS.MBY.set(ptr, m);
    QJS.extfin.register(ab, { rec, ptr, m });
    QJS.wr(out, ab);
  },
  // the next qjs_new_extbuf of `ptr` makes a hinted mirror: it is synced only after qjs_mirror_touch(ptr) in a C call, not on every
  // call (cost of a call then no longer grows with the bytes of all live mirrors)
  qjs_mirror_hint__deps: ['$QJS'],
  qjs_mirror_hint: (ptr) => { QJS.HINT.add(ptr); },
  // C is about to read or write the memory at `ptr`: JS writes into its hinted mirror are copied in now (unless qjsMirrorIn(false)),
  // and the mirror is refreshed from C memory when the outermost call returns
  qjs_mirror_touch__deps: ['$QJS'],
  qjs_mirror_touch: (ptr) => {
    const m = QJS.MBY.get(ptr), ab = m && m.hinted && m.w.deref();
    if (!ab) return;
    if (QJS.mirrorIn && !QJS.DIRTY.has(m)) QJS.pull(m, ab);
    QJS.DIRTY.add(m);
  },
  // pointer and size of the bytes of an ArrayBuffer (a copy that is written back when the outermost C call returns)
  // or of C memory; -1 when the value is no buffer
  qjs_ab_data__deps: ['$QJS'],
  qjs_ab_data: (pv, psize) => {
    const v = QJS.rd(pv);
    let ext;
    if (v !== null && typeof v === 'object' && (ext = QJS.EXT.get(v))) { HEAPU32[psize >> 2] = ext.len; return ext.ptr; }   // C memory: no copy
    if (v === HEAPU8.buffer) { HEAPU32[psize >> 2] = v.byteLength; return 0; }
    if (!(v instanceof ArrayBuffer)) return -1;
    const len = v.byteLength, ptr = _malloc(len || 1);
    HEAPU8.set(new Uint8Array(v), ptr);
    QJS.shadows.push({ ab: v, ptr, len });
    HEAPU32[psize >> 2] = len;
    return ptr;
  },
  // buffer, byte offset, byte length and element size of a view; 0, or -1 when it is no view
  qjs_view_info__deps: ['$QJS'],
  qjs_view_info: (pv, out, poff, plen, pbpe) => {
    const v = QJS.rd(pv);
    if (!ArrayBuffer.isView(v)) return -1;
    QJS.wr(out, v.buffer);
    HEAPU32[poff >> 2] = v.byteOffset;
    HEAPU32[plen >> 2] = v.byteLength;
    HEAPU32[pbpe >> 2] = v.BYTES_PER_ELEMENT || 1;
    return 0;
  },
});
