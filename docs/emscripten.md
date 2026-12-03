# The QuickJS C API on Emscripten (browser, AudioWorklet, node)

`qjs-api-wrap/emscripten.mk` builds unmodified QuickJS C/C++ modules to WebAssembly. The QuickJS C API is implemented on the
JavaScript engine of the host, not by linking QuickJS: values live in a handle table on the JS side, C code holds boxes.

| file | role |
|---|---|
| `qjs-api-wrap/emscripten-qjs-wrap.cpp` | the C++ half: `JS_*` functions, classes, function lists, atoms, module API, `qjs_dispatch` |
| `qjs-api-wrap/emscripten-qjs-lib.js` | the JS half (`--js-library`): handle table, exceptions, mirrors, `Module.qjsLoad` |
| `qjs-api-wrap/emscripten.mk` | targets `check test test-all sndobj stk sound sndobj-worklet apitest modules clean` |
| `tests/emscripten/` | `point sndobj stk both worklet api modules` (`.mjs`) and `apitest.c` |

Run `make -f qjs-api-wrap/emscripten.mk test-all` (emsdk in `/mnt/data/opt/emsdk`; qjs-sound's `build/wasm/` for libsndobj.a and
libstk.a). The design, the traps and the measurements are in `NOTES.md` ("QuickJS C API on Emscripten ...").

## Using a build

```js
const M = await createQjs({ wasmBinary });   // -sMODULARIZE, EXPORT_NAME=createQjs
const stk = M.qjsLoad('stk');                // QJS_MODULE_LIST='X(sndobj) X(stk)'
M.qjsStats();                                // { handles, finalized, mirrors, atoms }
M.qjsMirrorIn(false);                        // JS writes into a mirrored buffer no longer reach C (cheaper calls)
```

AudioWorklet scope: link with `-sENVIRONMENT=web,shell` and pass the bytes as `Module.wasmBinary`.

## What is implemented

Classes with opaque data and finalizers, class call hooks (callable objects), function lists, `JS_NewCFunction2/Data`, all
cprotos including `iterator_next`, exceptions, atoms, properties, calls, Promise capabilities, BigInt, `JS_Eval` (global code),
JSON, own property names, ArrayBuffers and views (copy in/out plus mirrors), `JS_NewCModule` with export lists.

## Limits

- Memory is fixed (`ALLOW_MEMORY_GROWTH=0`, 64 MB).
- A mirror (C memory shown to JS as an ArrayBuffer) costs O(bytes) per call into C: about 250 us with a 44100-frame buffer
  alive, about 30 us with `qjsMirrorIn(false)`. One mirror per C address; a block handed over with a free callback and no opaque
  data is a plain copy.
- The host runs the microtasks: `JS_ExecutePendingJob` returns 0, `JS_PromiseState` knows only promises made by
  `JS_NewPromiseCapability`.
- `JS_Eval` is indirect eval of global code (a CSP can forbid it); modules and `JS_EvalThis` with another `this` are not supported.
- Atoms and `JS_NewCFunctionData` data are never freed.
- Missing: `JS_ReadObject`/`JS_WriteObject` (no host equivalent of QuickJS bytecode), exotic classes
  (`JSClassExoticMethods`), module loading, `JS_SetInterruptHandler`, host promise rejection tracking.
- WebAssembly traps on a function pointer called through another signature: `-sEMULATE_FUNCTION_POINTER_CASTS=1` (modules build).
- Only `-fwasm-exceptions` code can throw C++ exceptions that are caught.

## Not this shim

- **WASI hosts** (webassembly.sh, wasmtime): no JS engine to implement the API on. Link a real QuickJS with the modules instead
  (wasi-sdk); that needs no shim.
- **qjs-ort in the browser**: `onnxruntime-web` behind a pure JS shim of the qjs-ort JS API (decision 2026-12-03; tracked in
  the qjs-ort project, not built through this shim).

## Open work

See `TODO.md` section 20 (20.7 to 20.14).
