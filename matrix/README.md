# matrix: QuickJS native modules on Bun, Node and Deno

Prebuilt QuickJS modules (`stk.so`, `opencv.so`, `nanovg.so`, ...) are loaded unmodified through one N-API adapter
(`qjs-api-wrap/napi-qjs-wrap.cpp`, built as `qjs-napi.node`). Generated ESM shims make `import 'stk'` work by bare name.
Shell and make only.

```
make -C matrix help          what is available and how to select it
make -C matrix               build the adapter, probe every module, write the shims
make -C matrix check         import every module on every runtime found
make -C matrix test          qjs-* conformance tests per runtime (glfw + nanovg pixel dump vs qjsm)
matrix/tests/run-tests.sh <tests-dir> a.js b.js    run qjs-* test scripts on qjsm and every runtime, compare exit codes
matrix/bin/qjs-run bun       REPL with the modules importable (also node, deno)
matrix/bin/qjs-run deno -e "import {SineWave} from 'stk'; console.log(new SineWave().tick())"
```

## Selecting

| Variable   | Default                         | Meaning                                          |
|------------|---------------------------------|--------------------------------------------------|
| `RUNTIMES` | all of `bun node deno` found    | runtimes used for probing and `check`            |
| `MODULES`  | every `$(MODDIR)/*.so` minus SKIP | modules to wrap                                |
| `SKIP`     | `imgui ffi`                     | never wrapped (imgui: broken and unmaintained; ffi: Bun and Deno have their own FFI) |
| `MODDIR`   | `/usr/local/lib/x86_64-linux-gnu/quickjs` | where the prebuilt `.so` modules are   |
| `OUT`      | `build/matrix`                  | generated files                                  |

Example: `make -C matrix RUNTIMES='bun deno' MODULES='stk opencv nanovg glfw' check`

## How bare names resolve

- Node: `--import hooks/node-register.mjs` (resolve hook).
- Deno: `--import-map build/matrix/esm/importmap.json`.
- Bun: its runtime plugins only see the entry file, so `build/matrix/node_modules/<name>/` packages are generated and
  `NODE_PATH` points there.

`qjs-run` sets all of this up; to use the modules from your own command line, copy what it does for your runtime.

## Status

- 51 of 51 prebuilt modules import on Bun (2026-12-17; the libraries `libonnxruntime_providers_*` are not QuickJS modules and are skipped). Deno and Node were last counted at 31 of 34 and not re-run.
- A bare `lws.so` resolves as well as `lws` (an alias package per module for Bun).
- `labsound`: the installed `.so` was broken until 2026-11-19 (`undefined symbol lab::IIRFilterNode`); rebuilt by the user, now imports on qjsm, bun, node and deno (19 exports).
- SpiderMonkey: only the point.c-level proof of concept (`make -C matrix sm`); the core API milestone is not ported yet.
- Modules that need QuickJS module loading (`JS_LoadModule`, `JS_EvalFunction`, bytecode) load, but those calls throw.

See `../TODO.md` section 9 for what is next and `../qjs-api-wrap/quickjs_to_napi_wrapper_tutorial.md` for how the
adapter works and where it is limited.
