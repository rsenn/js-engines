# PoC: QuickJS C module on SpiderMonkey

`examples/point.c` from QuickJS, **unmodified and compiled against the real
`quickjs.h`**, loaded with `dlopen` and run on SpiderMonkey ESR 153.

    make -C poc         # builds libqjs-sm.so, point.so, host; runs test_point.js
    QJS=~/Sources/quickjs make -C poc    # QuickJS checkout (default shown)

Expected: `... => norm=5 x=7` and `PASS`. The test is QuickJS's own
`test_point.js` (class `ColorPoint extends Point`, getters/setters with magic,
`norm()`), with the `import` line replaced by a global.

## How it works (`qjs-sm.cpp`)
- `JSValue` is QuickJS's 16-byte struct. Ints/doubles/bools/null/undefined are
  unboxed. Objects and strings point to a refcounted `Box` (refcount at
  `ptr-4`, where the header's inline `JS_DupValue`/`JS_FreeValue` look) that owns
  a `JS::PersistentRooted`. The last `JS_FreeValue` calls `__JS_FreeValue`.
- Classes: a `JSClass` per `JS_NewClass`, opaque pointer in reserved slot 0,
  the QuickJS finalizer runs from the SpiderMonkey `finalize` hook.
- C functions: `js::NewFunctionWithReserved`; slot 0 holds the C pointer, slot 1
  `magic<<13 | length<<5 | cproto`. One dispatcher handles all `JS_CFUNC_*`,
  getters/setters (with magic) and constructors (`new_target` is passed as `this`).
- Link: `libjs_static.a` + the mfbt/mozglue/mozalloc objects the js shell links
  (`js/src/shell/js.list`), because `libmozjs-153.so` is not standalone.

## Not done / shortcuts
- One context per runtime, a global `g_ctx`/`g_rt`.
- Errors are plain `Error` (message only), not `TypeError`.
- No ES `import`: the host runs `js_init_module` and exposes the exports as a
  global (`QJS_PoC_ExposeModule`). Real module loading is TODO section 2.
- Only the API point.c uses (~45 functions); no strings API beyond `JS_ToCString`,
  no Symbols/BigInt, no Promise/job queue, no ArrayBuffer.
- Every object value costs a heap `Box` + `PersistentRooted`; fine for a PoC,
  a hot-path concern for DSP (needs a cheaper handle scheme).
