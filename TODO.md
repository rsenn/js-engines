# TODO — JS Engine Compatibility API Wrapper for QuickJS Native Modules

Open work only. Done items are deleted (ChangeLog and `git log -p TODO.md` keep the history); verified facts live in `NOTES.md`.
Section numbers are kept because other notes refer to them (gaps are intentional).

PRIORITY (user, 2026-11-21): `make menuconfig` + `make stack` for every target first; functional tests of the bindings come later.

## 1. Engine Build Scripts
`build-spidermonkey.sh`, `build-v8.sh`, `build-jsc.sh` are done and verified (recipes in `NOTES.md`).
- [ ] Remove the leftover `v8/.gclient` (wrong root) and the unused nested `v8/v8/` when convenient (user's files, untouched).
- [ ] 10.8 below: cross build support in every `build-*.sh`.

- [ ] Not tested on a real Pi: the SpiderMonkey engine/wrapper/install steps.
- [ ] Termux stack: barcode/QR, fisheye and the sound modules other than aubio, sndfile, samplerate are not tested on the phone.

## 2. Module Loader for Shared Objects (`.so`)
- [ ] V8 and JavaScriptCore: a `dlopen`/`dlsym` loader matching the QuickJS module interface (`js_init_module_<name>`). SpiderMonkey has one
  (`qjs-sm`, see 3).
- [ ] Symbol resolution for the QuickJS C API called by native modules (`tools/qjs-symbol-audit.sh` lists what is missing per shim).
- [ ] **IN PROGRESS (user 2026-11-29): the 3 foreign engines get a QuickJS module loader and are installed as script runners.**
  (qjsm as a front-end is not wanted.) State measured 2026-11-29: SpiderMonkey has the host `qjs-sm` (quickjs-libc.c on top of
  `libqjs-sm.so`, loads `.so` through `QUICKJS_MODULE_PATH`, runs unmodified opencv.so/aubio.so); V8 and JSC have only
  `libqjs-v8.so` / `libqjs-jsc.so` (stubs, 147 of the 161 symbols qjsm uses missing) and no host; `d8` and `jsc` themselves
  have no module loader. Order:
  2. V8 host `qjs-v8` (IN PROGRESS 2026-11-29; JSC after it): `qjs-sm.c` unchanged on `libqjs-v8.so`. Facts: the V8 build has
     `v8_enable_sandbox=false` (an ArrayBuffer can alias foreign memory), `v8_use_external_startup_data=false`, but ICU needs
     `icudtl.dat` next to the runner (`InitializeICUDefaultLocation`). Plan: rewrite `v8-qjs-wrap.cpp` against the real
     `quickjs.h` with the SM wrapper's Box/refcount/ClassInfo/FnRec/JSModuleDef layout; then
     a. [x] core + runner (done 2026-11-29): `qjs-v8 -e`, a `.mjs` with std, os, setTimeout, Promise, dynamic import, Intl
     b. [x] `make -f v8.mk test` = `sm-qjs-test.c`: 93 checks, 0 failures
     c. [x] `point.c` as `.so` through `import` (subclassing works); `tools/qjs-symbol-audit.sh -s libqjs-v8.so`: only `js_std_loop`
        missing (the runner's); prebuilt aubio, samplerate, list and the 20 MB opencv load and run
     d. [x] `install-engine.sh` v8 case (runner, libqjs-v8.so, icudtl.dat), `INST_v8` prompt
     Not supported on V8: `os.Worker`, QuickJS bytecode, `JS_IsJobPending`, `JS_SetInterruptHandler`, memory statistics.
     Open in `v8-qjs-wrap.cpp`: [ ] class finalizers are not run at `JS_FreeRuntime` (only when the collector finds the object)
     [ ] a callable class (`JSClassDef.call`) gets the receiver, not the called object (v8 does not pass it)
     [ ] exotic hooks get the holder as receiver (v8 has no receiver accessor in property callbacks)
     [ ] `import()` resolves before a top-level await in the imported module finished
     [ ] `qjs-sm.c` does not set `import.meta.url` of the main script (same on SpiderMonkey, not a wrapper issue)
     [ ] `JS_Eval` ignores `JS_EVAL_FLAG_STRICT`
  2b. JSC host `qjs-jsc` (done 2026-11-29): `jsc-qjs-wrap.cpp` is the QuickJS C API on the public JSC C API plus a JS prelude;
     `jsc-qjs-glue.cpp` (WebKit PrivateHeaders, flags of jsc.cpp from compile_commands.json, needs the `WebKit/` tree) holds a
     `JSGlobalObject` subclass with the ES module hooks, so imports, `import()`, top-level await and `import.meta` are the engine's own.
     a. [x] probe TU b. [x] `qjs-jsc -e` c. [x] `.mjs` with std, os, setTimeout, Promise, dynamic import, TLA
     d. [x] `make -f jsc.mk test`: 93 checks, 0 failures e. [x] point.so; deep, list, bjson, opencv (1348 exports) load and run
     f. [x] `install-engine.sh` jsc case (copies libJavaScriptCore.so.1, rpath $ORIGIN), `INST_jsc` prompt
     Limits: exotic hooks get string property names only (no symbols), `define_own_property` of exotic classes is not called, no
     `os.Worker`, QuickJS bytecode, interrupt handler, `JS_DetachArrayBuffer`; the VM is never torn down (`Heap::shutDown` aborts), so
     `JS_FreeRuntime` only drops the wrapper state; one runtime per process.
     Audit: `tools/qjs-symbol-audit.sh -s libqjs-jsc.so` misses only `js_std_loop` (the runner's).
     Open: [ ] a link error is told apart from a body error by
     `SyntaxError` only (`JS_EvalFunction`) [ ] `JS_GetScriptOrModuleName` returns 0 [ ] `import.meta.url` of the main script (qjs-sm.c)
     [ ] the installed runner needs the system ICU (libicu*.so.74) [ ] exotic receiver is the object itself
  docs: `docs/script-runners.md` describes the runners (done 2026-11-29); add a runner row to `docs/landscape.md` if wanted.
  3. Bring the V8 and JSC wrappers to the SM wrapper's coverage (the symbols the `.so` modules need, via
     `tools/qjs-symbol-audit.sh`), with a test per engine like `sm-qjs-test.c`.
  Limits to document: `std`/`os`/modules are QuickJS C code; error text, `Function.prototype.toString`, GC timing and stack
  depth are the engine's.

## 3. Compatibility API Wrappers (`./qjs-api-wrap/`)
Experiment makefiles: `make -C qjs-api-wrap -f {jsc,v8,spidermonkey}.mk [check]`. All three compile and link a `.so`.
- SpiderMonkey wrapper: rewritten 2026-11-24 against the real `quickjs.h` (117 functions, exotic classes, ES modules, 93 checks via
  `make -f spidermonkey.mk test`); host `qjs-sm` runs the unmodified opencv.so and aubio.so. V8 and JSC wrappers have no test yet.
- [ ] **sm-qjs-wrap.cpp remaining gaps for the `~/Sources/qjs-*` modules** (steps 1-4 done):
  5. qjsm host only (not loadable modules): `js_std_*`, `js_module_loader`, `js_module_check_attributes`.
  6. untested: call-hook classes, function-list getter/setter paths, interrupt handler, rejection tracker.
  - Not done: exotic-class hooks get_prototype/set_prototype/is_extensible/prevent_extensions; `JS_IsModuleAsync` (always 0); module import
    attributes; JSON modules; `JS_WriteObject`/`JS_ReadObject` (throw); a classic script as the referrer of a dynamic import.
  - Postponed: ASan run, aarch64/Termux build of the wrapper's test suite.
- [ ] `qjs-ort` is in the menu (`PROJ_ort`, off by default); a `make stack` run with PROJ_ort=y is not done (plan line verified with
  `config2cmake.sh` only).
- [ ] **IN PROGRESS (user 2026-11-24): bundle the stack for Termux and Pi with SpiderMonkey + the adapter, DSP and CV examples on both.**
  Pi and Termux both ran `examples/{gen-wav,dsp-report,cv-edges}.js` with output identical to qjsm (2026-11-25); bundles
  `build/bundle/qjs-sm-{pi,termux}.tar.gz` built with `tools/bundle/make-bundle.sh`. Remaining:
  - [ ] `make package` on the phone with a scratch config (only `WRAP_spidermonkey`, `~/tmp/sm-only.config`): `wrap-spidermonkey`, `qjs-modules`,
    `qjs-ffi` (TinyCC) and `qjs-lws` build and install (2026-11-26); `qjs-opencv` configure fails because `~/Sources/quickjs/qjs-opencv` is an
    uninitialised submodule on the phone (only a `build` dir; `git submodule update --init qjs-opencv`). Then rerun until a tarball appears.
  - [ ] `qjs-modules` stage install prints `CMake Error: failed to create symbolic link '/usr/local/bin/list-imports.js'` (symlinks ignore DESTDIR);
    the stack still says "built, installed". Check whether the tarball has the symlinks.
  - [ ] fixes made on the phone are uncommitted: `qjs-modules` (`quickjs-misc.c` futimes/lutimes guards, `cmake/deps/android-compat.h` + `BuildLibreSSL.cmake`)
    and `qjs-ffi` (`cmake/BuildLibTCC.cmake`: `--enable-static`, `-D__ANDROID_MIN_SDK_VERSION__` for libtcc1.a) in `~/Sources/quickjs` (git refuses over sshfs, commit on the phone, then push).
  - [ ] JSC on the phone: `build-jsc.sh` now sets `--target=...android28` on Termux (bmalloc `aligned_alloc`); the engine build itself was not rerun
    (`make stack` with `--engines`, hours): run it and check the next error.
  - [ ] Termux adapter relink: `spidermonkey.mk` now adds `-llog` and the static libc++ by itself (2026-11-26); still to script: `SONAME=libquickjs.so.1.4` for the bundle.
  - [ ] `tools/bundle/build-termux-modules.sh`: aubio.so against a static libaubio built from the vendored sources with the NDK (no ffmpeg),
    opencv.so with cfg-termux and the flags in remote-targets `knowledge/targets/termux.md` (done by hand in a scratch dir only).
  - [ ] Upstream fixes wanted: qjs-sound BuildFFTW3/BuildAubio and qjs-modules libpq/libmariadb sub-builds must pass the toolchain file;
    qjs-opencv exif-find vs Exiv2; qjs-sound `quickjs-sndfile.c` sizeof of an incomplete `JSCFunctionListEntry[]`.
  - [ ] Open decisions for the user: which DSP and CV example are the final ones, whether the phone may be built on natively, Pi disk space
    (4.4 GB free: ship runtime files only).
- [ ] **V8 wrapper (`v8-qjs-wrap.cpp`)**: isolate/context scope handling in every method; internal fields for `JS_SetOpaque`/`JS_GetOpaque`;
  exception throwing and return values in `v8_cfunc_dispatcher`.
- [ ] **JavaScriptCore wrapper (`jsc-qjs-wrap.cpp`)**: private data for `JS_SetOpaque`/`JS_GetOpaque`; exception propagation and context protection.

## 4. Testing & Integration
First test modules: `~/Sources/quickjs/examples/` (`fib.c`, `point.c`, `test_*.js`); needed API surface in `NOTES.md` ("Test modules").
- [ ] Load and run a sample QuickJS native module on the V8 and JSC wrappers (SpiderMonkey passes).
- [ ] Memory management: no leaks under ASan/valgrind, correct finalization.

## 6. Project: QuickJS-API compat library for `~/Sources/qjs-*` bindings (planned 2026-11-18)
Goal: run the unmodified `qjs-*` C bindings on SpiderMonkey, V8 and JSC (JIT, DSP speed): one drop-in `quickjs.h` + `libqjs-compat` per engine.
The PoC (`poc/`) and the SpiderMonkey/N-API shims exist; what remains:
- [ ] `JSValue` design: keep the 16-byte struct; scalars unboxed, objects/strings via refcounted box with the refcount at `ptr-4`.
  Decide a cheaper handle scheme than `PersistentRooted` per value (DSP hot paths).
- [ ] Hard parts, in risk order: object lifetime/finalizers (refcount vs tracing GC, `JS_FreeRuntime` ordering); exceptions; ArrayBuffer/TypedArray
  zero-copy (`qjs-sound`); Promises/job queue (`qjs-lws`); proper `TypeError`s; multiple contexts.
- [ ] Order: SpiderMonkey -> V8 -> JSC. Pilot bindings `qjs-sound`, then `qjs-ffi`; `qjs-lws`/`qjs-glfw`/`qjs-imgui` last.
- [ ] Tests: conformance suite per API group on QuickJS (reference) + 3 engines; then examples, then real bindings; ASan/valgrind.
- [ ] Port the PoC to V8 and JSC. Retire/merge `qjs-api-wrap/*.cpp` (hand-written API that is not `quickjs.h`-compatible) into this design.

## 7. Plan: engine choice as a build option of qjs-opencv / qjs-sound / qjs-lws (idea 2026-11-18, nothing started)
Goal: an adopter builds one of these for QuickJS, SpiderMonkey, V8 or JSC (`-DQJS_ENGINE=...`); js-engines supplies the shared cmake infrastructure
(`~/Sources/rsenn/skills/quickjs-native-bindings/cmake/`). Seam: the `QUICKJS_*` variable contract of `find_quickjs()`; a non-quickjs engine = a
prefix with `quickjs.h`, `cutils.h`, `libqjs-<engine>` and a host (`QJS`/`QJSM` equivalent).
- [ ] `cmake/BuildJSEngine.cmake` (+ `FindQuickJS.cmake` dispatch on `QJS_ENGINE`), synced via `cmake/MANIFEST`; the `build-*.sh` become its backend.
  Adopter paths: `JS_ENGINE_ROOT=<prebuilt SDK>` | system package (mozjs-N, libjavascriptcoregtk) | full build.
- [ ] CI that publishes prebuilt per-engine SDKs (WebKit clone is 13 GB, V8 ~1 h).
- [ ] Host executable per engine: Promise jobs, event loop (qjs-lws), `console` (SpiderMonkey has `qjs-sm`).
- [ ] Audit first: per project the `quickjs.h` symbols/macros and internals used (46-70 internal-looking uses each, plus `cutils.h`, `js-utils.h`,
  `js-typedarray.h`); coverage report vs the compat layer. Tools: `tools/qjs-symbol-audit.sh`, `source-scanner.js`, `extract-c.js`,
  `extract-structs.js` (see tool-registry).
- [ ] N-API gap: qjs-lws needs `JS_LoadModule`, `JS_PromiseState`, `JS_PromiseResult` (N-API cannot read a promise's state); `js_std_loop` and
  `JS_ExecutePendingJob` are stubs because Bun/Deno own the loop.
- [ ] `quickjs.h` on the Node-API backend, tested on Bun and Deno: check handles/scopes, `napi_wrap` opaque, `new_target` subclassing, typed
  arrays/Buffers zero-copy; npm prebuilds per platform.
- [ ] Binary-adapter conditions (one prebuilt module `.so` loads on any runtime that has the shim): (1) ABI: inline code in the modules
  (`JS_DupValue`/`FreeValue` refcount at ptr-4, `JS_NewInt32` tags): static_assert the constants against `quickjs.h`, refuse modules from another
  layout; (2) scan sources + disassembly for code dereferencing JSObject/JSString through the pointer; (3) run each module's own tests on every runtime.
- [ ] Distribution model (user 2026-11-18): ship prebuilt module binaries (one per OS/CPU) plus the adapter. Bun/Deno: one prebuilt `.node` per platform
  (npm optionalDependencies like esbuild/sharp). SpiderMonkey/embedded: adopter compiles only the small adapter. Obligations: per-module licence
  metadata + SBOM (rubberband, aubio, soundtouch, sndfile are GPL/LGPL), checksums, signed releases, reproducible builds.
- [ ] Benchmark before committing, three DSP patterns on QuickJS / SpiderMonkey / V8 / JSC: (a) JS -> native `tick()` per sample, (b) JS subclass
  overriding `tick()` called from native per sample, (c) DSP kernel in JS over a Float32Array per block. The PoC allocates per call, so its numbers
  are pessimistic until the handle scheme is fixed.
- [ ] Handle scheme for the hot path: pooled pre-rooted slots for borrowed `this`/`argv`, doubles unboxed; later opt-in fast calls
  (`JS_CFUNC_f_f` -> V8 Fast API / SpiderMonkey JIT info). Bindings should offer block APIs.
- [ ] GC finalization is not deterministic: bindings holding devices/buffers need an explicit `close()`.
- [ ] lws: conformance suite against qjs-lws and Bun/Deno (WPT where applicable); security evidence (fuzz harness, ASan/UBSan CI, reproducible builds,
  SBOM, threat model). Demo: browser (webcam/mic) -> WebSocket -> server qjs-opencv / qjs-sound -> back.
- [ ] Findings to pass on: (1) qjs-opencv `js_barcode_detector.cpp:274-275` exports one value under two names with a single reference (needs
  `JS_DupValue`; the shim tolerates it); (2) `cv.Scalar` is not subclassable on QuickJS ("parent prototype must be an object").
- [ ] Deep learning: more local models to try (mobile_sam, yolov8n in `~/Sources/plot-cv/models`, lama/migan inpainting); a second ONNX path
  through `qjs-ort` (see 16.v), OpenCV DNN covers only a subset of ONNX ops.
- Decisions kept: reach is the main driver, speed secondary. Node is not a target. Bun (JSC) and Deno (V8) reach users through N-API; SpiderMonkey
  only through our embedded build. qjs-lws is the exception: no Bun/Deno backend (they ship WebSocket/fetch/Bun.serve); its pitch is a tiny auditable
  libwebsockets core with a Bun-style API on QuickJS. Bun ignores the object a native constructor returns (JS wrapper functions); Deno's
  `napi_get_new_target` gives undefined, not NULL. Deno/Bun FFI (`Deno.dlopen`, `bun:ffi`) is not planned.
- Order (revised): audit -> `QJS_ENGINE`/N-API for qjs-opencv and qjs-sound -> opencv.js tutorials unchanged + benchmark vs opencv.wasm -> qjs-sound
  (block API) -> embedded engines last. Pin the compat layer per engine version (ESR major, V8 milestone).

## 8. Product idea: "js-engines" as an explorer + SaaS (decided by the user 2026-11-18, design only)
A Compiler-Explorer-like tool for JS runtimes, a bit like jsfiddle but server-oriented, with profiling, call trace and metrics instead of a
disassembly view. Runtimes per pane: QuickJS, Bun, Deno, SpiderMonkey, maybe Moddable XS, JerryScript, Duktape, Hermes, Boa, LibJS. Demos:
isomorphic web apps on a multimedia stack (WebAudio + OpenCV) whose processing moves between browser and server.
Decision 8.6: ONE repo; submodules stay opt-in; layout to grow into: `runner/` (8.1), `web/` (8.4), nothing moved yet.
- [ ] 8.1 Runner CLI first (no UI): `run --engine=<id> script.js --profile --json` -> stdout, timing, profile, trace in one format (Chrome
  `.cpuprofile` or speedscope JSON). Per engine: V8/Deno CPU profiler + DevTools protocol, JSC/Bun Web Inspector, SpiderMonkey hooks, QuickJS none ->
  measure at the shim boundary (JS vs native time, call counts), which is also the DSP benchmark of section 6/7.
- [ ] 8.2 Engine registry: id, version, how to run; start with QuickJS, SpiderMonkey, Bun, Deno; prebuilt engine images.
- [ ] 8.3 Abuse policy + sandbox (user 2026-11-18): user SERVER snippets only after strong identification or a reviewed subscription; everyone else
  gets PREDEFINED server features through generic secure routers. Tier 0 (anonymous): no server code; declarative routers (name, input schema,
  size/rate limits, curated models only, capability = only the actions it names, input validated before native code, audit log); parameters or a
  declarative pipeline, not code. Tier 1 (identified/reviewed, custom code only on request, the explanation is the review input): still sandboxed
  (throwaway per-run nsjail/gVisor/Firecracker, limits on time/memory/processes/network/files). Long-term: WebAssembly (QuickJS-in-wasm under
  wasmtime/wasmer/WAMR: memory-safe, memory limit + fuel, WASI capabilities, cheap throwaway instance); watch SIMD/threads and wasi-nn. Native
  OpenCV/lws parsing of untrusted data widens the attack surface.
- [ ] 8.4 Web UI: lean editor (CodeMirror), engine picker, side-by-side panes, flame graph + metrics table, permalinks, embed mode; server on
  qjs-lws (dogfooding). Layout (user): three panes from the left: project/examples tree | code | output (tabs profile/call trace/metrics/diff;
  runtime picker + Run/Share in a top bar). Landscape research: `docs/landscape.md`. Reuse speedscope/Firefox Profiler formats and godbolt-style
  API + short links.
- [ ] Emscripten adapter for qjs-api-wrap (request of the qjs-sound session, 2026-12-02; the user gave it to the js-engines-2 session, not this one): `emscripten-qjs-wrap.cpp` +
  `emscripten.mk` + a `--js-library`, JSValue = handle into a JS-side table, so quickjs-sndobj.cpp (1810 lines) then quickjs-stk.cpp (4815 lines)
  compile unchanged to WASM; PoC = tiny module, then sndobj in node (Oscillator into a Float32Array). API list and gaps are in the reply sent to
  qjs-sound (typed-array views vs memory growth, opaque on handles, finalizers via FinalizationRegistry). emcc 6.0.10 at /mnt/data/opt/emsdk.
- [ ] 8.4a Compile-to-wasm panes (AssemblyScript, Faust, C++/emscripten): see section 17.
- [ ] 8.5 Isomorphic demos + placement metric (where is it faster, incl. WebSocket transfer cost).
  - Offline render diff: same graph by browser Web Audio and server LabSound `OfflineAudioContext`; compare waveforms.
  - Gap: no AudioWorklet/ScriptProcessorNode in quickjs-labsound.cpp; a worklet facade (`process(inputs, outputs, params)` per 128-frame block over
    Float32Arrays) is the block-API pattern where JIT engines win.
  - Web MIDI: JS facade over qjs-sound's `portmidi` (`navigator.requestMIDIAccess`, `MIDIAccess` inputs/outputs, `onmidimessage`, `send`,
    `statechange`); PortMIDI is poll based (needs a timer pump, same event loop as qjs-lws); convert ms timestamps to `performance.now()` terms;
    sandbox: PortMIDI virtual ports + browser MIDI over WebSocket.
  - Graphics/UI: qjs-nanovg `web/` (+ `lib/canvas2d.js`): same scene in browser and headless on the server, pixel diff; headless GL (llvmpipe/OSMesa/
    EGL, xvfb for glfw); qjs-imgui over WebSocket later.
- [ ] 8.7 Analysis panes from the existing tools (run on qjsm): API surface per engine (`runtime-diff.js`, `list-exports.js`, `api-surface.sh`,
  `describe*.js`), AST (`parse-ast.js`), import graph (`resolve-imports.js`), dead code (`deadwood.js`, `unused-functions.js`), formatting
  (`highlight.js`, `jsonpp.js`); later a binding-stub pane from `qjs-ffi/tools/gen-bindings`.
- [ ] 8.8 Real use-case demo ("real leverage when the demo shows networked CV + DSP"). Production systems: `~/Sources/wild-beauty` (Bun server;
  browser opencv.js; server runs `qjsm opencv-imgproc.js` as a subprocess, spec `docs/opencv-imgproc.md`; `docs/FIELD.md` rules out auto-ID) and
  `~/Sources/glassloom` (browser audio workstation on AudioWorklets; `qjsm tonnetz/cli.js` blocked by the labsound compressor assertion, see
  qjs-sound BUGS). Order: (1) wand split: live preview in browser opencv.js, final cutout on the server with qjs-opencv in-process on Bun through
  the adapter (drops the subprocess); (2) glassloom render parity: browser OfflineAudioContext vs server labsound (needs the compressor fix);
  (3) "identify in the field": phone does cheap CV/DSP preprocessing, server matches against a database (needs a product decision and the data
  rules of FIELD.md item 6). Killer use-case (user): CV + DSP in the browser, a deep learning model on the server (qjs-opencv `opencv.so` links
  OpenCV dnn, CPU only): phone sends a compact tensor, server runs the ONNX model, returns labels/mask/path; the explorer shows ms + bytes + phone CPU
  per placement. First models: segmentation, then classification. Watch: DNN covers a subset of ONNX ops; GPU path and cost for a public SaaS;
  user-uploaded ONNX models = attack surface (8.3), curated models only.
- [ ] 8.9 "Server in the browser" (user 2026-11-18): the whole QuickJS stack compiled to wasm in a Web Worker as a virtual server; third placement
  next to browser main thread and real server; no server cost or abuse risk for Tier 0. Caveats: no JIT for QuickJS in wasm; native libs near native
  with SIMD; no dlopen in plain wasm, so modules are linked per bundle (Emscripten MAIN_MODULE/SIDE_MODULE later); qjs-lws cannot open sockets in a
  browser (MessageChannel loopback behind the same router interface). Start from the qjs-sound Emscripten PoC (STK, SndObj), opencv.js and `wasm.so`.

## 9. Build matrix (`matrix/`, shell + make only)
Goal: `import 'stk'` / `'opencv'` / `'nanovg'` ... by bare name on Bun, Node, Deno (SpiderMonkey later) through the N-API adapter, with the qjs-*
projects' own tests as the conformance suite. State: adapter + generated ESM shims work; 31 of 34 prebuilt modules import on bun, node and deno;
`make -C matrix help|test` exist (nanovg `render.js --dump` byte-identical to qjsm on all runtimes); `std`/`os` shims and
`matrix/tests/run-tests.sh` exist; opencv tests that pass on qjsm also pass on bun/node/deno.
- [ ] Step 4 open: Canvas2D layer (`lib/canvas2d.js` needs the `dom` module and window/document globals), `examples/planets.js`, check that a window
  really opens on a display.
- [ ] Step 5 open (the active one): most opencv tests fail or need GUI/data even on qjsm (find which are fixable), qjs-lws tests (need tinytest,
  subprocess-utils, `os.exec/waitpid`), qjs-sound tests (location unknown), a pass/fail table in `make test`.
- [ ] SpiderMonkey row in the matrix; `JS_LoadModule` for lws.

## 10. Requirements and research added 2026-11-18 (user)
Principle: **orthogonality / isomorphism**: a qjs-* module is written once and reaches every target through an adapter, never through a hand-written
per-target binding. Targets: QuickJS (native), Bun/Deno/Node (N-API, done), SpiderMonkey (shim), browser (open, 10.4).

10.1 Lazy vendoring of the qjs-* modules (requirement)
- js-engines clones qjs-* modules on demand (plain `git clone`, NOT submodules) into a vendor dir under `build/` and builds them. Needs a manifest
  (name, url, pinned ref, build options, supported targets), shallow clones, `make vendor-<name>` / `MODULES=`, offline reuse, a local checkout
  override (`~/Sources/qjs-*`). Research: how to build them against OUR adapter headers (real `quickjs.h`, adapter replaces libquickjs); licence
  metadata per module/library in the manifest.
- Advisor notes: qjs-* repos have submodules and several use `git@github.com:` (use `url.https://github.com/.insteadOf=git@github.com:` and
  selective `submodule update --init --depth 1`); `~/Sources/qjs-nanovg` is a symlink to `quickjs/qjs-nanovg` (dedupe by realpath); pin SHAs
  (`git fetch --depth 1 origin <sha>`), `git describe --dirty` for local checkouts. The seam exists: `find_quickjs(<prefix>)`, FindQuickJS.cmake:167
  respects a preset QUICKJS_LIBRARY: provide a fake install prefix (include/quickjs/*, lib/libquickjs.{so,a} = the adapter, SONAME
  `libquickjs.so.1.4` for napi), `BUILD_QUICKJS=OFF`; for emscripten `BUILD_STATIC=ON BUILD_SHARED=OFF`; qjs-* projects need to skip
  `find_glew()/find_glfw()` under EMSCRIPTEN, `BUILD_WEB=OFF`, a GLES3 branch. Unknown: whether `configure_quickjs()` needs the QJS/QJSC host executables.

10.2 Emscripten adapter in C++ instead of the `web/` binding (research, then decide)
- Idea: the QuickJS C API for wasm the way `napi-qjs-wrap.cpp` does it for N-API, the browser's engine as the engine; then the real qjs-nanovg C source
  compiles with emscripten and `qjs-nanovg/web/` can go away.
- Advisor findings: wasm32 has no JS_PTR64, so NaN boxing (JSValue is a uint64); the Box refcount trick carries over but use the header macros
  (`JS_VALUE_GET_NORM_TAG`, `JS_TAG_IS_FLOAT64`), never `switch(tag)`; `static_assert(sizeof(JSValue)==8)`; cross the boundary with i32 handles and f64.
  Handle table is simpler than N-API (JS objects in a JS array, slot index in the Box); strings cost a UTF-8 copy per crossing; FinalizationRegistry
  may run late, so contexts need explicit close. Avoid Asyncify (loop in JS, requestAnimationFrame; JSPI unverified). "Real nanovg source unmodified"
  is false: nvgjs-module.c has only GL2/GL3 (GLEW) paths and cmake hard-codes `NANOVG_GLEW=1 NANOVG_GL3_IMPLEMENTATION=1`; WebGL2 needs a small
  GLES3/`__EMSCRIPTEN__` branch; `-sUSE_GLFW=3` is partial; headless-Chrome pixels are not byte-identical to Mesa. Worth it only if the adapter also
  carries glfw, stk, sndobj: requires splitting `napi-qjs-wrap.cpp` (~1300 lines, globals g_env/g_ctx) into a backend-neutral core + backend ops.
- Deciding PoC: stage A (about a day): point.c + wasm adapter, test_point.js under Node/Deno, no GL. Stage B: nanovg with a GLES3 branch on WebGL2,
  ms per frame on ~1000 calls vs `web/nanovg.js`, wasm size, lines saved. Deliverable: a recommendation (build it / keep web/ / both).

10.3 cmake or make? DECISION (proposed): make stays the driver. One initial-cache file per target (`targets/{napi,emscripten,native}.cmake`:
toolchain, QUICKJS_* prefix, BUILD_STATIC/SHARED) and one make rule per module: `cmake -S vendor/<m> -B build/<t>/<m> -C targets/<t>.cmake && cmake
--build`. The fake prefix is the only interface. Decide after 10.1 and 10.2 (the `toolchains.sh` generator of 16.z may cover the toolchain part).

10.4 Browser delivery of qjs-* modules (requirement)
- Per module one of: (A) emscripten wasm + JS glue (10.2), (B) a pure JS shim (canvas2d over nanovg-web, Web MIDI over portmidi, WebAudio over
  labsound/stk; labsound is not compiled to wasm, it is already WebAudio-shaped), (C) an RPC shim (async, coarse pipeline APIs only, no
  SharedArrayBuffer/Atomics sync emulation, allowlist, per-session limits, no client callbacks).
- Output: single amalgamated ESM per module, `importmap.json`, bundler directives; `package.json` `exports` with conditions `bun|deno|node|browser`
  plus custom `qjs-wasm`/`qjs-rpc` (Deno: import maps). A capability table module x target generated from probing/tests (`make help`), with per-export
  granularity, stamps (module SHA, adapter version, ABI fingerprint, quickjs ref, last test run), size budgets (opencv in wasm is many MB; threads need
  COOP/COEP) and licence propagation. The explorer UI loads these bundles; the RPC cell is the "predefined server features" of 8.3.

10.5 / 10.7 Order (advisor, adopted): (1) finish section 9 step 5; (2) 10.2 stage A; (3) split `napi-qjs-wrap.cpp` into core + backend; (4) 10.2
stage B, then decide whether `web/` goes; (5) 10.1 with LOCAL checkouts only (nanovg, stk) via prefix + initial-cache files, cloning afterwards;
(6) 10.3; (7) 10.4 with napi, wasm and js-shim cells only, RPC when 8.8 needs it. Traps: RPC with sync emulation; a generic all-module wasm adapter
before the single-module PoC; SaaS, embedded engines and browser delivery in parallel; cloning before local checkouts work.

10.8 Cross-build requirement for every `build-*.sh` (user 2026-11-20; requirement only)
- Every engine script must build (a) on the host and (b) as a cross build (target triple, `CC`/`CXX` or toolchain, `SYSROOT`; targets: Pi aarch64
  glibc, Termux/Android bionic, musl, mingw, later emscripten/wasi) and also build the adapter for that engine and target in the same run
  (`qjs-api-wrap/<engine>.mk`; the N-API adapter for Node/Bun/Deno). Today: `build-spidermonkey.sh` has a cross mode (`SYSROOT=...`, Pi done
  2026-11-25) and a native Termux mode; V8 and JSC are host only. The menu's `ENG_*`/`WRAP_*` symbols would have to follow the target choice.
  Probed 2026-11-30 for the Pi stack (`.config-bundle-pi`): `make stack`/`make package` always build and stage the engines for the HOST
  (x86_64 runners under `~/.local/lib/js-engines`, outside `ROOT=usr/local`), so the Pi tarball has modules only. The aarch64 SpiderMonkey
  (`build/spidermonkey-esr153-aarch64-obj`, `build/qjs-api-wrap-aarch64/libqjs-sm.so`, 2026-11-25) exists but the stack does not use it.
  - [ ] JSC: `cmake -DCMAKE_TOOLCHAIN_FILE=build/toolchains/clang-pi.cmake -DPORT=JSCOnly` fails in configure: ICU 67.1 in the Pi sysroot, WebKit
    needs >= 70.1 (build ICU for aarch64 first); the sysroot's libstdc++ is GCC 10, WebKit may need newer. Not tried beyond configure.
  - [ ] V8: `build-v8.sh` writes `target_cpu = "x64"`, GCC, no sysroot; an arm64 build needs a gn cross toolchain. Not tried.

10.9 build-opencv.sh (lives in qjs-opencv; usage and traps in `NOTES.md`). DECIDED 2026-11-21 (user): the menu does NOT model it; OpenCV is an
installed prefix the user points at (`OPENCV_PREFIX`/`OpenCV_DIR`). Revisit after the user's native builds (idea: symbols `OCV_<target>` with
`__VERSION`, `__PROFILE`, `__BUILD_LIST`, `__PREFIX`, `__STAGE`, `__JOBS`, run before the qjs-opencv step). Open:
- [ ] A real model through cv::dnn / ORT on the Pi and the phone (opencv_zoo, e.g. YuNet).
- [ ] `fetch_onnxruntime` should create the `libonnxruntime.so.1` symlink in the repacked tgz; ORT profile option for the Pi in build-opencv.sh.
- [ ] A `TERMUX_SSH` option (port + host) for deploy/smoke of build-opencv.sh (the `termux` alias does not work through the tunnel).
- [ ] The qjs `pkgcfg` tool fails on gstreamer-1.0 ("No package '>=' found"): proposal for tool-registry `PROPOSALS.md` (owner qjs-modules).
- IDEAS (user 2026-11-21, recorded only): ONNX Runtime for self-trained models (sound design, synth parameters, basslines, accompaniments; train on
  the workstation, export ONNX, run on Pi and phone; needs `qjs-ort`, 16.v). A JIT engine for JS-side control logic (hypothesis, unmeasured;
  caveats: warm-up and GC pauses, more RAM, audio callback stays in C). JIT warm-up of control-rate hot paths before audio starts (call with real
  argument shapes, preallocate typed arrays, one gc, verify worst-case call time over minutes and the deopt trace); a small warm-up helper and a
  QuickJS vs SpiderMonkey comparison on the phone were offered and postponed.

## 11. HTTP API, `js-engines` CLI, hosted deployment service (user idea 2026-11-18, nothing started)

- [ ] build the HTTP API, CLI and hosted service below (nothing started)
- Public HTTP API (godbolt-style, `docs/landscape.md`): run/compile a snippet on a chosen runtime, list runtimes/modules/capability cells, fetch results
  (output, profile, call trace, metrics), short links; the same API drives the web UI (8.4) and the CLI. Abuse policy 8.3 applies to run endpoints.
- `js-engines` CLI (qjs-* style, JS), sweeping runtimes like `qjs-ffi-describe.sh`: verbs `describe <module>`, `run --engine=<id> script.js` (8.1),
  `check`/`test` (matrix conformance), `install`/`deploy`, `status`; output table, JSON, `--dts`. Reuse `describe.js`/`describe-browser.js`.
- Hosted service with install script and database: per OS/CPU the prebuilt artifacts (adapter, module binaries, wasm builds, JS shims) with
  checksums/signatures, licence metadata and the ABI stamp; `curl .../install.sh | sh` (or `js-engines install --modules stk,opencv --runtimes
  bun,deno`) detects runtimes, downloads the matching cells, writes the shims/importmap layout `matrix/` generates, reports the capability table.
  Database: artifacts (id, triple, sha256, size, licence, stamp), recipes, test results per cell.
- Open: who builds the artifacts (CI per target, see 16.x); signing and supply-chain trust (POSIX sh, readable, `--dry-run`, no pipe-to-shell
  without a printed hash); hosting (qjs-lws dogfooding); per-user lock files; relation to `QUICKJS_MODULE_PATH`.
- Order: after section 9 step 5 and the 10.7 steps 1-5; `describe`/`check`/`status` could come first.

## 12. Direction from the user, 2026-11-18: tests per matrix cell, module selection, SpiderMonkey as REPL PoC
- Bun, Deno, Node keep their own REPLs and debuggers; the adapter there only runs qjs-* native modules. SpiderMonkey + adapter is a **PoC**: run
  qjs-modules and its `repl` module from SpiderMonkey (a better REPL/shell as the showcase).
1. [ ] Sweep the "imports, untested" cells with the existing unit tests of the qjs-* projects (local checkouts `~/Sources/quickjs/qjs-*` now), record
   gaps in the spreadsheet where no unit tests exist; a test from somewhere for EVERY cell. Candidates: opencv.js tests and OpenCV examples,
   Bun.serve tests (qjs-lws), qjs-modules tests, qjs-sound tests, WPT subsets (qjs-lws `tests/wpt`). The spreadsheet gets a tests column/sheet.
2. [ ] `make -C matrix test` runs every registered suite per runtime; results feed `tools/matrix-sheet.mjs` (the sheet generated from measured data).
- [ ] Module selection: not every qjs-modules module belongs (non-standard/"private" names may collide). Decide per module: expose / expose under a
  prefix / do not expose, in a manifest the matrix reads (SKIP today is only imgui and ffi). DB APIs are kept, but `bun:sqlite` must not shadow Bun's
  own. Check collisions of bare names (`fs`, `path`, `os`, `std`, `sockets`, `child_process`, `process`, `inspect`, ...) against Node builtins, Deno
  `node:` prefixes and browser globals.
- [ ] 12.1 "WebContainers for QuickJS": the fiddle (including its "server" part) runs as QuickJS-in-wasm in the browser with a virtual FS and a
  simulated network (service-worker/MessageChannel shim routing `fetch`/WebSocket); we never execute user fiddles (hosted part = static files,
  registry/API, shared links, DB; revisit 8.3). Cells: opencv = existing opencv.js as the engine behind the qjs-opencv API (check API compatibility,
  else compile qjs-opencv); sndobj, stk, aubio, rubberband, soundtouch, samplerate, sndfile via emscripten; portaudio/portmidi = WebAudio/WebMIDI
  shims; labsound = native WebAudio; nanovg/glfw = `web/` or 10.2; lws = the network shim. Also headless on Node/Bun/Deno = a fifth conformance
  cell. Research: COOP/COEP + SharedArrayBuffer, wasm size budgets and lazy loading, virtual FS persistence (IndexedDB/OPFS), mapping of lws/Bun.serve
  semantics (ports, TLS), precedents (WebContainers, Wasmer/WASIX, `quickjs-emscripten`, QuickJS-NG wasm, jco/componentize-js).
- [ ] 12.2 labsound in the browser: runs on the browser's native WebAudio (no wasm); differences of the API surface are found by running one script on
  both (qjs-sound owns that). Its tests on the matrix are next (it imports on qjsm, bun, node, deno since 2026-11-19).
- [ ] 12.3 opencv.js gap (measurements in `NOTES.md`): a custom emscripten build of qjs-opencv or an extended whitelist (reshape, n-d ctor, CV_64S,
  setInput by name) would let `qjs-opencv/tools/opencv-imgproc.js` run unchanged; the server keeps the big models.
- [ ] 12.4 Target platforms Pi 4 and Termux: Bun/Deno on Termux are not officially supported (Termux cells may be Node + QuickJS native, or
  glibc-runner/proot); prebuilt `qjs-napi.node` per triple (aarch64-linux-gnu, aarch64-linux-android); per-target module sets (portaudio/ALSA on Pi,
  OpenSL/AAudio on Termux, glfw/nanovg need EGL/GLES without X11). The matrix and spreadsheet get a Targets sheet; add `aarch64` conformance runs once
  prebuilt artifacts exist.
- [ ] 12.5 Bundles per target (Pi 4, Termux, x86_64): a qjsm bundle, a Bun bundle and a SpiderMonkey bundle, each with adapter, module set,
  generated shims/importmap, version stamp (10.6 ABI stamp), licence notices, checksums, one archive per triple (the installer of 11 delivers them).
  SpiderMonkey bundles for Pi and Termux exist (section 3); Bun on Termux stays red with a reason unless glibc-runner/proot or a bionic build works.
- [ ] 12.6 Resolution policy (user 2026-11-18, NOT implemented): who wins `import 'NAME'` on Bun/Deno/Node, SpiderMonkey, browser wasm:
  1. the runtime's own module (`ffi`, `bun:ffi`, `bun:sqlite` stay the runtime's; ours only as `qjs:ffi`/`qjsm:ffi`, `qjs:sqlite`/`qjsm:sqlite`: Node resolve
  hook, Deno import map, Bun `Bun.plugin` virtual modules); 2. a JS port in `qjs-modules/lib/` (`predicate.js`, `pointer.js`, `tree_walker.js`,
  `simple-queue.js`, `lexer/*`, `bun/sqlite.js`) beats the native module through the adapter (JS is faster than an adapter call on a JIT); verify the
  same API (predicate.js looks smaller than the native class) and run the same unit test against the port; 3. otherwise the adapter module. The
  spreadsheet gets a "resolves to" note (builtin | JS port | adapter | explicit only). Sketch: manifest `matrix/resolve.tsv` (module, policy, js-port path)
  that the Makefile turns into the node hook map, Deno import map and Bun registrations.
- [ ] 12.7 Use the local sub-agent harness (`ollama-repl` + freellmapi, recipe in `NOTES.md`) for bulk jobs here: per-function comments over
  `qjs-api-wrap/*.cpp`, test-sweep triage, spreadsheet fill-in, module API diffs for 12.6. Review every diff; follow tool-registry and record what worked.
- [ ] 12.8 Write `docs/freellmapi.md` (short, not a copy of the README) after reading `~/Sources/freellmapi/` (`cli/`, `client/`, `desktop/`): API
  surface, how the Docker container is started and addressed, how `ollama-repl-ctl` talks to it, models, limits, quotas. Nothing was read yet.

## 13. Raspberry Pi follow-ups
The DHCP fix, the WiFi fallback and the SpiderMonkey cross build for the Pi are done (facts in `NOTES.md`, 3 for the bundle).
- [ ] Watch for the next DHCP lease loss; verify a real renewal after 5 days, a cable replug, boot without cable; `nmcli dev show eth0`,
  `journalctl -u NetworkManager`.
- [ ] Record the result in the remote-targets skill (`sites.yaml` raspi4 facts, `LESSONS.md`): user's skill, ask before editing.
- [ ] Matrix: a `pi-aarch64` column (qjsm / spidermonkey cells).

## 14. Idea (user 2026-11-19): an interactive touchscreen solution from qjs-sound + qjs-opencv + qjs-glfw + qjs-nanovg (nothing started)

- [ ] close the gaps below (idea, parked)
Thesis: these four bindings suffice for camera/CV in, audio in/out, GPU UI. State on the Pi 2026-11-19 (verify first): `glfw.so`, `nanovg.so`,
`imgui.so`, `opencv.so`, `gpio.so`, `serial.so` present, NO sound module (build qjs-sound for aarch64 first), headless (no X, DRM card1 with HDMI),
no real camera tested.
- Gaps: (1) GLFW has no multi-touch API (use libinput/evdev: a `qjs-input` binding or `/dev/input/event*` through `mmap`/`fs`); (2) GLFW needs a
  window system (X11, or Wayland/cage kiosk, or EGL/DRM); (3) nanovg on the Pi 4 = GLES3 through EGL (Mesa v3d), check the GLFW build requests a
  GLES context; (4) latency budget CV -> JS -> UI and audio blocks, QuickJS vs SpiderMonkey, measure before choosing the engine.
- Showcase for section 8: the same app on the Pi and, with the browser shims, in the explorer. Order: qjs-sound + glfw/nanovg on the Pi with QuickJS,
  a touch-drawing demo, then CV + DSP; SpiderMonkey variants later.

## 15. Question (user 2026-11-19): can an engine's JIT serve as a JS -> amd64/arm64 compiler?
Not directly (speculative JIT code embeds heap pointers, shapes and deopt exits). Practical routes for DSP kernels (section 7, pattern c):
- [ ] Typed JS subset -> wasm (AssemblyScript, Porffor, asm.js-style) -> native AOT per arch (`wamrc`, wasm2c, wasmtime `compile`; SM/V8 run the same
  wasm in their JIT). Evaluate on one STK-style kernel vs QuickJS and a JIT engine.
- [ ] Compare with Static Hermes (typed AOT) and `qjsc` (bytecode + interpreter only).

## 16. Configuration menu: `make menuconfig` / `make stack` (user 2026-11-20)
- [ ] **IN PROGRESS (2026-11-26): Pi stack through the menu (`make aarch64_defconfig`, clang-pi).** All eight projects build (modules, ffi, lws,
  opencv, sound, nanovg, glfw, debugger); `make package` makes `build/package/js-engines-clang-pi-<date>.tar.gz`. Deployed to the Pi 2026-11-26 (`docs/pi-stack.md`): 30/31 modules load, smoke test and examples pass. Open: `glfw.so` aborts without a display (BUGS);
  `cv.RaspiCam` is undefined (libcamera off in the config), libcamera cross build; TinyCC and rubberband are off (BUGS);
  `toolchain_cache_args` forwarding still missing for qjs-lws BuildMbedTLS/OpenSSL/LibCap and the FFTW3 stale-cache key; the shared cmake copies
  need a sync (BUGS); portable x86_64 build waits for the user's `DEBIAN_SYSROOT_DIR=/var/lib/sysroots make sysroot-bullseye`.
- [ ] Termux stack follow-ups: toolchain forwarding for lws's BuildOpenSSL/MbedTLS and the other `Build*.cmake` of opencv/sound (only the ones on the Termux
  path were fixed); the skill's canonical `cmake/` copy; exif-find under Termux (`USE_EXIV2` is OFF there
  because of the wrapper); aubio is not in the Termux config (no libaubio in the sysroot: `pkg install aubio` on the phone, or build it); in-source configure
  debris in `qjs-lws/libwebsockets` (CPack files, `compile_commands.json`, `src/`, `tmp/`, `CMakeCache.txt`, ...) is the origin of the recurring in-source stubs.
- [ ] Smoke test per target = built and loads (49 modules on the host). Later (user priority): functional tests: real QR/barcode decode, ArUco/ChArUco
  detect (qjs-opencv delivered it, `test_aruco` 9 ok in a scratch dir), fisheye (`test_fisheye` 16 ok), sound offline (sndfile/samplerate), lws round
  trip, nanovg/glfw (display), debugger, engine wrappers. barcode and aruco stay ON in every config (user).
- [ ] qjs-opencv open: `typeof cv.RaspiCam` on the Pi (aarch64_defconfig passes `BUILD_LIBCAMERA=OFF`: check the cross build finds libcamera in the
  sysroot); still unbound (user decides): findEssentialMat, findFundamentalMat, recoverPose, triangulatePoints; unknown camera module of the user.
- [ ] qjs-sound `-fPIC` failure (libnyquist under LabSound, libstk) came back twice from stale nested ExternalProject builds; handed to the qjs-sound
  session: PIC passed down explicitly, sub-build reconfigures when args change. OPEN until `make stack STACKFLAGS="--build --only sound"` passes from a
  clean and from the existing dir. A `make stack-clean` target is proposed, not written. Under DEPS_BUILD=ALL only stk and LabSound are vendored; for
  the portable build pass `-DBUILD_<LIB>=ON` for the other 8.
- [ ] Menu follow-ups: a SYSROOT string; `PROJ_nanovg__BUILD_WEB` (default n for emscripten/wasi/Termux; emcc needs a writable `EM_CACHE`, first build
  over 10 minutes; BUILD_WEB verified by qjs-nanovg with emcc from /mnt/data/opt/emsdk, not loaded in a runtime) and `BUILD_EXAMPLE`; the
  `shish/cfg-cmake.sh` copies of `cfg-termux`/`cfg-aarch64` are not updated; `BUILD_<lib>` sources are not modelled.
- [ ] Static for qjs-opencv: `BUILD_SHARED_LIBS` defaults ON there (needs explicit `-D..=OFF`); extend `check-options.sh` to compare `option()` defaults.
- [ ] Decide which of the 57 unmodelled switches belong in the menu (DO_TESTS, DEBUG_OUTPUT, BUILD_<lib>, USE_SPAWN, ...), the rest into
  `tools/kconfig/check-options.ignore`. Per-project YAML description as the source of `Config.qjs-projects.in` only if drift keeps appearing.
- [ ] Next in the menu: the N-API adapter (`napi.mk loader`, `tests/adapter/run.sh`) and the matrix (`matrix/Makefile`); JSC wrapper vs STATIC;
  V8/SM options beyond OUT/OBJ; a real `make stack --engines` run once the user wants one.
- [ ] Preset defconfigs in `configs/` (musl, termux, mingw, wasi; host, aarch64 and the portable one exist or are planned); help texts for the entries;
  licence check of the vendored kconfig headers (GPL-2.0, COPYING.GPL-2.0 in `tools/kconfig`).
- [ ] libcamera cross build for the Pi through the sysroot (qjs-opencv `BuildLibcamera.cmake`, USE_LCCV AUTO; not verified on a real Pi: the Pi has
  its own libcamera 0.7.0 and no camera, cmake 3.18 is too old for qjs-opencv, use `/opt/cmake-3.28.3-linux-aarch64`).

### 16.x Portable linux x86_64 build (user 2026-11-21) and binary packages
The host build needs glibc >= 2.39 (Ubuntu 24.04). Wanted: binaries compatible with as many systems as possible.
- Route: debootstrap of an old Debian as sysroot (`make sysroot-bullseye|sysroot-buster`, `tools/sysroot/debian-sysroot.sh`, needs root and
  `apt install debootstrap`: the user runs it), host clang `--target=x86_64-linux-gnu --sysroot` + lld; `toolchains.sh` then lists
  `clang-debian-bullseye`. Then `DRIVER_TOOLCHAIN="clang-debian-bullseye"` in a `portable_defconfig`, `make package` (`MAX_GLIBC=2.31` fails when a
  file needs newer, `objdump -T` check), smoke test in the old chroot. Alternatives: musl static (no dlopen of the modules, so not for the module
  loader), zig cc with a glibc suffix, a manylinux-style container.
- Catches: `/opt/opencv-5.1.0-x86_64` was built against glibc 2.39: the portable build needs an OpenCV built against the sysroot (`build-opencv.sh`
  with the toolchain file); engines are host builds and would need the same; decide whether the tarball carries only our modules + bundled
  non-glibc libs (glibc and libstdc++ stay the system's, checked with MAX_GLIBC).
- CI (user 2026-11-21): binary packages by GitHub Actions; the old-glibc baseline = a `debian:bullseye` container job; one job per target
  (x86_64-compat, aarch64 via the Pi sysroot or an arm runner, termux, mingw, musl); artifacts = cpack packages, then release-management. Order: the
  local `make stack` per target first; the `.config` (`configs/*_defconfig`) is the CI input.
- Consumers of the full stack (user 2026-11-21): `~/Sources/glassloom` (browser/PWA, DOM-free logic, no native .so import found),
  `~/Sources/wild-beauty` (imports ffi.so, xml.so, inspect.so), `~/Sources/quickjs/qjs-sound/tonnetz` and `~/Sources/bass-doctor` (only std/os).
  They need linux only, runtimes bun and qjsm only, no alternative engines for now, so the portable host build comes first. Not yet checked: how
  tonnetz/glassloom reach audio at run time; per project which modules the packages must cover.

### 16.y SpiderMonkey shim milestone for qjs-sound (requested by the qjs-sound session 2026-11-23; superseded in part)
`qjs-sm` now runs unmodified opencv.so and aubio.so (section 3). Still to confirm with the user, and it competes with the stack priority: stk.so +
sndobj.so unchanged on SpiderMonkey (53 `JS_*`/`js_*` symbols, check with `tools/qjs-symbol-audit.sh`), two modules in one process. Acceptance (run by
qjs-sound): (1) sndobj alone (HammingTable, pushIn, PVA->PVS, block energy > 0); (2) stk alone (Bowed noteOn/tick toFloat32); (3) both in one run;
(4) morph-instrument (MIDI via RtMidiIn, RtWvOut blocking loop ~5.8 ms).

### 16.z Toolchain detection (user 2026-11-24; `toolchains.sh` written, dry run verified for clang-pi)
- [ ] Real configure with clang-pi (replaces `cfg-aarch64`) and with an NDK entry; check OPENCV_PREFIX outside the sysroot (find-root-path ONLY).
- [ ] Menu: a choice generated from `list` (now a free string); Termux (NDK + sysroots/termux find root); verify mingw/musl/emscripten/wasi with one
  project. `/usr/bin/aarch64-linux-gnu-gcc` is a dangling symlink (gcc-14 missing), so it is not listed; the Pi goes through clang-pi.

### 16.v qjs-ort design notes (project dir `~/Sources/quickjs/qjs-ort`, its TODO.md has the task order; NOT started, the stack has priority)
Survey (from knowledge of the APIs, not freshly fetched: redo before implementing): onnxruntime-node/-web, Python, `ort` (Rust), onnxruntime_go agree
on: a Session from a path or Buffer plus options (`InferenceSession.create`); metadata (input/output names, types, shapes); `run(feeds)` dict name ->
tensor, optional output names; a Tensor = (type, typed-array data, dims) as a view; errors as exceptions; explicit release next to GC.
Proposed API (module `ort`, ORT 1.32 C API, headers in the `~/sysroots` ort-1.32.0; no C++ needed):
- `class Tensor(type, data, dims)`: type 'float32'|'int64'|'int32'|'uint8'|'bool'|'string'..., matching TypedArray (zero copy, keep a reference),
  `.dims`, `.type`, `.data`; a normal class with opaque OrtValue.
- `class Session(pathOrArrayBuffer, {providers, intraOpThreads, interOpThreads, graphOptimization, logLevel})`; `.inputNames`, `.outputNames`,
  `.inputs`/`.outputs` ([{name,type,dims}]), `run(feeds, outputNames?)` -> {name: Tensor} (sync first; `runAsync` via a worker thread + promise later,
  QuickJS is not thread-safe), `release()`. `ort.version`, `ort.providers`.
- One JSClassID per class; finalizers call OrtApi Release*; output Tensor views own or copy (`JS_NewArrayBufferCopy` first, zero-copy later with a
  free callback releasing the OrtValue).
- CMake: FindONNXRuntime (ORT_PREFIX, pkg-config, else NuGet fetch like `fetch_onnxruntime`), module `ort`, `doc/native/ort.md`, `tests/ort-test.js`
  with a tiny model generated in the test. Runs on Bun/Node/Deno through the N-API adapter once the stack milestone is done.
- Use cases: user-trained sequence models for sound design / synth parameters / basslines (train on the workstation, export ONNX, run on Pi and phone).

## 17. Explorer web UI: compile-to-wasm languages (AssemblyScript, Faust, C++/emscripten) (user 2026-11-27, ideas only, nothing started)
Feeds 8.4 (web UI), 8.5 (isomorphic DSP demos) and 8.9 (server in the browser). Source of ideas: `~/Sources/javascriptmusic`
(Peter Salomonsen's WebAssembly Music; GPL-3.0 with a content exception, `LICENSE-EXCEPTION.md`: reuse of code means GPL
obligations for the explorer, check before copying anything, linking to or re-implementing the pattern is free).
Idea: the explorer gets "compile" panes next to the "run" panes: source language -> wasm -> run in a runtime pane (browser
AudioWorklet, Node/Bun/Deno wasm, QuickJS-in-wasm) and measure, so a DSP kernel is one source with several placements.
- [ ] 17.1 What javascriptmusic already has (verified by reading 2026-11-27, `wasmaudioworklet/`):
  - **AssemblyScript in the browser**: `synth1/browsercompilerwebworker.js` runs `asc.main(...)` inside a Web Worker;
    `synth1/moduleworkerloader.js` maps `assemblyscript/asc` to the jsDelivr `assemblyscript@0.28.9/dist/asc.js`; sources
    are shipped as one JSON bundle (`npm run createbrowsersourcebundle` -> `synth1/createbrowsertsbundle.js`) that the
    worker feeds to asc as a virtual file system. Flags: `--runtime stub`, `-Oz` (`asbuild`) or fast build + `.wat`
    (`fastbuild`); the UI has an "Optimize AssemblyScript" checkbox (slow compile, fast wasm). Modules are small (<16 kB).
  - **Playback**: `audioworkletnode.js` / `audioworkletprocessor.js` (wasm in an AudioWorklet), `audioworkletpolyfill.js`
    for browsers without worklets (no low latency), `modaudioworkletprocessor.js` for tracker modules.
  - **Faust**: `faust/faust-rs-transpile.js`, `faust/transpile-core.js`, `faust/faust-files.js`, `faust/faust-diagnostics.js`;
    the compiler is **faust-rs** (Rust) built to `wasm32-unknown-unknown` with an AssemblyScript backend and the Faust
    libraries embedded; one 10 MB file `faust-compiler-module.wasm`, loaded with a bare `WebAssembly.instantiate(bytes, {})`
    (npm `@psalomo/wasm-music-faust` via jsDelivr; build/validate/publish scripts in `tools/faust-compiler-module/`, node
    CLI `tools/faust2as/faust2asc.js`). So Faust -> AssemblyScript -> wasm, everything client-side, no emscripten.
    Findings and paths A/B/C for MidiVoice integration: `tools/faust2as/faust-assemblyscript-integration-findings.md`.
  - **Emscripten ports and wasm tools**: Yoshimi (C++ synth) via Emscripten as a Web Audio Module (`webaudiomodules/`,
    `wammanager.js`), `wasm-lib/` (Rust), `wasmgit/` (wasm-git for in-browser projects, OPFS storage, NEAR-backed repos).
  - **Analysis**: `audioprobe/` (`mixanalysis.js`, `instrumentprobe.js`, `songrender.js`): offline render + spectrum/level
    metrics, the model for the explorer's "metrics" tab of a DSP run. `analyser/`, `visualizer/` for live views.
  - **Editor/product bits worth copying as ideas**: CodeMirror editors per language, `?gitrepo=` / `?gist=` permalinks
    (maps to our share links), project loading from git, `studio-agent/` (an LLM agent with tool definitions that edits the
    project), `claude-bridge/`.
- [ ] 17.2 Plan, language tracks (each is a "compiler" entry of the engine registry 8.2, kind `compile`, output = wasm):
  1. **AssemblyScript** (first, cheapest, proven): asc in a Worker, virtual FS from a bundle, `--runtime stub|minimal`,
     `-Oz` vs `-O3`, show `.wat` and size, instantiate, run the exported `process(block)`; a hand-written block-API
     contract shared by all tracks (see 17.3). Pin asc version (0.28.x), host the bundle ourselves instead of jsDelivr.
  2. **Faust** (reuse, do not rebuild): consume the published faust-rs wasm module as javascriptmusic does (check licence of
     faust-rs and `faustlibraries` for redistribution); Faust -> AssemblyScript (their backend) AND, to compare, the stock
     Faust wasm backend (`faust -lang wasm`, `faustwasm`); the DSP's UI params become the explorer's control panel;
     metrics: compile time, wasm size, ns/sample, per-block time; compare backends side by side.
  3. **C++ / C to wasm (Emscripten)** for DSP kernels: server-side compile service (emcc is too large for the browser;
     alternative: clang-wasm / wasi-sdk in a worker, or Compiler Explorer's own API as a backend for the asm view, the
     `Compiler_Explorer` MCP in this session lists compilers). Flags exposed: `-O0..-O3/-Oz`, `-msimd128`, `-sSTANDALONE_WASM`
     vs JS glue, AudioWorklet target (`-sAUDIO_WORKLET -sWASM_WORKERS`), no-exceptions/no-RTTI for size. Libraries: STK and
     SndObj from the qjs-sound Emscripten PoC (8.9), Yoshimi as the big example. Sandbox rules of 8.3 apply (untrusted C++
     compile on a server = Tier 1 only, throwaway container, no network, time/memory limits).
  4. **Later**: Rust (`wasm32-unknown-unknown`, `cargo` too heavy for browser, same server route), Zig, Grain; and a
     "JS -> wasm" row for 8.9 (QuickJS-in-wasm) as the baseline every kernel is compared with.
- [ ] 17.3 Common runtime contract so any track plugs into the panes: wasm exports `init(sampleRate)`, `process(nFrames)`
  working on fixed buffers in linear memory (pointer exports `inL/inR/outL/outR`, 128-frame blocks like AudioWorklet), optional
  `setParam(id, value)` + a parameter table (name, min, max, default, unit) as JSON; MIDI as a small event queue (`noteOn`,
  `noteOff`, `cc`). Host adapters: browser AudioWorklet, Node/Bun/Deno `WebAssembly` + offline render to a Float32Array,
  QuickJS via the `wasm.so` module, and the labsound `OfflineAudioContext` pane of 8.5 for render-diff. Same input signal
  -> compare waveforms (max abs error, spectrum) across hosts and across compilers.
- [ ] 17.4 Views for a compile pane (Compiler-Explorer style): source | `.wat` / wasm disassembly (`wasm2wat`, binaryen
  `wasm-opt --print`) | size breakdown (twiggy / `wasm-objdump`) | compile log with diagnostics mapped to editor lines
  (as `faust-diagnostics.js`) | run output: waveform, spectrum, per-block time histogram, CPU load, glitch (underrun) count.
  Optional pass pipeline view: binaryen `wasm-opt -O3/-Oz` before/after, to teach what the optimiser did.
- [ ] 17.5 Performance questions the explorer should answer (also the DSP benchmark of 6/7): AS vs Faust-AS vs Faust-wasm vs
  C++/emscripten (+SIMD) vs QuickJS-in-wasm vs plain JS on V8/JSC/SpiderMonkey; wasm JIT tiers (Liftoff/TurboFan) startup vs
  peak; block size effect (128 vs 512); where the processing should run (browser worklet / server / wasm-in-worker) with the
  WebSocket transfer cost of 8.5.
- [ ] 17.6 Persistence and sharing: permalinks (godbolt-style short links; javascriptmusic's `?gitrepo=` / `?gist=` shows the
  pattern), projects as a small file tree (source + params + host config), in-browser storage OPFS, optional git (wasm-git as
  in `wasmgit/`); export: `.wasm` + loader snippet, or an AudioWorklet module / WAM (Web Audio Module) package.
- [ ] 17.7 LLM helper (idea only): an agent pane that proposes a DSP in Faust/AS/C++ from a description and runs it through the
  harness (javascriptmusic's `studio-agent/` + `claude-bridge/` is the reference design: tool definitions, a relay, a client).
  Needs the 8.3 abuse policy (rate limits, no secrets in the browser).
- [ ] 17.8 Open decisions for the user: (a) licence stance (GPL reuse vs clean-room pattern), (b) is C++ compile server-side
  only, or do we try a wasm-hosted clang/wasi-sdk to keep Tier 0 serverless, (c) first demo DSP (a filter + reverb in all
  tracks, then `master_me`-class heavy DSP from `examples/master_me`), (d) pin to one wasm host contract (17.3) before writing
  any compiler pane, (e) AssemblyScript first or Faust first (recommended: AssemblyScript, then Faust).

## 18. quickjs-ng as an engine of the qjs-* stack (user 2026-11-28, first step done)
User found a `quickjs-ng` package on Termux and wants qjs-modules and the whole stack on quickjs-ng too.
- [ ] 18.2 **HANDED OFF to the `rsenn` session (2026-11-28)**: the compat header and the cmake detection live in the `quickjs-native-bindings` skill (`~/Sources/rsenn/skills/`), not in `qjs-api-wrap/`; that session also records the ng facts in the skill. Here: only check the result. Route (user 2026-11-28: a compat header, preprocessor macros preferred; an ABI adapter only if macros fall short). Design rules found
  by reading ng: tags (`JS_TAG_*`) are identical; CORRECTION (rsenn, 2026-11-28): `JSRefCountHeader` is NOT in ng (its refcount lives in the allocator header), so code that reads it directly (qjs-sound labsound sweep) falls back on ng. Write call sites in the
  API with the SUPERSET of arguments and let the macro drop what the other engine lacks: `JS_NewClassID(rt, &id)` (ng style; vanilla macro drops
  `rt`; the reverse is impossible, ng needs `rt` only for `rt->js_class_id_alloc`), `JS_IsArray(ctx, v)`/`JS_IsError(ctx, v)` (vanilla style; ng
  macro drops `ctx`), `JS_SetOpaque` result ignored. Not macro-able, need `static inline` helpers in the header: `JS_NewArrayBuffer` (free func ->
  realloc func with `max_len`), `JSInterruptHandler` (runtime vs context arg), `JS_LoadModule` attributes, `JS_WriteObject2`, `BOOL`/`JS_BOOL` typedefs.
  The four missing symbols (18.4) get real replacements, not macros. ABI adapter (ng loading unmodified vanilla `.so`) is deferred: same-named symbols
  with other signatures cannot coexist in one process (ng would need prefixed symbols), `bool` vs `int` returns differ in the ABI, and
  `JS_NewClassID` cannot find its runtime. Location (superseded by the handoff): the skill's cmake layer; FindQuickJS detects ng (`QJS_VERSION_MAJOR`).
  - ng install facts: `cmake --install` puts only `quickjs.h`, `libqjs`, `qjs`, `qjsc`, `lib/cmake/qjs/qjsConfig.cmake` in the prefix: NO `quickjs-libc.h`, `cutils.h`, `libqjs-libc.a`, `.pc`. A binding using `js_std_*`/`DynBuf` needs the source/build tree (BUILD_QUICKJS), not an installed ng.
- [ ] 18.5 Termux: the phone has a `quickjs-ng` pkg; check its version/ABI before building the stack against it (`pkg show quickjs-ng`).
- [ ] 18.9 Termux GLES (2026-11-29): run `nanovg.so` (`CreateGLES3`) and `glfw.so` on the phone (termux-x11, GLFW `CLIENT_API=OPENGL_ES_API`, `CONTEXT_CREATION_API=EGL`); check which `libGLESv3.so`/`libEGL.so.1` resolve; add a GLES example to qjs-nanovg (`example_gl3.c` is GL3 + GLEW only, skipped for GLES).
- [ ] 18.11 qjs-sound `cmake/deps/BuildFFTW3.cmake` forwards only the toolchain file, same ABI gap as STK/LabSound had (untested: the Termux build uses the system fftw3).

## 19. Android app through NDK (user 2026-11-29, proof of concept built)
`android-app/`, menu target `MENU_TARGET__ANDROIDAPP`, `configs/androidapp_defconfig`; README in `android-app/`.
- [ ] 19.1b run the desktop `canvas2d.js` default path once after the seam (a GLFW window, `qjsm lib/canvas2d.js` demo) and commit it in qjs-nanovg
- [ ] 19.1c canvas2d on Android: text needs a font file (extract the asset to the files dir, then `registerFont`), images from assets, keyboard (JNI/IME), `devicePixelRatio`
- [ ] 19.2 run it: a device (`adb install -r build/android-app/qjs-app.apk`, `adb logcat -s qjs-app`) or an emulator image; check EGL context, surface loss/resume, `dlopen("libnanovg.so")` by bare name, touch, `push.sh`
- [ ] 19.3 more modules in the app: qjs-modules (fs, sockets, ...) with their dependencies built from source (`DEPS_BUILD`), qjs-lws for a websocket REPL instead of the raw socket, qjs-ffi
- [ ] 19.4 audio (AAudio/OpenSL: qjs-sound's STK/LabSound/ALSA/Pulse backends do not exist in an app), camera (NDK Camera2), OpenCV from the Android pack
- [ ] 19.5 a release build: own keystore, `android:debuggable` off, extractNativeLibs=false with aligned libs, more ABIs (x86_64 for emulators), a `make apk` that also installs (`adb install`)
- [ ] 19.6 hot reload of imported files (modules are cached by name), `onunload` hook, a real `resize`/`pause`/`resume` event API
- [ ] 18.6 Add `quickjs-ng` as an engine in the matrix (`matrix/`) and the explorer registry (8.2): `qjs` binary, version `QJS_VERSION_*`.
- [ ] 18.7 quickjs-ng follow-ups (2026-11-28, after report 4): port qjs-opencv; commit the uncommitted ports (`~/Sources/quickjs/qjs-modules`, `rsenn/skills`, the other qjs-* projects: user's call);
  investigate `TypeError: toPrimitive` on `String(execSync(...))` (both engines, qjs-modules quirk or the rsenn test script); a debugger for ng (port the fork's
  `quickjs-debugger.*` patch, or a DAP over `JS_SetInterruptHandler`, undecided); run the qjs-* test suites on ng, not only load checks; recheck `bool` callback
  typedefs with GCC 14 and the `JS_SetInterruptHandler` box leak (compat header).

## 20. Emscripten flavour of qjs-api-wrap for qjs-sound (request from the qjs-sound session, 2026-12-02, in progress)
Goal: compile qjs-sound's unmodified `quickjs-sndobj.cpp` / `quickjs-stk.cpp` (`~/Sources/quickjs/qjs-sound/`, read only) to WASM
against a QuickJS C API implemented on the JS engine of the browser (handle table, as the napi wrapper). Must run in an AudioWorklet
(no window/document, no fetch: instantiate from bytes). Plan: `~/Sources/quickjs/qjs-sound/doc/plans/wasm-stk-sndobj.md`. Decision: subset first.
Files: `qjs-api-wrap/emscripten.mk`, `emscripten-qjs-wrap.cpp`, `emscripten-qjs-lib.js` (`--js-library`). emsdk: `/mnt/data/opt/emsdk` (emcc 6.0.10).
- [ ] 20.7 shim leaks and costs: atoms are never freed (`JS_FreeAtom` is a no-op, the table only grows) and `JS_NewCFunctionData` data is never freed (`FnRec::data`, g_fns only grows); a mirror costs O(bytes) per call into C (~250 us with a 44100-frame buffer alive, ~30 us with `Module.qjsMirrorIn(false)`): sync only the mirrors a call can have touched, or lazily on first access; fixed 64 MB memory (`ALLOW_MEMORY_GROWTH=0`), measure what growing costs (HEAP views are re-created, typed arrays over the memory detach)
- [ ] 20.8 real Chrome AudioWorklet run: the worklet scope is only simulated in a node `vm` context (`tests/emscripten/worklet.mjs`); qjs-sound's wasm shims exist now (RtAudio, RtMidi, Rt/InetWv*; Inet* were unresolved) and qjs-sound measured Chrome live once (ratio 1.00, 0 underruns, before the deferred frees): re-run `examples/morph-instrument.js` live with the current adapter and report
- [ ] 20.9 qjs-ort in the browser (decision 2026-12-03): `onnxruntime-web` behind a pure JS shim of the qjs-ort JS-facing API; not built through emscripten-qjs-wrap.cpp. Owner: the qjs-ort project (asked to put it in its TODO.md; check that it did). Open there: the API surface to adapt (InferenceSession, Tensor), how the shim is selected (import map or package export), the same script on native qjsm and in the browser
- [ ] 20.10 qjs-modules as the driver of the C API (decision 2026-12-03), done: Promise, BigInt, Eval, JSON, own names, call hooks, iterator_next, libregexp; 9 modules run (`make -f qjs-api-wrap/emscripten.mk modules`, `tests/emscripten/{api,modules}.mjs`). Open modules: `json` and `xml` (link `lib/json`, `lib/xml` C sources), `tree-walker` (syntax error at quickjs-tree-walker.c:636, upstream), `textcode`, `serial`, `sockets`, `misc`, `wasm`, `blob`, `archive`, `digest`, `bcrypt`, `yaml`, `virtual`, `magic`, `syscallerror`, `arraybuffer-sink`, `bjson` untried: try each, list which are web-portable and which need OS calls (child-process, directory, mmap, sockets, gpio are not), extend `modules.mjs` for each that loads
- [ ] 20.11 C API still missing: `JS_ReadObject`/`JS_WriteObject` (no host equivalent of QuickJS bytecode: a fallback serializer or an explicit "unsupported" error; qjs-modules bjson and `src/utils.c` use them), exotic classes (`JSClassExoticMethods`; virtual-properties users), module eval and loading (`JS_Eval` module flag, `JS_SetModuleLoaderFunc`, `JS_EvalFunction` of a module), `JS_EvalThis` with a `this` other than the global object, `JS_SetInterruptHandler`, `JS_SetHostPromiseRejectionTracker` (a no-op now), `JS_ExecutePendingJob` as a real job queue (returns 0 today: C code that spins on it to wait for a promise, qjs-modules `src/utils.c:2643`, ends early and needs an async path in the browser)
- [ ] 20.12 survey the other qjs-* bindings for a browser build (grep 2026-12-03): qjs-opencv (50 classes, BigInt; heavy), qjs-ort (see 20.9), qjs-ffi (BigInt; needs dlopen/libffi: not portable), qjs-lws and qjs-net (sockets: not portable), qjs-nanovg/glfw/imgui/rgfw (GL and a window: a port of its own, WebGL through Emscripten GLES). Decide per project whether a browser build is wanted before writing shim code for it
- [ ] 20.13 report the two bugs in BUGS to the owner of qjs-modules (`qjs-modules-writer-free-cast`: stream-utils.c `writer_free` calls a 1-argument finalizer through a 2-argument cast; deep.c `js_deep_clone` reads a value after `JS_FreeValue`); once fixed there, drop `QM_LINK = -sEMULATE_FUNCTION_POINTER_CASTS=1` from emscripten.mk and delete the BUGS entry
- [ ] 20.14 WASI option (webassembly.sh, wasmtime): no JS engine there, so the shim does not apply; the route is a real QuickJS built with wasi-sdk and the modules registered (`js_init_module_*`), which gives a `qjs` for webassembly.sh. Not started; decide whether it is wanted
- [ ] 20.15 keep `docs/emscripten.md` in step with the build targets and limits when 20.7 to 20.11 land; the README mentions it (done)

## 21. phalanx `repl.js` on SpiderMonkey, V8 and JavaScriptCore (user 2026-12-15, in progress)

Asked: can `~/Sources/phalanx/repl.js` run on a foreign engine through the qjs module wrappers? Answer: it runs on qjs-sm, qjs-v8 and qjs-jsc
(REPL, chat, streaming) with the modules of a shared qjs-modules build. Facts and the recipe are in NOTES.md.

- [ ] 21.6 after 21.3: run phalanx `smoke.sh` step 2 (pty session) with the runner in place of qjsm; real network through `lws.so` (a chat request) on each engine

- [ ] 21.8 (2026-12-16) phalanx `tests/test-*.js` (174, `tests/run-test.sh` with `qjsm` shimmed to the runner): qjsm fails 19 (most need a tty). After registerHooks/node/bun in qjs-sm.c and the JSC embedded-NUL fix, still failing where qjsm passes:
  - [ ] all three: test-exploration (duplicate `probeBrief` declaration in the test) and qjs-jsc test-lag (lib/lag.js parses `at fn` stack lines): sent to the phalanx session 2026-12-16
  - done: test-bounded-task (file:// import), test-shell-ui, test-shish-portable (fetch, Bun), test-file-refs on JSC (an embedded NUL cut a string)
- [ ] 21.7 tools/tests: `make -f qjs-api-wrap/{jsc,v8,spidermonkey}.mk test` is 95 checks now (JS_LoadModule rejects instead of throwing); add a test for JS_DupContext/JS_FreeContext pairing and for JS_ExecutePendingJob on JSC; run phalanx smoke.sh step 2 with a runner

## 22. shish as WASM inside qjs-sm, qjs-v8 and qjs-jsc (user 2026-12-17, queued behind 21.9)

Asked: run shish's WASM builds (`~/Sources/shish/build/{emscripten,emscripten-all,emscripten-shutil}/shish.wasm`,
`build/wasi-ttyshish-web.wasm`, `build/wasm32-unknown-wasi/shish.wasm`) in the three foreign-engine runners. Order:

- [ ] 22.5 `make install ONLY=spidermonkey,v8,jsc` (+ qjs-modules if touched); phalanx smoke.sh and test-context-recovery, test-fetch-json-cache,
  test-openai-stream, test-exploration, test-lag, test-file-refs, test-subagent-dir, test-shish-wasi, test-bounded-task, test-shell-ui,
  test-shish-portable on qjs-sm/v8/jsc vs qjsm
- [ ] 22.6 commit + push js-engines (and qjs-modules if touched), ChangeLog entries, no trailers

- [ ] 22.7 JSC: a lazy global first read inside a module graph with top-level await (other than DOMException, now preloaded) still hangs; the nested drain
  cannot be avoided without `VM::defaultMicrotaskQueue()` (not exported) or a synchronous module link of our own (jsc-qjs-glue.cpp)
- [ ] 22.8 (2026-12-17) `wasi-tty/shish-web.wasm` (`wasi_tty` imports): runs through shish's JS host (`~/Sources/shish/web/wasi-host.js`) on bun, node, deno, qjsm, qjs-sm, qjs-v8, qjs-jsc
  with scripted keys (`tests/wasm/tty.mjs`, in `tests/wasm/run.sh`) and interactively on a terminal on qjsm, qjs-sm, qjs-v8, qjs-jsc, qjs-bun and node (`tests/wasm/shish-tty.mjs`, 2026-12-18; Deno untried).
  Left: (c) the host's VFS is in memory (persistence: section 26): a VFS over the real file system (node:fs, QuickJS os) for `ls /`, `cat file`; (d) phalanx's `lib/wasm-bridge.js` (wasm.so's WASI object) has no
  `wasi_tty` namespace (the installed wasm.so is the WAMR backend); (e) resize while the guest computes is seen only when it next reads or sleeps (no SIGWINCH without an event loop);
  the 5 ms poll of stdin keeps a core lightly busy while idle
- [ ] 22.11 Bun: `os.dup2`, `os.Worker`, `os.waitpid` of a non-child and exit status of a signalled child are not provided or approximate (`matrix/shims/os.mjs`); `import.meta.resolve('quickjs:os')` returns the specifier unchanged on qjsm (qjs-modules)
- [ ] 22.12 Deno and Node get the same plugin: the `quickjs:<name>` rewrite lives only in `matrix/hooks/bun-plugin.js`; node-hooks.mjs and the Deno import map still map bare `os`/`std` the old way
- [x] 22.10 Deno and Node rows of `make -C matrix check` re-run against the extended adapter (51/51, 2026-12-24)

## 23. Website: structure and content (user 2026-12-24)

- [x] nested navigation, "How it works" pages, build and wrapper page per runtime
- [x] in-depth wrapper pages with code snippets, full build-and-deploy pages; origin (Gemini drafts) in the overview
- [ ] `docs/script-runners.md` says 93 wrapper checks, `ChangeLog` says 99: re-run and correct
- [ ] performance page: measure QuickJS against each engine, including the cost of a native call; until then the
      site says "JIT engines", not "faster"
- [x] `README.md` still says the wrappers do not compile; update it
- [ ] run the wrapper tests (`qjs-api-wrap/*.mk test`); Node and Deno import 51/51 modules (2026-12-24)
- [ ] publish: commit and push these docs before syncing the site, the pages link to them on GitHub
- [x] exotic classes on the N-API adapter (`tests/adapter/exotic.mjs`); not done: the `get_prototype`,
      `set_prototype`, `is_extensible` and `prevent_extensions` hooks; none of the users found (qjs-glfw, qjs-lws, qjs-modules, qjs-sound) sets them

## 24. qjs-* modules on txiki.js and other QuickJS-based runtimes (user 2026-12-27, txiki.js proof of concept works)

State: `~/Sources/txiki.js` (84ab142) carries `patches/txiki-native-modules.patch` (not committed there) and is built
in `build/`; qjs-ffi loads and `tests/test-c-function.js` passes (36 tests). See `NOTES.md`.

- [ ] 24.1 `std` / `os`: `test-dlopen-symbols.js` and `test-ffitype.js` of qjs-ffi fail with `could not load 'os'` /
      `'std'`. Decide: shim modules over `tjs.*`, or keep tests and `lib/*.js` runtime-neutral.
- [ ] 24.2 Build each qjs-* module against `deps/quickjs` (quickjs-ng 0.17.0, the local ng tree is 0.18.0), without
      linking `libqjs`, and run its tests. Only qjs-ffi was built. Expected by `grep` for `os`/`std` imports and
      `js_std_*`, not yet proven:
      rebuild only (no hit in shipped code): flow, imgui, ort, rgfw, glfw (`test.js`), sound (demos, tools);
      shipped JS needs a shim: nanovg (`lib/canvas2d.js`), opencv (`js/cvThreadPool*.js`, `cv-worker.js`), debugger
      (most of the tool).
- [ ] 24.3 Need an event-loop bridge (tjs runs libuv, not quickjs-libc's loop): qjs-ffi `js-callback-thread.c`
      (measured: `new JSCallback(..., {threadsafe: true})` throws "threadsafe needs os.setReadHandler"), qjs-lws
      `iohandler.c` and `lib/*.js`, qjs-modules `src/qjsm.c`, `src/utils.c` and `lib/*.js`.
- [ ] 24.4 Offer the loader upstream (saghul/txiki.js). Ask first in an issue: saghul preferred FFI over native
      modules (txiki.js #279 2022, #180 2024). Before a PR (2026-12-27):
      - `ENABLE_EXPORTS` exports 3413 symbols (mbedtls, wasm, uv, sqlite3, not only 250 `JS_*`), so a module linking
        its own copy of one of those libraries can bind to the host's. It can also affect libraries
        `tjs:ffi` loads (risk, not reproduced). Replace `ENABLE_EXPORTS` with `--dynamic-list` for `JS_*`/`js_*`
        (macOS `-exported_symbols_list`), then check size.
      - build option, a CMake-built test fixture in `tests/`, `website/docs/guides/modules.md`, macOS; Windows out
        of scope or separate.
      - say in the issue: a `.so` is tied to the bundled quickjs-ng version; qjs-ffi is a weak demo (overlaps
        `tjs:ffi`). Untested: txiki's test suite, `tjs compile` executables, macOS, any other module.
      - works already: `file://` specifier, 5 worker start/terminate rounds importing `ffi.so`.
- [ ] 24.9 `qjs-txiki` is built and installed (2026-12-27). Left: modules other than qjs-ffi (a build recipe per
      project with txiki's quickjs-ng, then list them in `txiki.mk` or through the project steps of `make stack`),
      lazy loading instead of all at start-up, aarch64/macOS (the shim reads `/proc/self/maps`), a better way to get
      `ctx` than scanning for the closure (in traces the callback address was the closure struct itself, so
      reading it directly could replace the scan of memory other threads may unmap).
- [ ] 24.5 njs/nginx has `load_js_native_module`: try qjs-ffi there (check how `JS_*` resolves with `RTLD_LOCAL`).
- [ ] 24.6 nx.js, QuickBEAM, RongJS (from the quickjs-ng projects page): not inspected.
- [ ] 24.7 LLRT: the released musl `+crt-static` build cannot load a `.so`; a custom glibc build with rquickjs's
      native loader is unverified for 0.15. Javy and WasmEdge-QuickJS are wasm: static linking. Decide what is wanted.
- [ ] 24.8 Matrix column and a `docs/runtimes/txiki-*.md` page once 24.2 is done.

## 25. qjs-* native modules in the browser through quickjs.wasm (user 2026-12-27, question; nothing decided)

- [ ] 25.1 Decide: one static `qjs.wasm` per module set (recommended default) or `MAIN_MODULE` plus side modules
      for the large ones. `~/Sources/quickjs` sets `CONFIG_DLFCN` and `BUILD_SHARED` off for Emscripten today.
      Probe result in `NOTES.md`. Not tried: a real qjs-* module, a browser (asynchronous loading), `MAIN_MODULE=2`.

## 26. Backends for the file system of shish's WASM build (user 2026-12-27)

The browser build does not have a live file system: `web/wasi-host.js` keeps a tree in memory and
`web/wasi-host-idb.js` saves a snapshot of the whole tree to IndexedDB.

- [x] 26.1 (2026-12-27) The same snapshot contract in SQLite through `dbi.js`: `tests/wasm/vfs-store-dbi.mjs`,
      `tests/wasm/shish-tty.mjs --db=FILE`, a case in `tests/wasm/run.sh`.
- [ ] 26.2 Decide (user): a live backend, one request per file operation. `createHost` does not call the methods of
      `vfs`, it reads `vfs.tree` and the `entries`, `data` and `size` of its nodes, so it needs a node-level interface in
      `~/Sources/shish/web/wasi-host.js` (a change in shish) and a synchronous driver (module `sqlite`; `dbi.js` is async
      and nothing awaited runs while the guest does).
- [ ] 26.3 A save rewrites every row and file content. Write only what changed once the tree is large enough to matter.
- [ ] 26.4 MySQL and PostgreSQL: their `dbi.js` drivers make no progress while the guest runs; a save could be queued
      and sent after `start()`, or go through a worker. Not tried, the column types differ too.


## 27. `node:v8` and `structured-data` for qjsm (in ~/Sources/qjs-modules)

- [x] 27.1 `lib/structured-data.js` (codec with `register()` for custom classes) and `lib/node/v8.js` over it; tests,
  docs, ChangeLog; fresh build runs `@b9g/indexeddb` with its source unmodified. Installed 2026-12-27. Existing build dirs
  cache `BUILTIN_MODULES`, so they need `cmake -UBUILTIN_MODULES .`.
- [x] 27.2 `lib/worker.js` sends messages, `workerData` and environment data through the codec; worker, codec and
  `node:v8` tests pass. Committed and pushed in qjs-modules (435d016e, 7e19539b).
- [ ] 27.3 `~/Sources/wild-beauty/lib/rpc.js` to use the codec: handed to the `wild-beauty` session (2026-12-27), its
  work now.

## 27. WASM: one static qjs.wasm / qjsm.wasm (user 2026-12-28)

- [ ] Targets `emscripten` and `wasi` of the menu: build quickjs and every enabled qjs-* statically (`.a` / objects)
  and link them into one `qjsm.wasm` (or `qjs.wasm`) in a final step of `make stack --build`. Notes: the shared cmake
  `QuickJSModule.cmake` already forces static modules for WASI/Emscripten; see `quickjs-native-bindings/build.md`.
- [ ] WASI: `qjs-modules` builds through `make stack` and `qjsm.wasm` runs (`wasmer run --volume DIR:/w`), verified
  2026-12-28 with qjs-modules 750fedc8. `qjs-sound` (enabled by the user in `configs/wasi_defconfig`) fails to
  configure: `emscripten/emscripten.h` and `netdb.h` not found.
- [ ] `make menuconfig BR2_CONFIG=file` is silently ignored: the `Makefile` always uses `.config` (user hit it
  2026-12-28).
- [ ] `make check-config` reports STALE `QUICKJS_GIT_URL` (seen 2026-12-28).

## 28. labsound, stk, sndobj of qjs-sound inside `qjsm.wasm` (done 2026-12-28)

Menu option `PROJ_modules__QJSM_SOUND`; test `tests/kconfig/qjsm-sound.sh`.

- [ ] C++ throws in LabSound/STK abort (`qjs-sound/wasi-cxa-abort.c`): catching them needs a wasm
  exception-handling build of the libraries, the bindings and the runtime.
