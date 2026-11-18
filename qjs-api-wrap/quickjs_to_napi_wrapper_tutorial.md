# Running QuickJS C modules on Bun and Deno through Node-API

A QuickJS C module (`examples/point.c`) is compiled **unmodified**, against the **real
`quickjs.h`**, and linked with a small shim (`napi-qjs-wrap.cpp`) that implements the QuickJS C
API on **Node-API (N-API)**. The result is a `.node` addon that Bun (JavaScriptCore) and Deno
(V8) load with `require()`. No engine is built or embedded: the runtime the user already has
is the engine, and it brings its JIT. Node itself is not a target; only its `node_api.h` header
is needed to compile.

    make -f qjs-api-wrap/napi.mk          # build/qjs-api-wrap/point.node
    make -f qjs-api-wrap/napi.mk test     # QuickJS's test_point.js on Bun and on Deno

Both print `PASS norm=5`. Tested: Bun 1.4.2, Deno 2.9.7, the full `test_point.js` (subclass
`ColorPoint extends Point`, getters/setters with magic, `norm()`), a wrong `this`, calling the
constructor without `new`, and 200k objects under GC.

## 1. Concept map

| QuickJS | Node-API | Shim strategy |
|---|---|---|
| `JSValue` (16-byte struct) | `napi_value` (valid for one native call only) | keep QuickJS's struct; scalars unboxed; objects/strings point to a refcounted `Box` |
| `JS_DupValue`/`JS_FreeValue` (inline, refcount at `ptr-4`) | `napi_ref` | `Box` keeps the refcount where the header expects it; `__JS_FreeValue` releases the `napi_ref` |
| `JS_SetOpaque`/`JS_GetOpaque` + class id | `napi_wrap`/`napi_unwrap` | wrap a `{class_id, opaque}` struct; the class id is checked on lookup |
| class finalizer | `napi_wrap` finalize callback | called at GC time with a `FINAL` handle that only knows the opaque pointer |
| `JS_NewCFunction2`, function lists | `napi_create_function` + `data` | one `FnRec {fp, cproto, length, magic}` per function, one `dispatch()` for all |
| getters/setters with magic | `Object.defineProperty` with two functions | called through JS: one `data` per function, so get and set stay distinguishable |
| `JS_Throw*Error` + `JS_EXCEPTION` | `napi_throw_type_error`, pending exception | real `TypeError`/`RangeError`/`Error`; returning `JS_EXCEPTION` returns NULL with the exception pending |
| `JS_NewCModule`, `JS_AddModuleExport`, `JS_SetModuleExport`, `js_init_module` | `napi_register_module_v1(env, exports)` | run `js_init_module` and its init function, then copy the exports onto `exports` |

## 2. The shim in four ideas

**Handles: lazy promotion.** A `napi_value` is only valid inside the native call that received
it, but a QuickJS `JSValue` can be stored (class prototype, module export, a callback).
Creating a `napi_ref` for every argument of every call would be slow. Instead an object `Box` is
born *scoped*: it holds the `napi_value` and is recorded in a list. When the call returns,
`scope_end()` looks at the list: boxes already freed are gone, boxes still alive were retained
by the C code, and only those get a `napi_ref` (they become *persistent*). Nested calls use a
list mark so they only touch their own boxes.

**The refcount trick.** `quickjs.h` inlines `JS_DupValue`/`JS_FreeValue` and touches
`((uint32_t*)ptr)[-1]`. The `Box` is laid out as `{int pad; int rc; Body b}` and `JSValue.ptr`
points at `b`, so the header's own inline code works and calls `__JS_FreeValue` at zero.

**Constructors.** QuickJS constructors build their own object:
`JS_NewObjectProtoClass(ctx, new_target.prototype, id)`. Bun and Deno **ignore the object a
constructor returns** and keep the `this` they created (whose prototype is already
`new_target.prototype`, which is what makes `class X extends Point` work). So the dispatcher
remembers `this` while a constructor runs, and a `JS_NewObjectProtoClass` with that same
prototype *claims* it (wraps it) instead of calling `Object.create`. `new_target` is passed to
the C constructor as `this_val`, as QuickJS does.

**Finalizers.** N-API finalizers run during GC, where no napi call is allowed, so the class
finalizer (`js_point_finalizer`) receives a handle of kind `FINAL` whose `JS_GetOpaque()` answers
from a stored pointer. Finalization is not deterministic (QuickJS refcounting is): a binding
that holds a device or a big buffer should offer an explicit `close()`.

## 3. Runtime differences found while testing

- `napi_get_new_target` returns **NULL** on Bun but a handle to **`undefined`** on Deno for a
  plain call: test the value's type, not the pointer.
- Neither runtime uses a constructor's return value (see above).
- Deno needs `-A` (or `--allow-ffi`) to load a `.node` file; both runtimes accept
  `createRequire(import.meta.url)("./x.node")` from an ES module.
- A QuickJS module has no `import` hook here: the exports are plain properties of the addon.

## 4. Building

`napi-qjs-wrap.cpp` and the module (`point.c`) are linked into one `point.node`; the `napi_*`
symbols stay undefined and are resolved by the host. Only `node_api.h` is needed (`NAPI_INC=<dir>`,
default: the include dir of a `node` on `PATH`; or `npm i node-api-headers`). The module name is
`-DQJS_MODULE_NAME='"point"'`; for another module: `make -f napi.mk MOD=<name>` (it builds
`$(QJS)/examples/<name>.c`).

## 5. Limits (this is an example, not a library)

- About 40 API functions, enough for `point.c`; no Promises/jobs, no ArrayBuffer/TypedArray,
  no Symbols/BigInt, no `JS_Eval` (`napi_run_script` would do it), no multiple contexts or runtimes.
- At most 32 arguments per call; `FnRec`s are never freed (they live as long as the module);
  `Object.create`/`defineProperty` are looked up on each use.
- Next steps for a real backend: cache those lookups, `napi_create_arraybuffer`/
  `napi_get_typedarray_info` for zero-copy buffers (needed by `qjs-sound`, `qjs-opencv`),
  an event-loop story for `qjs-lws` (`libuv` on Node-API runtimes), a coverage report against
  the `qjs-*` sources, and `npm` prebuilds per platform.

## 6. The loader: prebuilt modules, no recompiling (`qjs-napi.node`)

`make -f napi.mk loader` builds the same shim with no module linked in. `load(path)` `dlopen()`s an
unmodified, prebuilt QuickJS module (it only exports `js_init_module`) and returns its exports:

    const { load } = require("./qjs-napi.node");
    const cv = load("/usr/local/lib/x86_64-linux-gnu/quickjs/opencv.so");   // 1259 exports

Two linking facts make it work: Bun and Deno `dlopen` the addon `RTLD_LOCAL`, so the loader promotes its own
mapping to `RTLD_GLOBAL` (`RTLD_NOLOAD`) before it loads a module; and it is built with SONAME `libquickjs.so.1.4`,
so the module's `DT_NEEDED` is satisfied by the loader and the real QuickJS never loads. A function the shim does not
implement then fails at `dlopen()` with `undefined symbol: JS_...` instead of binding to the real QuickJS and crashing.
`tools/qjs-symbol-audit.sh` lists what a module needs that the loader lacks. `tests/adapter/run.sh` runs the same
script against `stk.so` and `opencv.so` on QuickJS, Bun and Deno and compares the results (identical).

Things learned on the way: a module can use `JS_SetClassProto` and keep using its own handle (the API takes a
reference, so the shim must keep it); a module can export one value under two names with one reference (the shim adds
the missing reference); Bun ignores the object a native constructor returns, so constructors are JS wrapper functions
that call the native function with `new.target` and return its result.
