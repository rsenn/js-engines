# TODO — JS Engine Compatibility API Wrapper for QuickJS Native Modules

## 1. Engine Build Scripts
All scripts build vanilla sources out-of-tree and end with a smoke test. Re-runnable (they resume).
- [x] `build-spidermonkey.sh`: SpiderMonkey ESR 153 (submodule `spidermonkey`, mach + mozconfig, local cbindgen).
  Verified from a clean objdir: `build/spidermonkey-esr153-obj/dist/bin/js` runs, `libjs_static.a` + `libmozjs-153.so` built.
  The 45.0.2 recipe is kept in `NOTES.md` as history; the tarball logic and the hand-patched tree are gone.
- [x] `build-v8.sh`: V8 15.9, GN + Ninja, **GCC** (stock clang rejects Chromium's patched-clang flags). Verified: `v8/out/x64.release/d8` runs, `obj/libv8_monolith.a` built.
  - Needs `gclient sync --nohooks` (root: `./.gclient`; the old `v8/.gclient` has the wrong root and can go).
  - Script removes the hand-made symlink `third_party/googletest/src` and stashes local edits in dependency
    checkouts (`third_party/icu`: `git stash list` there).
  - args: no sandbox, no temporal/icu4x (rust), no partition_alloc (GCC 16 missing `<cstddef>`),
    no cppgc object-section gcinfo (GCC section type conflict), libstdc++.
  - `build-v8-cmake.sh` was removed (`v8/CMakeLists.txt` only builds cppgc).
- [x] `build-jsc.sh`: JavaScriptCore (JSCOnly) via the WebKit tree, build dir `build/jsc`. Verified: `bin/jsc` runs,
  `lib/libJavaScriptCore.so` built (clang).
  - The old `WebKit/WebKitBuild/JSCOnly/Release` was configured from `/home/roman/Sources/js-engines`
    (tree moved) and is stale; the top-level `JavaScriptCore/` dir is not standalone.

## 2. Module Loader for Shared Objects (`.so`)
- [ ] Implement a shared library module loader (`dlopen` / `dlsym` / `dlclose`) matching QuickJS module loading interface (`js_init_module_<name>` or standard C extension entry points) for:
  - SpiderMonkey
  - V8
  - JavaScriptCore
- [ ] Handle symbol resolution for QuickJS C API functions called by native modules (e.g. `JS_NewCFunction`, `JS_NewClass`, `JS_SetOpaque`, etc.).

## 3. Compatibility API Wrappers (`./qjs-api-wrap/`, copied from `~/Desktop/qjs-api-wrap/`)
Experiment makefiles: `make -C qjs-api-wrap -f {jsc,v8,spidermonkey}.mk [check]`. State on 2026-11-18: all three compile.
- All three link a `.so` (SM also needs `libjsrust.a`; V8 needs the PIC build, `v8_monolithic_for_shared_library`, done 2026-11-18).
- No wrapper has a test yet (no header with the QuickJS API, no sample native module); "works" is unverified.

- [ ] **SpiderMonkey Wrapper (`sm-qjs-wrap.cpp`)**:
  - Implement full value conversion (`to_sm`, `to_qjs`), reference counting (`JS_DupValue`, `JS_FreeValue`), exception handling, property access, and C function dispatcher (`sm_cfunc_dispatcher`).
  - Implement object classes and opaque data storage (`JS_NewObjectClass`, `JS_SetOpaque`, `JS_GetOpaque`) using SpiderMonkey internal slots / private data.
- [ ] **V8 Wrapper (`v8-qjs-wrap.cpp`)**:
  - Complete isolate/context scope handling across all wrapper methods.
  - Implement internal field mapping for `JS_SetOpaque` and `JS_GetOpaque`.
  - Fix exception throwing and return value handling in `v8_cfunc_dispatcher`.
- [ ] **JavaScriptCore Wrapper (`jsc-qjs-wrap.cpp`)**:
  - Complete object private data payload storage for `JS_SetOpaque` and `JS_GetOpaque`.
  - Fix exception propagation and context protection.

## 4. Testing & Integration
First test modules: `~/Sources/quickjs/examples/` (`fib.c`, `point.c`, `test_fib.js`, `test_point.js`); the API surface they
need is listed in `NOTES.md` ("Test modules"). All knowledge gathered so far is in `NOTES.md`.
- [ ] Test loading and executing a sample QuickJS native module across all three engine wrappers.
- [ ] Verify memory management (no leaks under ASan/valgrind) and correct finalization behavior.

## 5. Repository setup
- [x] `git init -b main`; `.gitignore` (build/, .gclient*, .gcs_entries, .cipd/, du.txt, tarball, stale JavaScriptCore/).
  The two `2026-11-17-*.txt` chat exports stay untracked.
- [x] Submodules (adopted existing clones, `ignore = dirty`): `v8` @ 87b0595e60b, `WebKit` @ c275395462b,
  `spidermonkey` (mozilla-firefox/firefox, esr153, shallow) @ 7a005ddca7c. Build scripts run `git submodule update --init`.
- [x] No source patches needed (flags only), hence no `.diff` files. Local edits in the v8 checkout (`DEPS` URL rewrite,
  `gen_cmake.py`) are not part of the pin. WebKit working-tree state was never fully checked (`git status` takes
  minutes there); the build used the tree as it was.
- [ ] Remove the leftover `v8/.gclient` (wrong root) and the unused nested `v8/v8/` when convenient (user's files, untouched).
- [x] Upstream: bare repo `/var/lib/git/js-engines.git`, `origin`, push `main` (see `git log`).

## 6. Project: QuickJS-API compat library for `~/Sources/qjs-*` bindings (planned 2026-11-18)
Goal: run the unmodified `qjs-*` C bindings (qjs-modules, qjs-sound, qjs-ffi, qjs-opencv, qjs-lws, ...) on SpiderMonkey, V8
and JSC (JIT, DSP speed). Approach: one drop-in `quickjs.h` + `libqjs-compat` per engine; bindings stay unmodified.
Survey: ~278 distinct `JS_*` symbols, dominated by CFUNC/CGETSET tables, `JS_SetPropertyFunctionList`, class/opaque APIs,
`JS_ToInt32/Float64/CString`, `JS_Throw*`, `JS_AddModuleExport`; ~60 uses of `JSValue` internals (`JS_VALUE_GET_PTR/TAG`, `JS_MKPTR`).
- [x] PoC (`poc/`): real `quickjs.h`, `point.c` unmodified on SpiderMonkey, `make -C poc` passes (see `poc/README.md`).
- [ ] `JSValue` design: keep the 16-byte struct; scalars unboxed, objects/strings via refcounted box with the refcount at `ptr-4`.
      Decide a cheaper handle scheme than `PersistentRooted` per value (needed for DSP hot paths).
- [ ] Hard parts, in risk order: object lifetime/finalizers (refcount vs tracing GC, `JS_FreeRuntime` ordering); exceptions
      (`JS_EXCEPTION` + pending slot); ArrayBuffer/TypedArray zero-copy (`qjs-sound`); Promises/job queue (`qjs-lws`);
      module loading (`dlopen` + `js_init_module`, ES import); proper `TypeError`s; multiple contexts.
- [ ] Order: SpiderMonkey -> V8 -> JSC. Pilot bindings: `qjs-sound`, then `qjs-ffi`; `qjs-lws`/`qjs-glfw`/`qjs-imgui` last.
- [ ] Tests: conformance suite per API group, run on QuickJS (reference) + 3 engines; then the examples, then real bindings; ASan/valgrind.
- [x] V8 PIC rebuild done (`libqjs-v8.so` links). [ ] Port the PoC to V8 and JSC.
- [ ] Retire/merge `qjs-api-wrap/*.cpp` (hand-written API that is not `quickjs.h`-compatible) into this design.

## 7. Plan: engine choice as a build option of qjs-opencv / qjs-sound / qjs-lws (idea 2026-11-18, nothing started)
Goal: an adopter who finds one of these on GitHub builds it for QuickJS, SpiderMonkey, V8 or JSC (`-DQJS_ENGINE=...`);
js-engines provides the shared cmake infrastructure (see `~/Sources/rsenn/skills/quickjs-native-bindings/cmake/`).
- Seam: the `QUICKJS_*` variable contract of `find_quickjs()`. A non-quickjs engine = js-engines supplies a prefix with
  `quickjs.h`, `cutils.h`, `libqjs-<engine>` and a host (`QJS`/`QJSM` equivalent); bindings keep `make_module()` unchanged.
- [ ] `cmake/BuildJSEngine.cmake` (+ `FindQuickJS.cmake` dispatch on `QJS_ENGINE`), synced via `cmake/MANIFEST`; the `build-*.sh`
      become its backend. Adopter paths: `JS_ENGINE_ROOT=<prebuilt SDK>` | system package (mozjs-N, libjavascriptcoregtk) | full build.
- [ ] CI that publishes prebuilt per-engine SDKs (WebKit clone is 13 GB, V8 ~1 h): adopters should not have to build engines.
- [ ] Host executable per engine: `.so`/`.js` module loader (TODO section 2), Promise jobs, event loop (qjs-lws), `console`.
- [ ] Audit first: per project, the `quickjs.h` symbols/macros and internals used (46-70 internal-looking uses each, plus `cutils.h`,
      `js-utils.h`, `js-typedarray.h`); coverage report vs. what the compat layer implements. Tools (JS, run on qjsm): `nm-symbols.js`
      on built `.so` modules = exact imported `JS_*` symbols, same on our shim = implemented list (diff = work left);
      `source-scanner.js` / `extract-c.js` / `extract-structs.js` (`~/Sources/quickjs/qjs-modules/utilities/`, see tool-registry) for
      sources and internals use.
- [x] Symbol audit tool: `tools/qjs-symbol-audit.sh` (nm on built modules in `/usr/local/lib/x86_64-linux-gnu/quickjs/` vs what the shims export).
      Result 2026-11-18 for labsound, stk, lws, opencv, sndobj, portmidi: 91 public functions imported, 59 not yet in the shims (44
      exported: 32 of the 91). Only non-quickjs.h symbol: `js_std_loop` (lws). Missing per module: labsound 28, stk 24, lws 50, opencv 41,
      sndobj 22, portmidi 29.
- [x] Core milestone done 2026-11-18 in the N-API shim (not yet in the SpiderMonkey shim): the 16 functions + ~45 more (atoms, properties,
      arrays, ArrayBuffer/TypedArray, Call/CallConstructor/Invoke, BigInt64, promise capability, CFunctionData, module export lists,
      dbuf_*/unicode_* via cutils.c). `tools/qjs-symbol-audit.sh` against `qjs-napi.node`: stk, sndobj, portmidi, opencv, labsound have 0
      missing; lws misses JS_LoadModule, JS_PromiseState, JS_PromiseResult (N-API cannot read a promise's state; js_std_loop/JS_ExecutePendingJob
      are stubs because Bun/Deno own the loop).
- [x] N-API loader addon done: `qjs-napi.node` (`make -f qjs-api-wrap/napi.mk loader`): `load(path)` dlopen()s an UNMODIFIED prebuilt module.
      Tricks: promote itself to RTLD_GLOBAL (Bun/Deno dlopen RTLD_LOCAL); built with SONAME libquickjs.so.1.4 so glibc reuses it for the
      modules' DT_NEEDED (real QuickJS never loads; an unimplemented function fails at dlopen with "undefined symbol", not a crash).
- [x] Conformance test `tests/adapter/run.sh`: same prebuilt stk.so + opencv.so on QuickJS (reference), Bun and Deno give identical JSON.
- [x] DEEP LEARNING PROVEN (2026-11-18): an ONNX segmentation model (u2netp.onnx, qjs-opencv/models) runs through OpenCV 5 DNN in the unmodified
      opencv.so on QuickJS, Bun and Deno with identical results (circle saliency inside 0.999998 vs outside 0.000006), in tests/adapter/run.sh.
      Other local models to try: mobile_sam (encoder + mask decoders), yolov8n (~/Sources/plot-cv/models), inpainting (lama, migan).
      Second ONNX path for Bun: onnxruntime-node (N-API addon, unverified on Bun/Deno) or a qjs-onnxruntime binding (runs on QuickJS and,
      through the adapter, on all three); OpenCV DNN covers only a subset of ONNX ops.
- [ ] Same milestone in the SpiderMonkey shim (poc/qjs-sm.cpp): port the new functions; loader = the PoC host.
- Findings to pass on: (1) qjs-opencv `js_barcode_detector.cpp:274-275` exports one value under two names with a single reference (needs
      JS_DupValue; the shim tolerates it); (2) the installed `labsound.so` does not load even on plain qjsm (undefined `lab::IIRFilterNode`
      symbols: stale/inconsistent build); (3) `cv.Scalar` is not subclassable on QuickJS ("parent prototype must be an object").
      Runtime quirks: Bun ignores the object a native constructor returns (constructors are therefore JS wrapper functions);
      Deno's napi_get_new_target gives undefined, not NULL.
- [ ] Binary-adapter conditions (the same prebuilt module `.so` loads on any runtime that has the shim; no per-runtime rebuild, still one
      build per OS/CPU): (1) ABI, not just API: inline code baked into the modules (JS_DupValue/FreeValue refcount at ptr-4, JS_NewInt32
      tags) so the shim must match the JSValue layout, tag numbers and refcount position of the quickjs.h the modules were built with:
      static_assert the constants against quickjs.h, refuse modules from another layout; (2) scan sources + disassembly for code that
      dereferences JSObject/JSString/... through the pointer (nm cannot see it; would crash on a shim handle); (3) run each module's own
      tests on every runtime (GC timing differs from refcounting).
- [ ] Distribution model (user insight 2026-11-18, "real leverage"): few people will build qjs-modules; ship prebuilt module binaries (one
      per OS/CPU) plus the adapter. Bun/Deno: N-API is ABI-stable, so ONE prebuilt adapter `.node` per platform serves both, nothing to
      compile (npm packages with per-platform optionalDependencies like esbuild/sharp/@napi-rs). SpiderMonkey/embedded: adopter compiles
      only the small adapter against their engine (prebuilt engine SDKs help). Obligations: per-module license metadata + SBOM (some
      bindings wrap GPL/LGPL libs, e.g. rubberband, aubio, soundtouch, sndfile: may need separate downloads); checksums, signed
      releases, reproducible builds (same evidence as the qjs-lws security item).
- [ ] Benchmark before committing, three DSP patterns on QuickJS / SpiderMonkey / V8 / JSC (STK-style classes):
      (a) JS -> native `tick()` per sample, (b) JS subclass overriding `tick()` called from native per sample (upcall),
      (c) DSP kernel written in JS over a Float32Array per block (pure JIT). The heavy work is native, the JIT only helps JS glue.
      The PoC allocates per call (vector + Box + PersistentRooted), so its numbers are pessimistic until the handle scheme is fixed.
- [ ] Handle scheme for the hot path: pooled pre-rooted slots for borrowed `this`/`argv`, doubles unboxed; later opt-in fast calls
      (`JS_CFUNC_f_f` -> V8 Fast API / SpiderMonkey JIT info). Bindings should offer block APIs (`tick(StkFrames)`, `process(Float32Array)`).
- [ ] GC finalization is not deterministic (QuickJS refcounting is): bindings holding devices/buffers need an explicit `close()`.
- Driver (user, 2026-11-18): **reach** is the main idea for all 3 bindings, speed is secondary. Rank backends by who already has the runtime.
  Node is NOT a target (user: old, bloated, obsolete). Bun (JSC) and Deno (V8) both load N-API addons and bring their own JIT
  engine, so an N-API backend reaches JSC+V8 users without our engine builds. SpiderMonkey has no N-API runtime: only via our
  embedded build. The embedded engines (js-engines) serve standalone/embedded users and need prebuilt SDKs.
- [x] First N-API example done 2026-11-18: `qjs-api-wrap/napi-qjs-wrap.cpp` + `napi.mk` + tutorial; unmodified point.c + test_point.js PASS on Bun 1.4.2 and Deno 2.9.7. Remaining below.
- [ ] `quickjs.h` on Node-API backend, tested on Bun and Deno (Deno needs `--allow-ffi`; their N-API coverage is incomplete, test each
      call). PoC like `poc/`: unmodified point.c + test_point.js; check handles/scopes, `napi_wrap` opaque, `new_target` subclassing,
      typed arrays/Buffers zero-copy. qjs-lws fits the libuv loop, qjs-opencv returns Buffers. npm prebuilds per platform.
- Open: Deno/Bun also have FFI (`Deno.dlopen`, `bun:ffi`), a C-ABI route without N-API; not planned, mentioned for completeness.
- qjs-lws is the exception (user, 2026-11-18): low-level C module mirroring libwebsockets' C API, with a WHATWG- and Bun-compatible JS
  layer on top. Bun/Deno already ship WebSocket/fetch/Bun.serve, so no Bun/Deno/N-API backend is needed for it; its reach is the other
  direction: Bun-style handlers on QuickJS for embedded/audited deployments. Pitch: tiny, auditable libwebsockets C core.
- [ ] lws: conformance suite run against qjs-lws and Bun/Deno (and WPT where applicable): publish pass rate = evidence of compat.
- [ ] lws security evidence: fuzz harness (OSS-Fuzz), ASan/UBSan CI, reproducible builds, SBOM, short threat model.
- [ ] Demo: browser (webcam/mic) -> WebSocket -> server qjs-opencv / qjs-sound -> back; same JS on both sides.
- Order (revised): audit -> `QJS_ENGINE`/N-API for qjs-opencv and qjs-sound (the real gap-fillers on every runtime) -> opencv.js
  tutorials run unchanged + benchmark vs opencv.wasm -> qjs-sound (block API) -> embedded engines (SpiderMonkey/V8/JSC) last.
- Engine API drift: pin the compat layer per engine version (ESR major, V8 milestone).

## 8. Product idea: "js-engines" as an explorer + SaaS (decided by the user 2026-11-18, design only)
A Compiler-Explorer-like tool for JS runtimes, a bit like jsfiddle but server-oriented (could supplement jsfiddle-style sites as their
server-side processing part, plus a tiny browser-side IDE). Instead of a disassembly view: profiling, call trace, performance metrics.
Runtimes selectable per pane: QuickJS and N-API based ones (Bun, Deno), SpiderMonkey, "more would be cool" (candidates: Moddable XS,
JerryScript, Duktape, Hermes, Boa, LibJS). Demos: isomorphic web apps on a multimedia stack (WebAudio + OpenCV) whose processing can be
moved between browser and server (qjs-sound / qjs-opencv server side, WebAudio / opencv.js browser side).
- [ ] 8.1 Runner CLI first (no UI): `run --engine=<id> script.js --profile --json` -> stdout, timing, profile, trace in ONE format
      (Chrome .cpuprofile or speedscope JSON). Per-engine profiling: V8/Deno CPU profiler + DevTools protocol, JSC/Bun Web Inspector,
      SpiderMonkey profiling hooks, QuickJS none -> measure at the compat-shim boundary (JS time vs native time, call counts), which
      is also the DSP benchmark of section 6/7.
- [ ] 8.2 Engine registry: id, version, how to run; start with QuickJS, SpiderMonkey, Bun, Deno (binaries exist); prebuilt engine images.
- [ ] 8.3 Abuse policy + sandbox (user decision 2026-11-18): user-defined SERVER snippets only run after strong identification (strict OAuth +
      other measures) or even a reviewed subscription; everyone else only gets PREDEFINED server-side features through generic secure
      routers. Tier 0 (anonymous): no server code; declarative routers (name, input schema, size/rate limits, curated models only,
      capability = only the actions it names, input validated before it reaches native code, audit log). Tier 1 (identified/reviewed):
      user snippets, STILL sandboxed (review is a layer, not a replacement): throwaway per-run sandbox (nsjail like Compiler Explorer,
      gVisor or Firecracker), limits on time/memory/processes/network/files; revoking a subscription stops its snippets at once.
      Native OpenCV/lws parsing of untrusted data widens the attack surface.
      Refinement (user, same day): trying things out and profiling does NOT need custom server code. Tier 0 routers take parameters or a
      declarative pipeline (stages, order, where each runs), not code. Custom server code only on request; the requester explains what
      for (that explanation is the review input).
      Long-term sandbox idea (user): WebAssembly. Untrusted Tier 1 snippets as QuickJS-in-wasm under a server wasm runtime (wasmtime/
      wasmer/WAMR): memory-safe, no kernel attack surface, hard memory limit + fuel/epoch compute limit, WASI capabilities (no network/
      files unless granted), cheap throwaway instance per run; compute/memory will keep growing so the overhead shrinks in relevance.
      Watch SIMD/threads and DL inference (wasi-nn). Native adapter path stays for trusted, curated routers.
- [ ] 8.4 Web UI: lean editor (CodeMirror), engine picker, side-by-side panes, flame graph + metrics table, permalinks (short links),
      embed mode; server runs on qjs-lws itself (dogfooding).
- [ ] 8.5 Isomorphic demos + placement metric (where is it faster, incl. WebSocket transfer cost). qjs-sound's `labsound` binding is
      already Web Audio shaped (AudioContext, OfflineAudioContext, main nodes, AudioParam; same script runs in the browser; checked
      against the Web Audio test suite). opencv.js compat of qjs-opencv exists.
      - Offline render diff: same graph rendered by browser Web Audio and by server LabSound `OfflineAudioContext` (no audio device,
        deterministic, works in a sandbox); compare waveforms/numbers = visible conformance check.
      - Gap: no AudioWorklet/ScriptProcessorNode seen in quickjs-labsound.cpp. A worklet facade (`process(inputs, outputs, params)`
        per 128-frame block over Float32Arrays) is the block-API pattern where JIT engines win and what isomorphic custom DSP needs.
      - Web MIDI: needs a JS facade over qjs-sound's `portmidi` module (`navigator.requestMIDIAccess({sysex})`, `MIDIAccess` with
        `inputs`/`outputs` maps, `MIDIInput.onmidimessage` with Uint8Array `data` + `timeStamp`, `MIDIOutput.send(data, timestamp)`,
        `statechange`). PortMIDI is poll based (`Pm_Poll`/`Pm_Read`): needs a timer/event-loop pump (same host event loop as qjs-lws);
        convert PortMIDI ms timestamps to `performance.now()` terms. No hardware in a sandbox: use PortMIDI virtual ports and forward
        browser MIDI events over a WebSocket (isomorphic MIDI demo).
      - Graphics/UI: qjs-nanovg (also emscripten-built: `qjs-nanovg/web/` has nanovg-web.c, glfw.js shim, asyncify.js, compat-diff.js,
        binding_coverage.js; server side `lib/canvas2d.js` = Canvas2D shim) -> same scene in browser and headless on the server,
        pixel diff like the audio offline diff, plus server-side canvas rendering streamed to the browser (frame-time metric).
        Sandbox needs headless GL (Mesa llvmpipe/OSMesa or EGL without display; qjs-glfw needs a window or xvfb). qjs-imgui over a
        WebSocket (draw lists on the server, drawn in the browser) is a later idea.
- [ ] 8.7 Analysis panes instead of a disassembly view, from the existing tools (JS, run on qjsm, so runner/backend can be JS):
      API surface per engine (`runtime-diff.js`, `list-exports.js`, `api-surface.sh`, `describe*.js`; `describe-browser.js` runs in
      the browser), AST (`parse-ast.js`), import graph (`resolve-imports.js`), dead code (`deadwood.js`, `unused-functions.js`),
      formatting (`highlight.js`, `jsonpp.js`); later a binding-stub pane from `qjs-ffi/tools/gen-bindings`.
- [ ] 8.8 Real use-case demo (user 2026-11-18: "real leverage when the demo shows networked CV + DSP"). Two production systems already use the
      stack: `~/Sources/wild-beauty` (Bun server; browser has opencv.js `lib/opencv-5.0.js` + wand/lasso tools; server runs
      `qjsm opencv-imgproc.js` as a SUBPROCESS, spec `docs/opencv-imgproc.md`; `docs/FIELD.md` plans field records/species maps, auto-ID
      explicitly out of scope there) and `~/Sources/glassloom` (browser audio workstation on AudioWorklets; `qjsm tonnetz/cli.js` blocked
      by the labsound compressor assertion, see qjs-sound BUGS). Order: (1) wand split: live preview in browser opencv.js, final cutout
      on the server with qjs-opencv loaded IN-PROCESS on Bun through the adapter (drops the subprocess): latency/bytes per placement;
      (2) glassloom render parity: same patch via browser OfflineAudioContext vs server labsound, waveform diff (needs the compressor fix);
      (3) showpiece "identify in the field": phone does cheap CV/DSP preprocessing (opencv.js features, worklet spectral peaks), server
      matches against a database, result on the field map; needs a product decision (wild-beauty rules out auto-ID for now) and the
      data rules of FIELD.md item 6. In all: the explorer shows the same pipeline with the split point moved + ms and bytes per placement.
      KILLER USE-CASE (user 2026-11-18): CV + DSP in the browser, a deep learning model on the server. Server side exists: qjs-opencv
      `opencv.so` links OpenCV 5.0 dnn (libopencv_dnn.so.501, readNetFromONNX/blobFromImage; CPU only, no CUDA linked). Phone sends a compact
      tensor (opencv.js crop/normalize, worklet spectral peaks/mel), server runs the ONNX model, returns labels/mask/vector path; explorer
      shows ms + bytes + phone CPU per placement. First models: segmentation (wild-beauty cutout spec lists an ONNX method), then
      classification. Watch: OpenCV DNN covers only a subset of ONNX ops (check per model; audio models may need onnxruntime = another
      binding); GPU path and cost for a public SaaS; user-uploaded ONNX models = attack surface (8.3), start with curated models only;
      "features instead of raw media" is not a privacy guarantee. Engine speed matters little here (native inference), reach matters.
- [ ] 8.9 "Server in the browser" (user 2026-11-18): the whole QuickJS stack compiled to wasm, run in a Web Worker as a virtual server.
      Third placement next to browser main thread and real server (measures wasm vs native on the same pipeline); no server cost or
      abuse risk for Tier 0 (runs in the visitor's own browser sandbox), offline, shareable. Caveats: QuickJS in wasm has no JIT, native
      libs (OpenCV/LabSound/STK/SndObj) run near native with SIMD; no dlopen in plain wasm, so modules are linked per bundle (the
      binary-adapter idea does not apply; Emscripten MAIN_MODULE/SIDE_MODULE is the later option); qjs-lws cannot open sockets in a
      browser: loopback transport (MessageChannel) behind the same router interface. Start from the qjs-sound Emscripten PoC (STK, SndObj),
      opencv.js and the existing `wasm.so` module.
- [x] 8.6 Decision (user + Claude, 2026-11-18): ONE repo, no second project. js-engines is both the build repo and the explorer.
      Submodules stay opt-in (build-*.sh init only the engine they need), so UI/runner work never fetches WebKit. Layout to grow into,
      nothing moved yet: root `build-*.sh` + engine submodules; `poc/`, `qjs-api-wrap/` (maybe `compat/` later); `runner/` (8.1);
      `web/` (UI + service, later). Revisit a split only for a real reason (heavy web dependency tree, or adopters of the shared
      cmake layer who want it without the explorer).

## 9. Build matrix (`matrix/`, shell + make only; started 2026-11-18)

Goal: `import 'stk'` / `'opencv'` / `'nanovg'` ... by bare name on Bun, Node, Deno (SpiderMonkey later) through the N-API
adapter, with the qjs-* projects' own tests as the conformance suite.

State: adapter + generated ESM shims work; 31 of 34 prebuilt modules import on bun, node and deno. Uncommitted: matrix/, shim edits.

Order agreed with the user (in progress: step 4, then 5):
1. [x] record these tasks here
2. [x] skip imgui (broken, unmaintained, the user uses glfw + nanovg) and ffi (Bun/Deno have their own FFI) via `SKIP`;
       labsound stays skipped (broken installed binary, not our bug)
3. [x] `make -C matrix help` (runtimes found, modules ok/skipped with reasons), selection by `RUNTIMES=` and `MODULES=`,
       `matrix/README.md`
4. [~] glfw + nanovg conformance: DONE `make -C matrix test` (qjs-nanovg/test/render.js --dump on bun, node, deno is byte-identical
       to qjsm, via matrix/run-script.mjs which provides `scriptArgs`). Open: Canvas2D layer (`lib/canvas2d.js` needs the
       `dom` module and window/document globals), examples/planets.js, check that a window really opens on a display
5. [~] `std`/`os` shims (matrix/shims/{std,os}.mjs; Bun needs an onLoad rewrite for `os`, it cannot override builtins) and
       `matrix/tests/run-tests.sh <dir> test.js...` (exit code per runtime compared with qjsm) DONE; opencv tests that pass
       on qjsm (morphology_3, rotated_rect, barcode) also pass on bun/node/deno. Open: most opencv tests fail or need
       GUI/data even on qjsm (find out which are fixable), qjs-lws tests (need tinytest, subprocess-utils, os.exec/waitpid),
       qjs-sound tests (location unknown, not in qjs-sound/unittests), pass/fail table in `make test`
Later: SpiderMonkey row (port the core milestone to poc/qjs-sm.cpp), JS_LoadModule for lws.

## 10. Requirements and research added 2026-11-18 (user; nothing started, step 5 of section 9 is still the active task)

Guiding principle: **orthogonality / isomorphism**. A qjs-* module is written once (its C/C++ source and its QuickJS API) and
reaches every target through an adapter, never through a hand-written per-target binding. Targets so far: QuickJS (native),
Bun/Deno/Node (N-API adapter, done), SpiderMonkey (shim, partial), browser (open, see 10.4).

10.1 Lazy vendoring of the qjs-* modules (requirement)
- js-engines clones qjs-* modules on demand (plain `git clone`, NOT submodules) into a vendor dir under `build/`, and builds
  them itself. Needs: a manifest (name, url, pinned ref, build options, which targets it supports), shallow clones,
  `make vendor-<name>` / `MODULES=` driven, offline reuse, a way to point at a local checkout (`~/Sources/qjs-*`) instead.
- Research: the qjs-* projects are cmake projects with their own vendored third-party libs (`BUILD_QUICKJS`, `BUILD_<LIB>`,
  FindQuickJS/BuildQuickJS). How do we build them against OUR adapter headers (real quickjs.h, adapter replaces libquickjs)
  instead of a real libquickjs? Which cmake options already exist for that, what has to be added in the qjs-* projects.
- Research: license metadata per module/library (GPL/LGPL libs: rubberband, aubio, soundtouch, sndfile) in the manifest.

10.2 Emscripten adapter in C++ instead of the web/ binding (research, then decide)
- Idea: implement the QuickJS C API for wasm the way napi-qjs-wrap.cpp does it for N-API, with the browser's own JS engine
  as the engine (handle table on the JS side, imports via EM_JS/embind or plain wasm imports). Then the REAL qjs-nanovg C
  source is compiled with emscripten (nanovg GL3 -> WebGL2 via -sFULL_ES3, glfw -> -sUSE_GLFW=3 or the existing glfw shim)
  and `qjs-nanovg/web/` (hand-written nanovg.js 27K + nanovg-web.c + compat layers) can go away: one binding less to maintain.
- Questions: (a) wasm32 JSValue ABI (NaN boxing, 8 bytes, vs the 16-byte struct of x86_64: the box/refcount trick must be
  re-derived for JS_PTR64 undefined); (b) sync C-calls-JS-calls-C across the wasm boundary, Asyncify cost vs
  emscripten_set_main_loop for render loops; (c) performance of the handle table for per-frame nanovg calls (hundreds of calls
  per frame); (d) which modules can work at all (nanovg, glfw, stk, sndobj, aubio, soundtouch, samplerate: yes in principle;
  opencv: size; portaudio/portmidi: Web Audio/Web MIDI facades, see 8.5); (e) the same wasm runs on Bun/Deno/Node and
  SpiderMonkey, so it is also a portable fallback target (and a sandbox, see 8.3); (f) compare with qjs-nanovg/web/ in
  size, speed and API fidelity, and with QuickJS-in-wasm (8.9).
- Deliverable: a recommendation (build it / keep web/ / both) with a measured PoC on qjs-nanovg's test/render.js (the
  pixel-dump test already runs on 4 runtimes, a 5th cell "browser" would be headless chrome via the claude-in-chrome or
  puppeteer-free playwright-less means: a plain page + console output).

10.3 Does js-engines need a cmake build system? (decision to make, current: shell + make)
- For cmake: the qjs-* projects and their vendored libs are cmake; cross toolchains and emscripten have first-class cmake
  support; install/cpack/find_package for consumers; one config for module x target builds.
- For make/shell: the matrix only orchestrates (clone, probe, generate shims, run tests); engines have their own build
  systems (gn, mach, cmake); fewer dependencies, easier for the user to read.
- Research: what the matrix really builds itself (adapter, shims, poc) versus delegates (engines, modules); whether a top-level
  CMakeLists (ExternalProject for engines/modules, options QJS_ENGINE/target) buys anything over `make` + vendor manifest;
  interplay with the shared cmake layer (`cmake.md`, FindQuickJS, QuickJSModule, `QJS_ENGINE` option from section 7).
  Likely outcome to test: make stays the driver, cmake only inside vendored qjs-* projects, plus a small generated toolchain
  file per target (emscripten, napi). Decide after 10.1 and 10.2 research.

10.4 Browser delivery of qjs-* modules (requirement): amalgamated shims or bundler directives
- The build matrix must be able to produce, per module, one of: (A) emscripten wasm + generated JS glue (10.2), (B) a pure JS
  shim (where a JS implementation exists or is cheap: canvas2d over nanovg-web, Web MIDI facade over portmidi, WebAudio
  facade over labsound/stk), (C) an RPC shim: generated JS stubs that call the same module on the server (API description
  from extract-c / qjs-ffi-describe; calls are async over the network, sync API needs a worker + SharedArrayBuffer/Atomics
  trick or must be declared async; transfer of Float32Array/ArrayBuffer by reference where possible).
- Output forms: single amalgamated ESM per module (or per set), `importmap.json`, bundler directives (esbuild/rollup/vite
  alias + `define` + wasm asset rules; `package.json` `exports`/`browser` field with conditions `bun|deno|node|browser`
  so ONE bare import resolves per runtime to the right cell).
- Selection logic: a capability table module x target (native-qjs, napi, spidermonkey, wasm, js-shim, rpc) generated from
  probing/tests, shown by `make help` and used to pick the best available cell per target; the same conformance test
  (section 9 steps 4-5) runs on every cell so the table is evidence, not a promise.
- Relation to 8.x: the explorer UI loads exactly these bundles; RPC cell = the "predefined server-side features" of the abuse
  policy (8.3).

10.5 Order / next
- Continue section 9 step 5 (std/os shims, qjs-* tests per runtime). Then research 10.2 (PoC on nanovg) and 10.1 (manifest +
  one lazy-vendored module built against the adapter); 10.3 is decided from their results; 10.4 builds on 10.2.
- Advisor review DONE: see 10.6 and 10.7 (adopted ordering).

### 10.6 Opus advisor review of 10.1-10.4 (2026-11-18; the advisor checked quickjs.h, the adapter and qjs-nanovg's cmake in the files)

10.2 Emscripten adapter
- wasm32 has no JS_PTR64, so quickjs.h uses NaN boxing: JSValue is a uint64 (tag in the high 32 bits, pointer in the low 32).
  The Box `{pad, rc, Body}` refcount trick carries over (`__js_rc` reads ptr-4), but the adapter must use the header macros
  (`JS_VALUE_GET_NORM_TAG`, `JS_TAG_IS_FLOAT64`), never `switch(tag)` with `case JS_TAG_FLOAT64`: `to_napi()` cannot be
  copied as is. Add `static_assert(sizeof(JSValue)==8)`. Keep the i64 JSValue inside wasm, cross the boundary with i32 handles
  and f64 only (i64 becomes BigInt). Modules and adapter are built from source with one header, so the binary-ABI worry of
  section 7 does not apply to this cell.
- Handle table is simpler than N-API: JS objects live in a JS array and do not expire after a call, so no lazy promotion or
  scope_end; the Box holds a slot index. Strings cost a UTF-8 copy per crossing; FinalizationRegistry may run late or never,
  so nanovg contexts need an explicit delete/close.
- Avoid Asyncify; keep the loop in JS (requestAnimationFrame). JSPI is the modern replacement (browser support unverified).
- "Real nanovg source unmodified" is false: nvgjs-module.c has only NANOVG_GL2/GL3 (GLEW) paths and cmake hard-codes
  NANOVG_GLEW=1 NANOVG_GL3_IMPLEMENTATION=1; WebGL2 needs a small NANOVG_GLES3/`__EMSCRIPTEN__` branch. Emscripten's
  `-sUSE_GLFW=3` is partial (hints, hidden windows differ). Headless-Chrome pixels will not be byte-identical to Mesa:
  compare against the existing web/ build in the same browser.
- Worth it only if the same adapter also carries glfw, stk, sndobj; that requires splitting napi-qjs-wrap.cpp (~1300 lines,
  globals g_env/g_ctx) into a backend-neutral core (box, dispatch, class table, module exports) plus backend operations.
- QuickJS-in-wasm (8.9) is a separate cell, not a rival (real QuickJS, no adapter, but no JIT for the JS and awkward DOM).
- Deciding PoC: stage A (about a day): point.c + wasm adapter, test_point.js under Node/Deno on the emscripten output, no GL.
  Stage B: nanovg with a GLES3 branch on a WebGL2 context (skip glfw), ms per frame on ~1000 calls vs web/nanovg.js, wasm
  size, lines saved.

10.1 Lazy vendoring
- The qjs-* repos have submodules themselves (qjs-sound 14, qjs-modules 9, qjs-opencv 6) and several use `git@github.com:`
  URLs: use `url.https://github.com/.insteadOf=git@github.com:` and selective `submodule update --init --depth 1`.
  `~/Sources/qjs-nanovg` is a symlink to `quickjs/qjs-nanovg`: dedupe local overrides by realpath. Pin SHAs
  (`git fetch --depth 1 origin <sha>`), record `git describe --dirty` for local checkouts. Each project has its own copy of
  FindQuickJS; an old ref may predate the seam.
- The seam exists: `find_quickjs(<prefix>)` takes an install prefix and FindQuickJS.cmake:167 respects a preset
  QUICKJS_LIBRARY. Provide a fake install prefix (include/quickjs/* from the exact quickjs ref, lib/libquickjs.{so,a} = the
  adapter, SONAME libquickjs.so.1.4 for napi), `BUILD_QUICKJS=OFF`. For emscripten use BUILD_STATIC=ON BUILD_SHARED=OFF.
  Needed in the qjs-* projects: skip find_glew()/find_glfw() under EMSCRIPTEN, BUILD_WEB=OFF, the GLES3 branch. Unknown:
  whether configure_quickjs() needs the QJS/QJSC host executables. For the napi target nothing needs building.

10.3 cmake: DECISION (proposed): make stays the driver. Hybrid with no regret: one initial-cache file per target
(`targets/{napi,emscripten,native}.cmake`: toolchain, QUICKJS_* prefix, BUILD_STATIC/SHARED) and one make rule per module:
`cmake -S vendor/<m> -B build/<t>/<m> -C targets/<t>.cmake && cmake --build`. The fake prefix is the only interface, so a later
top-level CMakeLists could reuse it. An ExternalProject superbuild buys nothing now (no cpack/install use).

10.4 Browser cells
- `exports` conditions select per runtime at bundle time, not per choice (wasm/js-shim/rpc): one default per runtime plus
  named custom conditions (`qjs-wasm`, `qjs-rpc`); Deno support of custom conditions uncertain, use import maps there.
- RPC makes every call async = a different API, which breaks isomorphism: restrict RPC to coarse pipeline APIs, drop the
  SharedArrayBuffer/Atomics sync emulation. Allowlist (never all extract-c stubs), per-session handle/size limits, no client
  callbacks; native decoders (OpenCV imdecode) parse untrusted input.
- Matrix cells need per-export granularity (js-shim covers subsets), stamps (module SHA, adapter version, ABI fingerprint:
  sizeof(JSValue), tags, quickjs ref; loader refuses mismatches; last test run SHA and date per cell), size budgets
  (opencv in wasm is many MB; threads/SharedArrayBuffer need COOP/COEP), and license propagation (GPL lib inside a bundle).

10.7 Advisor's ordering (adopted): (1) finish section 9 step 5; (2) 10.2 stage A, point.c in wasm; (3) split napi-qjs-wrap.cpp
into core + backend; (4) 10.2 stage B, nanovg + measure, then decide whether web/ goes; (5) 10.1 with LOCAL checkouts only
(nanovg, stk) via prefix + initial-cache files, cloning afterwards; (6) 10.3 follows; (7) 10.4 with napi, wasm and js-shim
cells only, RPC when the 8.8 demo needs it. Traps: RPC with sync emulation; a generic all-module wasm adapter before the
single-module PoC; running SaaS, embedded engines and browser delivery in parallel; cloning before local checkouts work.
