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

- [x] **DONE (2026-11-24, user request): `sm-qjs-wrap.cpp` rewritten to at least the API breadth of `napi-qjs-wrap.cpp`** (117 quickjs.h functions vs napi 103; `make -f spidermonkey.mk test`: 42 checks pass, examples/point.c + test_point.js run on SpiderMonkey)
  (~110 `JS_*` functions, was 28). Plan: compile against the real `quickjs.h` (`-I$(QJS)`, napi Box layout, `__JS_FreeValue`),
  one SM context per `JS_NewContext` (realm kept entered), `PersistentRooted` per boxed value, `js::NewFunctionWithReserved` for C
  functions, one `JSClass` with reserved slots (id, opaque) for QuickJS classes, native `JS::*Promise*`, `js::RunJobs`.
  Done check: `nm` symbol set of the SM object is a superset of napi's; `make -f spidermonkey.mk test` runs `examples/test_point.js`.
  Done 2026-11-24 (user go-ahead): `qjs-ort` registered in the menu: `PROJ_ort` (off by default, selects PROJ_modules, `PROJ_ort__ORT_PREFIX`) in
  `Config.qjs-projects.in`, `# PROJ_ort is not set` in both defconfigs; `check-options.sh` needs no edit (it reads the menu): 0 stale.
  Not done: `make stack` run with PROJ_ort=y (plan line `qjs-ort -DORT_PREFIX=...` verified with config2cmake.sh only).
  Postponed: aarch64/Termux build of the wrapper, ASan run, ES module support (`JS_EVAL_TYPE_MODULE`).
- [ ] **sm-qjs-wrap.cpp: remaining gaps for every `~/Sources/qjs-*` module** (investigated 2026-11-24; steps 1 and 2 done: QuickJS helper
  sources cutils/libregexp/libunicode linked in, ~20 small quickjs.h functions added, 58 checks pass). Open, in order:
  3. DONE 2026-11-24: exotic classes: an instance is a SpiderMonkey proxy (ForwardingProxyHandler subclass) around the classed object; get_own_property,
     get_own_property_names, get_property, set_property, has/delete/define hooks consulted after the ordinary properties; 71 checks. Not done: get_prototype,
     set_prototype, is_extensible, prevent_extensions hooks (no module here uses them).
  4. DONE 2026-11-24: ES modules: JS_Eval with JS_EVAL_TYPE_MODULE (and COMPILE_ONLY), JS_EvalFunction (promise, load/link errors thrown, evaluation errors reject),
     JS_LoadModule, JS_ResolveModule, JS_SetModuleLoaderFunc[2] with the default relative-name normalization, JS_GetModuleNamespace, JS_GetModuleStatus,
     JS_GetImportMeta + js_module_set_import_meta (url, main), dynamic import(), a C module (JS_NewCModule) importable by name through a generated
     re-export module; 93 checks. Not done: JS_IsModuleAsync (always 0), module import attributes (JS_SetModuleLoaderFunc2 ignores the check callback),
     JSON modules, JS_WriteObject/JS_ReadObject bytecode (throw), a classic script as the referrer of a dynamic import (base name is empty).
  5. qjsm host only (not loadable modules): `js_std_*`, `js_module_loader`, `js_module_check_attributes`, `JS_SetModuleLoaderFunc[2]`.
  6. untested: call-hook classes, function-list getter/setter paths, interrupt handler and rejection tracker.
- [ ] **IN PROGRESS (user request 2026-11-24): bundle the whole stack for Termux and Pi with SpiderMonkey + the adapter, and run a DSP and a computer-vision example on both**
  Findings so far: phone (site `termux`) was unreachable on 2026-11-24 ("No route to host" on port 22222), it has a native SpiderMonkey ESR 153 build from 2026-11-20
  (Android target, objdir in its ~/Sources/js-engines/build); Pi (site `raspi4`) is up, 1.5 GB RAM free, only 4.4 GB disk free (ship runtime files only, never the
  objdir), glibc 2.36, OpenCV 4.13 in /opt on it; the Pi has no SpiderMonkey build and cannot build one (1.8 GB RAM): cross build on the workstation with the
  `~/sysroots/pi` sysroot. Existing OpenCV cross builds: `~/Sources/qjs-opencv/build/opencv-*-{pi,termux}-cross`.
  Steps, in order (mark each when done):
  1. DONE 2026-11-25: host `qjs-sm` (qjs-api-wrap/qjs-sm.c over the unmodified quickjs-libc.c and quickjs-find-module.c; `make -f spidermonkey.mk shell`);
     adapter got JS_PrintValue, JS_ParseJSON2, JS_GetScriptOrModuleName, strip info, SAB functions, uncatchable flag, C modules registered by name.
     The unmodified opencv.so and aubio.so (built for QuickJS) run on it; examples/{gen-wav,dsp-report,cv-edges}.js give the same output on qjsm and qjs-sm (x86_64).
  2. DONE 2026-11-25: SpiderMonkey cross build for the Pi (`SYSROOT=$HOME/sysroots/pi ./build-spidermonkey.sh`, 10 min, objdir build/spidermonkey-esr153-aarch64-obj).
  3. Adapter + qjs-sm: DONE for the Pi (cross, `make -f spidermonkey.mk shell SONAME=libquickjs.so.1.4 SMOBJ=... OUT=build/qjs-api-wrap-aarch64 CC=... CXX=...`)
     and natively on the phone on 2026-11-25 (without SONAME; redo with SONAME=libquickjs.so.1.4 and `SYSLIBS=-llog <ndk>/libc++_static.a <ndk>/libc++abi.a`).
  4. Modules: Pi DONE (opencv.so via `stack.sh --only opencv` with CROSS_FIND_ROOT=/opt/opencv-5.1.0-aarch64-stage, then `cmake --build --target quickjs-opencv`;
     aubio.so against the sysroot's libaubio, see remote-targets knowledge/targets/linux-glibc.md). Termux NOT DONE: opencv.so (cfg-termux, stage
     /opt/opencv-5.1.0-aarch64-termux-stage) and aubio.so (no libaubio in the Termux sysroot: pkg install aubio on the phone, or build it with the NDK).
     Upstream fixes wanted: qjs-sound BuildFFTW3/BuildAubio and qjs-modules libpq/libmariadb sub-builds must pass the toolchain file; qjs-opencv exif-find vs Exiv2;
     qjs-sound quickjs-sndfile.c sizeof of an incomplete JSCFunctionListEntry[].
  5. Bundle: `tools/bundle/make-bundle.sh NAME ADAPTER_DIR OUT --module .so --libs DIR --examples DIR` -> build/bundle/qjs-sm-pi(.tar.gz); Pi DONE, Termux NOT DONE.
  6. Examples on the devices: Pi DONE 2026-11-25 (dsp-report.js: 7 onsets, notes A4 E5 E5 A4 A4, tempo 103; cv-edges.js: 1632 edge pixels; identical to qjsm on the workstation).
     Termux DONE 2026-11-25 (phone via ssh termux, the tunnel works again): adapter relinked with SONAME and the same examples, identical output
  (DSP 0.14 s, CV 0.27 s); bundle build/bundle/qjs-sm-termux.tar.gz (50 MB), deployed to ~/deploy/qjs-sm-termux on the phone.
  Termux modules: aubio.so against a static libaubio built from the vendored sources with the NDK (no ffmpeg; scratch dir, not yet a script),
  opencv.so with cfg-termux and the flags listed in remote-targets knowledge/targets/termux.md. Not scripted yet: a `tools/bundle/build-termux-modules.sh`.
  Open decisions for the user: which DSP and CV example, whether the phone may be built on natively (needs it online), Pi disk space.
- [ ] **SpiderMonkey Wrapper (`sm-qjs-wrap.cpp`)** (old notes):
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
      LAYOUT (user, 2026-11-18): three panes from the left: project/examples tree | edit pane with code | output window
      (analysis tabs profile/call trace/metrics/diff on the output side; runtime picker + Run/Share in a top bar).
      Landscape research (godbolt class, fiddles, engineering tools, with feature sets and what to copy): `docs/landscape.md`.
      Reuse instead of writing: speedscope/Firefox Profiler formats for the profile pane; godbolt-style API + short links.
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
       labsound was skipped while its installed binary was broken; fixed 2026-11-19, now imports on bun, node and deno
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

10.8 Cross-build requirement for every build-*.sh (user, 2026-11-20; REQUIREMENT ONLY, nothing designed or started)
- Every engine build script (`build-spidermonkey.sh`, `build-v8.sh`, `build-jsc.sh` and any later `build-*.sh`) must be able to
  build (a) on the real host, as today, and (b) as a cross build for another target with another compiler and a sysroot
  (the inputs: target triple, `CC`/`CXX` or a toolchain, `SYSROOT`; targets of interest: Raspberry Pi aarch64 glibc, Termux
  and Android bionic, musl, mingw, later emscripten/wasi where an engine supports them).
- Each script must also build the QuickJS module adapter for that engine and target in the same run, so the output is engine
  plus adapter (the `qjs-api-wrap/<engine>.mk` wrapper for SpiderMonkey, V8 and JavaScriptCore; the N-API adapter for
  Node/Bun/Deno), not an engine alone.
- Context, not part of the requirement: today the scripts are host builds (SpiderMonkey also has a native Termux mode, done
  2026-11-20, which is a native build on the phone, not a cross build), the wrappers are host-only, and the sysroot copies
  (`~/sysroots/pi`, `~/sysroots/termux`, `make sysroot-*`) and the NDK `/opt/android-ndk-r29` exist already. The menu's
  `ENG_*` and `WRAP_*` symbols (Config.engines.in) would have to follow the target choice.

10.9 build-opencv.sh (user, 2026-11-20; delegated to the qjs-opencv session, brief sent): ./build-opencv.sh in qjs-opencv for Termux, Raspberry Pi and Ubuntu desktop, native and cross from the sysroots (~/sysroots/pi, ~/sysroots/termux, NDK r29); the existing build-opencv.sh (100 lines, 2026-11-06) is the base, ~/Sources/opencv/cfg.sh and build/x86_64-linux-gnu the reference; /opt/cmake-toolchains/ are old and must be updated and tested or replaced by a generated toolchain file. REPORTED 2026-11-20 (uncommitted in qjs-opencv): `./build-opencv.sh [-n] host|pi|termux|pi-cross|termux-cross [configure|build|install|deploy|smoke|where]`, toolchain files generated per run (no /opt/cmake-toolchains), all 5 configures verified, a minimal profile builds 19-20 modules (all that qjs-opencv links), cross core+imgproc built and a getVersionString+blur program ran on the Pi and on the phone; NOT run: any full build, install/deploy/smoke, qjs-opencv configure against a staged tree. Script variables (not cmake -D): `version` (default 4.13.0), `sourcedir`, `PROFILE=full|min`, `BUILD_LIST`, `prefix`, `STAGE`, `JOBS`, `FORCE=1`. Prefixes: host /opt/opencv-<ver>-x86_64; pi /opt/opencv-<ver>-aarch64 (cross: staged /opt/opencv-<ver>-aarch64-stage, deploy to ~/ci-work); termux /data/data/com.termux/files/usr/opt/opencv-<ver> (cross staged /opt/opencv-<ver>-aarch64-termux-stage). `OpenCV_DIR` is <prefix>/lib/cmake/opencv<major> everywhere, so the menu's PROJ_opencv__OPENCV_PREFIX / OpenCV_DIR need no change. 2026-11-21: full Pi cross configure works with GTK3 (libgtk-3-dev installed on the Pi, ~/sysroots/pi refreshed); the first full build failed in 3rdparty/mlas (AArch64 .S assembled for the host: the generated toolchain file lacked CMAKE_ASM_COMPILER_TARGET), fixed in qjs-opencv/build-opencv.sh and c-utils cfg-aarch64, mlas verified; a second failure, opencv_core: the Pi's TBB 2020.3 headers are a hard error for clang 22 (tbb/task.h:590), fixed by WITH_TBB=OFF for the Pi cross full profile in build-opencv.sh (pthreads backend), opencv_core verified; a third failure, opencv_imgcodecs: libavif 0.8.4 on the Pi is too old (WITH_AVIF=OFF for the Pi) and the sysroot's OpenJPEG cmake config names files that are not copied (bundled OpenJPEG for the cross build); opencv_imgcodecs verified; ONNX Runtime 1.32.0 (for MobileSAM via cv::dnn ENGINE_ORT): the official download 404s, a repacked NuGet tgz in ~/Sources/opencv/.cache/onnxruntime makes configure report YES, needs -DWITH_ONNXRUNTIME=ON -DDOWNLOAD_ONNXRUNTIME=ON -DONNXRUNTIME_VERSION=1.32.0 (not yet in build-opencv.sh, a profile option for the Pi to add); the full build itself is the user's to run (build dir build/opencv-5.1.0-pi-gtk). DECIDED 2026-11-21 (user): for now qjs-opencv carries build-opencv.sh and the menu does NOT model it; the user is compiling OpenCV natively for all targets at the moment. Revisit after those builds (the idea was: model the script in the menu as a step like the engines (symbols `OCV_<target>` with `__VERSION`, `__PROFILE`, `__BUILD_LIST`, `__PREFIX`, `__STAGE`, `__JOBS`; stack.sh would run `./build-opencv.sh <target> build` in qjs-opencv before the qjs-opencv step), or leave OpenCV as an installed prefix the user points at). Full builds: running natively, started by the user. Note the Pi needs cmake 3.28 for qjs-opencv itself.

10.9 status 2026-11-21 (user: OpenCV 5.1 for the Pi and the phone, for multimedia PoCs, the model zoo and ONNX Runtime models):
- DONE. Pi (aarch64 glibc): full profile with GTK3, FFmpeg, GStreamer, V4L, ORT 1.32.0, pthreads (TBB off for clang), no AVIF, bundled
  OpenJPEG; deployed to pi@...:~/ci-work/deploy/opencv-5.1.0-aarch64 and smoke-tested there (cv core/dnn/highgui/videoio libs resolve).
  Needed a libonnxruntime.so.1 symlink by hand: the NuGet lib has no versioned name (fix in fetch_onnxruntime: create it in the repacked tgz).
- DONE. Termux (aarch64 bionic): full profile, GStreamer 1.28.9, ORT (Termux package), TBB, Tesseract; no FFmpeg (Termux ffmpeg 9 vs this OpenCV
  videoio), no gphoto2, no GTK, no Android MediaNDK/native camera (the NDK camera lists 4 cameras from Termux but openCamera is PERMISSION DENIED:
  measured 2026-11-21 on the SM-G991B, Android 15; /dev/video* is denied too). Deployed stripped (106 MB) to $PREFIX/opt/opencv-5.1.0 on the
  phone via the tunnel, smoke test ran (core, imgproc, dnn CPU backend, videoio GStreamer). Staging: /opt/opencv-5.1.0-aarch64-termux-stage/.
- build-opencv.sh (qjs-opencv repo, pushed by that session): f540366, b97504a, e63aaed, 93590e2, c25de99. ORT is fetched from the NuGet package
  (github releases for onnxruntime 404 from this network).
- OPEN: (1) a real model through cv::dnn / ORT on the Pi and the phone (opencv_zoo, e.g. YuNet) not run yet; (2) no direct ORT binding for
  QuickJS exists (qjs-ort idea for sequence models: music generation, synth-parameter models; asked about by the qjs-sound session);
  (3) Termux core uses OpenCV's bundled TBB 2022.1, not the installed libtbb 2023.2; (4) the qjs `pkgcfg` tool fails on gstreamer-1.0
  ("No package '>=' found"): proposal for tool-registry PROPOSALS.md (owner qjs-modules); (5) the Termux sysroot copy is
  refreshed by hand (make sysroot-termux over ~/mnt/termux, mounted via the tunnel `sshfs -p 22222 localhost:.. ~/mnt/termux` because the
  LAN address of the phone is unreachable after the WiFi change); (6) deploy/smoke of build-opencv.sh use the ssh alias `termux`, which is
  not usable through the tunnel: add a TERMUX_SSH option (port + host) to the script.
- NEXT (user, 2026-11-21): the whole stack, all targets, through `make menuconfig` / `make stack` (section 16). Not started.
- PRIORITY (user, 2026-11-21): going full-stack comes first, until the stack works and is smoke tested on every target. The ideas below are
  only recorded, nothing of them is started.
- IDEAS (user, 2026-11-21, recorded only):
  * Use ONNX Runtime for models the user trains himself: sound design, synth parameter tweaking, basslines, accompaniments for his own
    musical ideas (train on the workstation, export ONNX, run on the Pi and the phone). Needs a direct ORT binding for QuickJS (qjs-ort),
    see OPEN (2) above; OpenCV dnn alone covers only part of ONNX.
  * The alternative JS runtimes (SpiderMonkey, V8, JavaScriptCore through qjs-api-wrap) have a JIT, QuickJS has none. Hypothesis, not
    measured: faster JS-side control logic. Caveats noted in chat: warm-up and GC pauses are irregular, more RAM than QuickJS, the audio
    callback itself stays in C.
  * JIT warm-up of the control-rate hot paths before any audio is generated: call the control-rate functions with the real argument
    types and shapes until the top tier is installed (compile threads finish), preallocate and reuse typed arrays, one gc before audio
    starts, then verify with worst-case call time over minutes and the engine's deopt trace (V8 --trace-opt/--trace-deopt); any deopt after
    warm-up is a bug. A small JS warm-up helper (function + representative inputs + time budget, reports min/mean/max call time) and a
    QuickJS vs SpiderMonkey comparison on the phone were offered and postponed.

## 11. HTTP API, `js-engines` CLI, hosted deployment service (user idea 2026-11-18, nothing started)

- Public HTTP API (godbolt-style, see docs/landscape.md): run/compile a snippet on a chosen runtime, list runtimes/modules/
  capability cells (10.4 table), fetch results (output, profile, call trace, metrics), short links. Same API drives the web UI
  (8.4) and the CLI, so UI, CLI and scripts are three clients of one contract. Abuse policy 8.3 applies to the run endpoints.
- `js-engines` CLI (qjs-* style, JS): sweeps through runtimes and APIs like `qjs-ffi-describe.sh` does
  (`~/Sources/quickjs/qjs-ffi/tools/describe.sh -d qjsm,node --flat <mod>`: describe a module's API on several runtimes and
  diff). Planned verbs: `describe <module>` (exports per runtime, diff), `run --engine=<id> script.js` (8.1),
  `check` / `test` (the matrix conformance, section 9), `install`/`deploy` (below), `status` (what this machine can run).
  Output formats: table, JSON, `--dts` where describe.js supports it. Reuse describe.js/describe-browser.js, do not rewrite.
- Hosted service with an install script and a database, which deploys a built matrix: the server knows, per OS/CPU, the
  prebuilt artifacts (adapter `qjs-napi.node`, module binaries, wasm builds, JS shims) with checksums/signatures, licence
  metadata and the ABI stamp (10.6: module SHA, adapter version, `sizeof(JSValue)`, quickjs ref); `curl .../install.sh | sh`
  (or `js-engines install --modules stk,opencv --runtimes bun,deno`) detects runtimes, downloads the matching cells, writes the
  shims/importmap/node_modules layout that `matrix/` generates today, and reports the capability table. Database: artifacts
  (id, target triple, sha256, size, licence, stamp), recipes (how a cell is built), test results per cell (SHA + date).
- Open questions: who builds the artifacts (CI per target, see remote-targets/release-management skills); signing and
  supply-chain trust (the installer runs native code; verify checksums and signatures, no unauthenticated pipe-to-shell
  without a printed hash); `install.sh` must be POSIX sh, readable, and offer `--dry-run`; hosting (qjs-lws dogfooding, 8.4);
  per-user private matrices (lock file, like a package-lock); relation to the cmake sidecars and prebuilt `.so` layout of
  qjs-* (`QUICKJS_MODULE_PATH`).
- Order: after section 9 step 5 and the 10.7 ordering steps 1-5; the CLI `describe`/`check`/`status` verbs need only what exists
  today and could come first.

## 12. Direction from the user, 2026-11-18 (after the spreadsheet): tests per matrix cell, module selection, SpiderMonkey as REPL PoC

Principles
- Bun, Deno, Node keep their own REPLs, inspectors and debuggers; users will not trade them for one behind a compatibility
  layer. The adapter there is for running qjs-* native modules, not for replacing tooling.
- SpiderMonkey's CLI REPL is very limited, so SpiderMonkey + adapter is a **PoC**: run qjs-modules and the `repl` module from
  there (a better REPL/shell for SpiderMonkey as the showcase). Needs the core API milestone ported to the SM shim (section 7).

Next two priorities (in this order)
1. [ ] Sweep the "imports, untested" cells with the existing unit tests of the qjs-* projects (use the local checkouts
       `~/Sources/quickjs/qjs-*` for now, vendored clones later, 10.1) and record gaps in the spreadsheet where no unit tests
       exist. Aim: a test from somewhere for EVERY cell of the matrix. Candidate suites to adopt: opencv.js tests and OpenCV's
       examples, Bun.serve examples and tests (for qjs-lws, Bun-style API), qjs-modules tests, qjs-sound tests, WPT subsets
       (qjs-lws has tests/wpt). Spreadsheet gets a tests column/sheet (test source, count, pass/fail per runtime).
2. [ ] Integrate the test matrix into the build files (`make -C matrix test` runs every registered suite per runtime; results
       feed `tools/matrix-sheet.mjs` so the sheet is generated from measured data, not hand-edited scores).

Module selection (restrict what the matrix exposes)
- Not every qjs-modules module belongs: some are non-standard/"private" and may collide with names on other runtimes.
  quickjs-native-bindings has rules: which APIs are private, which mirror Bun/Node or Browser/WHATWG. qjs-modules also has
  meta-APIs (lib/dom.js, utilities/) that use the others. Decide per module: expose / expose under a prefix / do not expose,
  record it in a manifest the matrix reads (SKIP today is only imgui ffi).
- DB APIs are explicitly kept, but overlap exists (qjs-modules already provides `bun:sqlite` on qjsm): on Bun that name is
  Bun's own, so the matrix must not shadow it; decide the mapping per runtime (use native when present).
- Collisions to check: bare names (`fs`, `path`, `os`, `std`, `sockets`, `child_process`, `process`, `inspect`, ...) against
  Node builtins (Bun/Node resolve some before NODE_PATH, see the `os` workaround), Deno's `node:` prefixes, browser globals.

### 12.1 Idea (user, 2026-11-18): "WebContainers for QuickJS", a simulated server in a client-side sandbox

- StackBlitz runs Node in the tab (WASM + virtual FS + network shim, no server execution). Our QuickJS runtime is much leaner and
  better suited to WASM than Node, so the same model works for us: the user's fiddle (including its "server" part) runs as QuickJS
  compiled to wasm in the browser, with a virtual FS and a simulated network (a service-worker/MessageChannel shim that routes
  `fetch`/WebSocket between the "client" and the "server" inside the sandbox).
- Consequence: **we never execute user fiddles on our side**. The hosted part shrinks to static files (wasm, JS shims), the
  registry/API (11), shared links and the DB of artifacts; no per-user containers, no abuse surface for user code (revisit 8.3:
  predefined server-side features remain only for what cannot run in a browser, e.g. a big DL model).
- Module cells for this (all in the "Browser: wasm" column of the spreadsheet): opencv = existing OpenCV WASM builds (opencv.js)
  as the engine behind the qjs-opencv API (check how API-compatible; else compile qjs-opencv itself); sndobj, stk, aubio, rubberband,
  soundtouch, samplerate, sndfile = compiled to wasm with emscripten; portaudio/portmidi = shims on WebAudio/WebMIDI; labsound =
  native WebAudio; nanovg/glfw = web/ binding or the emscripten adapter (10.2); lws = the simulated network shim (server role inside
  the sandbox, client role through native fetch/WebSocket).
- Same deliverable also works headless (Node/Bun/Deno run the wasm) = a fifth conformance cell for the test matrix (section 12).
- Research to add: COOP/COEP and SharedArrayBuffer needs (threads, Atomics sync calls), wasm size budgets and lazy loading per
  module, persistence of the virtual FS (IndexedDB/OPFS), how the simulated network maps lws/Bun.serve semantics (ports, TLS),
  precedent: WebContainers (closed source, licensing), Wasmer/WASIX, `quickjs-emscripten`, QuickJS-NG wasm builds, jco/componentize-js.

### 12.2 labsound in the browser (user, 2026-11-18)
- labsound is NOT compiled to wasm: it is already WebAudio-shaped (AudioContext, OfflineAudioContext, nodes, AudioParam), so in the
  browser the same script runs on the browser's native WebAudio ("Browser: JS shim / Web API" cell, green; "Browser: wasm" cell
  has no colour, reason "not wasm"). Same principle for portaudio/portmidi (WebAudio/WebMIDI facades). Only fix needed there:
  differences between LabSound and the browser's WebAudio API surface, found by running one script on both (qjs-sound owns that).
- The installed labsound.so was broken (undefined `lab::IIRFilterNode`); FIXED 2026-11-19: the user rebuilt it, it imports on qjsm, bun, node, deno (19 exports); next: its tests

### 12.3 opencv.js / opencv.wasm and the production models (measured 2026-11-18)
Question (user): can opencv.js/wasm run the server models (MobileSAM, MI-GAN)? Test: npm `@techstark/opencv-js` 5.0.0-release.1
(stock build, single thread: `USE_PTHREADS=0`) under Node against the real models in `~/.local/share/opencv-imgproc/models/`.
- `readNetFromONNX` is in the opencv.js whitelist (local tree `~/Sources/opencv`, 5.0.0-671: `dnn_Net` = setInput, forward,
  setPreferableBackend, getUnconnectedOutLayersNames; free functions readNetFromTensorflow/ONNX/TFLite, readNet, blobFromImage).
- **All four models load**: u2netp 109 ms, MobileSAM encoder 351 ms, MobileSAM decoder (sam_mask_decoder_multi) 185 ms, MI-GAN
  pipeline v2 239 ms. So the dnn engine itself is not the blocker.
- u2netp forward 320x320: **wasm 9056 ms vs native qjs-opencv 218 ms (about 40x)**; same inside/outside saliency (0.999998 /
  0.000005), total 15473.5 vs 15771.9 (versions differ: 5.0.0 release vs the local 5.1-dev; not investigated). Threads/SIMD builds
  not measured.
- MobileSAM encoder (native, 8 cores, 1024x1024 float HWC): load 195 ms, forward 757 ms. In opencv.js it does NOT run as the
  production code uses it: the encoder wants a raw float tensor `[H,W,3]` and the decoder named multi-inputs with int64 labels;
  opencv.js has no `Mat.reshape` (`m.reshape is not a function`), no n-d Mat constructor (`Missing field "width"`), no `cv.CV_64S`,
  no `Net.getLayerNames/getLayer/dump`, no `setPreferableTarget`, no `imwrite`. An NCHW blobFromImage input throws a native
  exception (NaryEltwise shape mismatch).
- Conclusion: models load, pipeline code (`qjs-opencv/tools/opencv-imgproc.js`) cannot run unchanged on stock opencv.js. A custom
  emscripten build of our own qjs-opencv C++ (or a whitelist extended with reshape, n-d ctor, CV_64S, setInput by name) would
  close the gap; speed needs threads+SIMD (COOP/COEP) and is still far behind native, so the server keeps running these models
  natively (as the user said); wasm is for the in-browser cell and small models (u2netp, YuNet).

### 12.4 Target platforms (user, 2026-11-18): aarch64 Termux and Raspberry Pi 4
The wanted stacks and deployments are **aarch64 Termux (Android, bionic)** and **Raspberry Pi 4 (aarch64 Linux, glibc)**.
- Consequences to check (unverified): the adapter's JSValue box trick relies on the 16-byte struct (64-bit pointers): same on
  aarch64, so the same adapter source applies, built per target; a prebuilt `qjs-napi.node` per triple (aarch64-linux-gnu,
  aarch64-linux-android); Bun/Deno availability: Pi 4 (64-bit OS) has both for linux-arm64, Termux has Node (pkg) but Bun and
  Deno are not officially supported on Android, so the Termux cells may be Node + QuickJS native only (or glibc-runner);
  prebuilt module `.so` per triple (qjs-sound libs: portaudio/ALSA on Pi, OpenSL/AAudio on Termux, no X11 for glfw: nanovg needs
  EGL/GLES there); performance targets: DSP and CV on a Pi 4 is where QuickJS's small footprint matters most.
- The matrix and the spreadsheet get a Targets sheet (host x86_64 now; Pi 4, Termux next); remote-targets skill has sites for
  Pi/Android (build and test there before promising a cell). Add `aarch64` conformance runs to section 12 when the first
  prebuilt artifacts exist.

### 12.5 Bundles per target (user, 2026-11-18)
Wanted on EACH target platform (Pi 4 aarch64-linux-gnu, Termux aarch64-linux-android, and x86_64 host): a **qjsm bundle, a Bun bundle
and a SpiderMonkey bundle**, each with the adapter and the module set that works there (the hosted installer, section 11, delivers
them). Open items: Bun on Termux/Android is not officially supported (check glibc-runner/proot or a bionic build; otherwise the Bun
cell on Termux stays red with the reason); SpiderMonkey needs its own aarch64 build (`build-spidermonkey.sh`, long: cross or
native on the Pi, remote-targets skill) and the core API shim milestone first (section 7); qjsm is the easy one (qjs-* cmake
already cross-builds). Bundle = runtime binary + adapter `qjs-napi.node`/SM shim + module `.so`s + generated shims/importmap +
version stamp (10.6) + licence notices; checksummed, one archive per triple.

### 12.6 Resolution policy (user, 2026-11-18): who wins a bare module name on Bun/Deno/Node, SpiderMonkey, browser wasm (NOT implemented yet)
Order for `import 'NAME'` on every non-QuickJS runtime:
1. **The runtime's own module wins.** Our `sqlite` and `ffi` are never used for the bare names (`ffi`, `bun:ffi`, `bun:sqlite` stay Bun's
   internals; Deno/Node keep theirs). They are reachable only explicitly: `qjs:ffi` / `qjsm:ffi`, `qjs:sqlite` / `qjsm:sqlite`
   (Node: resolve hook; Deno: import-map entries; Bun: `Bun.plugin` `build.module()` virtual modules, which work for non-builtin names).
2. **A JS port in `qjs-modules/lib/` is preferred over the native module through the adapter**: on a JIT engine JS is faster than
   an adapter call into a native `.so` (the native `list`/`queue` only pays off on QuickJS). The adapter is used only where no JS
   port exists (opencv, stk, nanovg, glfw, labsound, sndfile ...). Same for SpiderMonkey and browser wasm cells.
3. Otherwise the adapter native module under the bare name.
- Found so far in `qjs-modules/lib/`: `predicate.js` (a JS Predicate class, 55 lines), `pointer.js`, `tree_walker.js`, `simple-queue.js`,
  `lexer/*.js` + `lexers.js`, `bun/sqlite.js` (bun:sqlite over the native sqlite). **Verify per module that the JS port has the same
  API as the native one** (predicate.js looks like a smaller class, not a full port) before letting it shadow the native module, and
  run the SAME unit test (tests/unittests/test-*.js) against the JS port. Consequence for the sweep: failing adapter tests of
  list/queue/predicate/pointer/tree_walker matter less once the JS port is the resolved cell; the spreadsheet gets a "resolves to"
  note per module/runtime (builtin | JS port | adapter | explicit only).
- Implementation sketch: manifest `matrix/resolve.tsv` (module, policy builtin|js-port|adapter|explicit-only, js-port path); the
  Makefile generates node hook map, Deno import map and Bun virtual-module registrations from it.

### 12.7 Local sub-agent harness (user, 2026-11-19; usage learned from the qjs-lws session, not yet used here)
- Idea: use `ollama-repl` / `ollama-repl-ctl` with the local **freellmapi** gateway (`~/Sources/freellmapi`, `localhost:3001`, pro
  subscription) as sub-agents, driven like Claude Code sessions, for bulk mechanical jobs of this project (per-function comments,
  test-sweep triage, spreadsheet fill-in, module API diffs).
- The user asked whether that is OK with Anthropic's policy. The lost session only gave a general "your own tools are fine" answer, no
  citation. Open: the user checks the current terms himself if it matters.
- **Install status (2026-11-19): DONE.** qjs-lws installed the new build to `/usr/local/bin/`: `ollama-repl`, `ollama-repl-ctl` and
  `lib/*.js` (26 files). Version = qjs-lws commit fb78c9f + uncommitted changes of 2026-11-19 (freellm provider, gateway queries, TUI),
  no version number. Its smoke test (`--provider freellm --model auto:fast --failsafe`, piped) answered via the gateway.
- **Start** (needs a TTY or a pipe; give it a tmux pane or pipe stdin):
  UPDATE 2026-11-19 (qjs-lws, later build): `--provider freellm` now reads ONLY `FREELLMAPI_URL` (default `http://localhost:3001/v1`) and
  `FREELLMAPI_KEY` (else `OPENAI_API_KEY`), no longer `OPENAI_API_URL`. So: `FREELLMAPI_KEY=<unified key> ollama-repl ...` set for the
  command only (never write the key into the repo). The earlier `OPENAI_API_URL` recipe was for the first build. Approvals are now a
  numbered question (`send y` / `send n` still work; ctl shows kind `choose`). New: `/proxy [probe|exit]`, `/remote-control`, `/rename`.
  `ollama-repl --provider freellm --model auto:fast --root /mnt/data/Projects/js-engines --listen --name je1 --yes [--no-system] [--no-tui]`.
  VERIFIED: `--provider freellm` gives the extended stats (`/last`, `/usage`, route line, rate limit); the user's `--provider freellmapi`
  is rejected by the installed build ("must be ollama, gemini, openai, freellm or bridge").
  Models: `auto:fast`, `auto:smart`, `auto:<profile>`, or an id from `/gateway models`. Other providers: ollama, gemini, openai, bridge.
  Flags: `--yes` (run_command without asking; without it approvals block and ctl exits 3), `--max-rounds N` (40), `--temperature T`
  (0.2), `--stream`, `--failsafe` (no tools), `--num-ctx N` (ollama only).
- **Update 2026-11-19 (second round, 28 lib files incl. modes.js, paths.js; qjs-lws fb78c9f + uncommitted):** `--mode plan|auto|manual|edits`
  (default edits; `--yes` = auto; `/mode NAME`, Shift-Tab in the TUI). plan = read-only tools, answers with a plan. manual = every file
  change asks y/N with a diff and BLOCKS under ctl (exit 3): unattended runs use `auto` or `edits`. `--verbose` / `/verbose on|off`
  shows reasoning, full tool results and all gateway headers. `/cd` takes `~`, quotes, `-`. `/gateway quota [FILTER]` (per-model
  rpm/rpd/tpm, month budget) needs `FREELLMAPI_DASHBOARD_TOKEN` or `FREELLMAPI_EMAIL`+`FREELLMAPI_PASSWORD`. `/last` lists every
  x-* header and the raw usage object. **The program will be renamed (TUI rework): the binary name changes, qjs-lws will tell us;
  update every note here then.**
- **Drive:** `ollama-repl-ctl list`; `ollama-repl-ctl -s je1 send '<prompt or /command>'` prints the output and returns when idle.
  Exit codes: 0 done, 3 waiting for the human at the terminal (y/N, ask_user), 124 timeout (`-t SECS`, default 600, session keeps
  working), 1 error. `watch` follows, `--json` gives raw events. No-socket alternative:
  `printf 'prompt
/usage
' | ollama-repl --provider freellm > out.txt`.
- **Brief:** paths/globs named in the prompt are attached (max 20 files, 1 MiB). Tools: list_directory, read_file, grep, insert_above,
  edit_file, write_file, for_each, run_command, ask_user, all confined to `--root`. `/system file PROMPT.md`, `/system +text`, `/cd DIR`.
- **Bulk:** one fresh conversation per item (small models are far more reliable). `/each <shell cmd, one item per line> :: <task with {}>`
  or the model's own for_each. Comment-only tasks lose edit_file/write_file/run_command automatically.
- **Results / retry:** reply = stdout of send; `/diff` shows git diff, `/undo` restores the files of the last prompt; `/clear` wipes
  context incl. system prompt and scan, `/reset` keeps both. State lives in `<model>.json` in the cwd (delete for a cold start).
- **Cost/route:** `/last [N]`, `/requests [N]`, `/usage`, `/gateway usage|providers|forecast|models`. Free models vary a lot: check every
  result with `/diff` and keep items small. Only the terminal user can answer prompts; a remote line discards a half-typed line.
- Candidate first jobs here (after install): per-function comments over `qjs-api-wrap/*.cpp`; tag test cells in the matrix sweep; module
  API diffs for 12.6. Always review the diff; follow the tool-registry rules and record what worked.

### 12.8 Learn the inner workings of ~/Sources/freellmapi/ (user, 2026-11-19; IN PROGRESS when the session died)
- Partly answered by qjs-lws on 2026-11-19 (gateway on :3001, OpenAI-compatible `/v1`, unified key, `auto:*` model profiles, usage/route
  endpoints; see 12.7). Still open: how the container is started, limits and quotas, the model list.
- Task: read `~/Sources/freellmapi/` (top level: `cli/`, `client/`, `desktop/`, ...) and write down how it works (API surface, how the
  Docker container is started and addressed, how `ollama-repl-ctl` talks to it, models, limits), as the basis for 12.7.
- Output: a short `docs/freellmapi.md` here, not a copy of its README. Nothing was read before the session lost its context.
- Process rule since 2026-11-19: every prompt with a requirement or decision is logged verbatim in `PROMPTS.md` (see `CLAUDE.md`).

## 13. Detour (user, 2026-11-19): Raspberry Pi DHCP lease loss, THEN SpiderMonkey + adapter on the Pi
Open tasks, in order (task 2 is the one that was left, task 1 is in progress):
1. **DONE 2026-11-19 (watch for the next lease loss): stop the Pi (`raspi4` in the remote-targets skill, user `pi`, DHCP address 192.168.178.63) from losing its DHCP lease.**
   User suspects `dhclient` stops and is unsupervised; prefers NetworkManager, runit as the second choice.
   Findings 2026-11-19 (read-only investigation, nothing changed on the Pi yet): Debian 11, three network stacks run at the same time:
   (a) ifupdown `networking.service` starts a plain `dhclient eth0` (`allow-hotplug eth0` / `iface eth0 inet dhcp`), the daemon is
   unsupervised; (b) NetworkManager runs but eth0 is `unmanaged` (`[ifupdown] managed=false`, no connection profiles; it only owns
   wlan0, which is down); (c) `systemd-networkd` is enabled and claims eth0 through a leftover `/etc/systemd/network/eth0.network`
   with `Bridge=br0`, while br0's `.netdev`/`.network` are `*.disabled` (dangling), and it logs wlan0 Link DOWN/UP every 7 min.
   Lease is 10 days (renew 5 d). The journal of the Pi is volatile (only since boot, so the earlier failure was not captured): the
   moment dhclient died is NOT proven. dmesg shows eth0 link flaps (two ~2 days ago, one at 01:26 today = the manual ifdown/ifup).
   The Pi also runs ADS-B services (dump1090-fa, piaware, opensky-feeder): no reboot or service stop without asking.
   Proposed fix (needs the user's OK, it is a network config change on a headless box): give NM a `eth0` DHCP profile (nmcli,
   autoconnect, ipv4.dhcp-timeout infinity), set `managed=true`, drop the eth0 stanza from `/etc/network/interfaces`, remove the
   dangling `eth0.network` (or disable systemd-networkd), enable a persistent journal (`/var/log/journal`) to catch the next failure,
   apply with a timed rollback (`systemd-run --on-active=...` restoring the old files) so a mistake cannot lock the box out.
   Side effect to handle: the dhclient `ntp` exit hook feeds ntpd the router as NTP server, NM does not run it (ntpd falls back to its
   own servers). runit would only supervise `dhclient -d eth0` and does nothing for link/DNS/hotplug: second choice.
2. **IN PROGRESS (plan 2026-11-19, nothing built yet): SpiderMonkey ESR 153 + the compat shim on the Pi** (the QuickJS stack is deployed there).
   Facts (probed 2026-11-19): Pi = aarch64, Debian 11, glibc 2.31, gcc/g++ 10.2, clang 22.1.8, python 3.9.2 (mach needs >= 3.9: OK),
   cmake 3.18, ninja; NO rustc/cargo (apt has rustc 1.48, far too old for ESR 153), no ld.lld, no python2 (the old note about python2.7
   was for SM 45, ESR 153 uses python3); 1.8 GB RAM + 1 GB swap, 12 GB free on `/`, `/tmp` tmpfs 900 MB, `~/ci-work` not created yet.
   Workstation: 8 cores, 31 GB RAM, rustc/cargo 1.99 (rustup, only the x86_64 target), clang 22.1.8; the x86_64 ESR 153 objdir
   (2 GB, `js` shell + `libmozjs-153.so`) already builds here. QuickJS modules on the Pi: `/usr/local/lib/aarch64-linux-gnu/quickjs/*.so`
   (built 2024-04-09, 40+ modules) against `libquickjs.so.1.0` (a QuickJS fork exporting extra symbols).
   **Decision proposed: CROSS-BUILD on the workstation, run and smoke-test on the Pi** (the native route needs rustup + cbindgen on a
   1.8 GB box and many hours; keep it only as fallback). Steps:
   a. Sysroot: rsync `/usr/include /usr/lib /lib` from the Pi (it already has libc6-dev, libstdc++-10-dev, gcc 10 = exact runtime match)
      into `build/sysroot-pi/` (symlinks made relative). No docker/debootstrap needed.
   b. `rustup target add aarch64-unknown-linux-gnu`; linker clang + system lld (`ld.lld` is in /usr/local/bin here).
   c. `build-spidermonkey.sh` gets `TARGET=aarch64` (mozconfig: `--target=aarch64-linux-gnu`, `--with-sysroot=build/sysroot-pi`,
      CC/CXX `clang --target=aarch64-linux-gnu --sysroot=...`, `--enable-project=js`, optimize, no debug/tests), objdir
      `build/spidermonkey-esr153-aarch64-obj`. FIRST a 5 min feasibility probe: does clang 22 + the sysroot's libstdc++ 10 accept
      ESR 153's C++20 (`<bit>`, `std::span`...) ? If not: try libstdc++ from a newer sysroot or `-stdlib=libc++`.
   d. Package `dist/bin/js`, `libmozjs-153.so`, `dist/include`, `libjs_static.a` + the mozglue objects (poc/Makefile list), rsync to the
      Pi `~/ci-work/deploy/spidermonkey-esr153/`. SMOKE ON DEVICE: `js -e 'print(1+1)'`.
   e. PREREQUISITE for the adapter: port the core milestone to the SM shim (`poc/qjs-sm.cpp`, section 7). Measured today: the 7 Pi modules
      I audited (predicate, list, pointer, tree_walker, deep, misc, stream) import 112 `JS_*`/`js_*` symbols; `qjs-sm.cpp` mentions only
      30 of them (82 missing: atoms, JS_Call*, property ops, ArrayBuffer, Promise capability, module export lists, `js_malloc*`, class
      queries ...), plus fork-specific symbols the modules import from `libquickjs.so` (`js_pointer_class_id`, `js_predicate_data`,
      `js_debugger_build_backtrace`, `js_load_file`...). Work from the N-API shim (`qjs-api-wrap/napi-qjs-wrap.cpp`, has ~60), and run
      `tools/qjs-symbol-audit.sh` against the Pi's `.so` files (copy them out with scp) to get the exact list.
   f. Build the shim + host (`libqjs-sm.so`, `sm-host`) cross for aarch64 (same sysroot), deploy, load the Pi's existing modules (start with
      predicate.so, list.so, pointer.so: no external libs) and run the qjs-modules unit tests through it; then the `repl` PoC (12 prio 1).
   g. Record in matrix/ a `pi-aarch64` column (qjsm / spidermonkey cells) and in the skill (`sites.yaml`, `targets` linux-glibc cross notes).
   Open questions for the user: (1) cross on the workstation as proposed, or native on the Pi? (2) start with (a)-(d) now (long
   background build on the workstation, -j8) while the shim port (e) proceeds in parallel? (3) May I install rustup stable on the Pi
   later only if the cross build fails?
3. Follow-ups after 1: record the result in the skill (`sites.yaml` raspi4 facts, `LESSONS.md`).

   **Applied 2026-11-19 01:30 (user approved, timed 5 min rollback armed and cancelled after verification):** NM `managed=true`,
   profile `eth0-dhcp` (ipv4.dhcp-timeout infinite, autoconnect), eth0 stanza commented out in `/etc/network/interfaces`,
   `eth0.network` renamed `.disabled`, `systemd-networkd` + socket disabled, unsupervised `dhclient` killed (no release), persistent
   journal enabled (`/var/log/journal`). Same address kept (192.168.178.63), lease 10 d, default route `proto dhcp`, ping OK, no ssh
   loss. Not verified yet: a real renewal after 5 days and a cable replug; check `nmcli dev show eth0`, `journalctl -u NetworkManager`.
   Backup in `/root/net-backup`, rollback script `/root/net-rollback.sh`, logs `/root/net-apply.log`. NTP hook no longer runs.
   Side finding: `dump1090-fa` crash-loops with "rtlsdr: no supported devices found" (no SDR stick attached), piaware is not
   installed: unrelated to the network, not touched.

   **WiFi added 2026-11-19 (user):** NM profile `ankh-morporkh` (WPA2, route-metric 600; the key lives only in the root-only keyfile
   `/etc/NetworkManager/system-connections/ankh-morporkh.nmconnection` on the Pi, never in this repo). Dispatcher
   `/etc/NetworkManager/dispatcher.d/90-wifi-off-on-ethernet` (copy: `tools/pi/90-wifi-off-on-ethernet`): wlan0 is DISconnected while eth0
   is connected AND its default gateway answers a ping (3 tries); wlan0 is connected again as soon as that stops being true.
   Nothing persistent (no radio off), so a reboot re-decides on the first event. VERIFIED: (a) wifi brought up by hand with eth0 fine is
   dropped within seconds; (b) eth0 disconnected for 50 s: wlan0 came up, the Pi answered ssh on its wifi address (192.168.178.67), and
   when eth0 returned wlan0 was disconnected again, route back to eth0 (metric 100). Not tested: a real cable pull / gateway ping failing
   with link up, boot without cable. Open: wpa_supplicant.conf has `country=US` (Swiss networks around); set the right regulatory
   country (user decision) if a 5 GHz DFS channel (100) misbehaves. Lessons: `nmcli dev connect wlan0` fails (tries to create a
   profile), use `nmcli con up id <profile> ifname wlan0`.

## 14. Idea (user, 2026-11-19): an interactive touchscreen solution from qjs-sound + qjs-opencv + qjs-glfw + qjs-nanovg (nothing started)
User's thesis: these four bindings are already enough for an interactive touchscreen application (camera/CV in, audio in/out, GPU UI).
Assessment 2026-11-19, from what the Pi (`raspi4`) has now, to be verified before promising:
- Present on the Pi in `/usr/local/lib/aarch64-linux-gnu/quickjs/`: `glfw.so`, `nanovg.so`, `imgui.so`, `opencv.so` (+ `canvas2d.js`),
  `gpio.so`, `serial.so`. NOT present: any sound module (qjs-sound: stk, sndobj, labsound, portaudio, portmidi), so qjs-sound has to be
  built for aarch64 first (also needed for 12.4). The Pi is headless now: no display manager, no X (`DISPLAY` empty); DRM card1 with
  HDMI-A-1/2 exists; /dev/video* nodes are the Pi's codec devices, a real camera is untested.
- Gaps to check: (1) GLFW has no multi-touch API (touch arrives as emulated mouse pointer under X11/Wayland); real multi-touch
  needs libinput/evdev (both installed on the Pi, no qjs binding yet: candidate `qjs-input`, or read `/dev/input/event*` with `mmap`/`fs`).
  (2) GLFW needs a window system: choose X11 or Wayland (e.g. cage/weston kiosk) or an EGL/DRM path (GLFW does not do KMS directly).
  (3) nanovg on the Pi 4 = GLES3 through EGL (Mesa v3d); verify the GLFW build requests a GLES context. (4) Latency budget: CV frame ->
  JS -> UI and audio blocks (block API, section 7) on QuickJS vs SpiderMonkey; measure before deciding the engine for this app.
- Natural showcase for the demo plan (section 8): the same app runs on the Pi (touch + camera + audio) and, with the browser shims
  (WebAudio, canvas/WebGL, getUserMedia, pointer events), in the explorer. Fits 12.1.
- Order: after the Pi detour (section 13): qjs-sound + glfw/nanovg on the Pi with QuickJS first (modules exist), a touch-drawing demo,
  then CV + DSP on top. SpiderMonkey/adapter variants later.

## 15. Question (user, 2026-11-19): can an engine's JIT serve as a JS -> amd64/arm64 compiler? (answered in chat, nothing started)
Short answer: not directly. Speculative JIT code (V8 Maglev/TurboFan, JSC DFG/FTL, SM Baseline/Ion) embeds heap pointers, shapes and
deopt exits, needs the live runtime and is not exportable; engines only dump it for debugging (`--print-opt-code`, `--dumpDisassembly`,
`IONFLAGS`, `--perf-prof`). Practical routes for DSP kernels (section 7, pattern c) and aarch64 targets:
- [ ] Typed JS subset -> wasm (AssemblyScript, Porffor, asm.js-style) -> native AOT per arch (`wamrc` amd64/arm64, wasm2c, wasmtime
      `compile`, SM/V8 run the same wasm in their JIT). Evaluate on one STK-style kernel (Float32Array block) vs QuickJS and a JIT engine.
- [ ] Look at Static Hermes (typed AOT) and `qjsc` (bytecode + interpreter only, no native code) for comparison.

## 16. Configuration menu: `make menuconfig` (user, 2026-11-20; first cut done)
'make menuconfig' and friends in the repository root, Buildroot's kconfig vendored in `tools/kconfig` (see its README.md).
- [x] Vendor `~/Sources/buildroot/support/kconfig` into `tools/kconfig`, top-level `Makefile` with menuconfig/nconfig/xconfig/gconfig/config/oldconfig/olddefconfig/defconfig/%_defconfig/savedefconfig/all*config/randconfig/cmake-args, `Config.in` + `Config.qjs-projects.in`, `tools/kconfig/config2cmake.sh`. Verified: menuconfig draws, defconfig + cmake-args + savedefconfig give the expected result for a musl + lws + opencv scenario.
- [x] `tools/kconfig/check-options.sh` (`make check-config`): compares the menu with each project's cmake options. First run 2026-11-20: every per-project option exists; `ENGINE`, `STATIC_LINK`, `TARGET` were menu-only selectors that no cmake file defines.
- [x] Mapped 2026-11-20: ENGINE is gone (no such switch; BUILD_QUICKJS ON/AUTO/OFF + QUICKJS_GIT_URL + QUICKJS_SOURCES_ROOT are the real variables, the projects' cmake has no quickjs-ng switch), TARGET -> `MENU_TARGET__*` + `DRIVER_CONFIGURE` (the cfg-* helper of remote-targets/targets.yaml, printed as `driver configure=cfg-musl`), STATIC_LINK -> `MENU_STATIC` defaulting LINK_STATIC (qjs-modules) and BUILD_STATIC (qjs-lws). `make check-config`: 0 stale. CORRECTION 2026-11-20: the 3 "pending" globals (DEPS_BUILD, DEPS_MISSING, TOOLCHAIN_PREFIX) were a parser bug of check-options.sh (the statement state leaked from one cmake file into the next); they are defined in qjs-modules' cmake/Deps.cmake, so there are 0 pending and, with the fix, 57 unmodelled switches (was 41).
- [x] Driver written 2026-11-20: `tools/kconfig/stack.sh`, `make stack [STACKFLAGS="-n --build --install --only a,b"]`. Verified with the real `cfg` helper against toy projects in the scratchpad (args reach cmake, build dir captured, --build, --only, stop at first failure, missing project dir, unknown helper); dry run on the real .config (cfg-termux) and a musl scenario. NOT run yet against the real qjs-* projects (a configure creates build/<host> there and BUILD_QUICKJS=AUTO may clone QuickJS from GitHub).
- [ ] First real run: `make stack STACKFLAGS="-n"` then `make stack STACKFLAGS="--only modules"`; check what each project needs installed before the next one (order is only the menu order), then --install.
- [~] Termux target (cross from this host): `cfg-termux` in `~/Sources/c-utils/cfg.sh` rewritten 2026-11-20 (NDK r27c `android.toolchain.cmake`, ANDROID_ABI=arm64-v8a, API 24, Termux sysroot `~/mnt/termux/usr` via CMAKE_FIND_ROOT_PATH/CMAKE_PREFIX_PATH, generated `build/termux/termux-pkg-config` = `pkgcfg --path-map /data/data/com.termux/files/usr=<sysroot>` that turns `-I<sysroot>/include` into `-idirafter`, rpath to the Termux lib dir; env NDK, TERMUX_SYSROOT, ANDROID_ABI, ANDROID_PLATFORM). Verified on a toy project (find_package ZLIB + OpenSSL + pkg_check_modules, aarch64 PIE with linker64, RUNPATH ok). The copy in `~/Sources/shish/cfg-cmake.sh` is NOT updated. Termux's own bionic headers shadow the NDK's with `-I`/`-isystem` in front (clang warns, gcc 4.9 errors); NDK gcc 4.9 cannot link Termux's libs (versioned `@LIBC` symbols). RUN ON THE PHONE 2026-11-20 (Android 15, sdk 35, aarch64, after the changed ssh host key was resolved by the user): the C binary linked against Termux zlib+openssl, the libc++ C++ binary and the binary built by cfg-termux all ran, rc 0 (zlib 1.4, OpenSSL 3.6.5). STILL TO DO: a real `make stack` for qjs-modules with the termux target.
- [ ] aarch64 (Raspberry Pi) target: `cfg-aarch64` points at the dangling `/usr/bin/aarch64-linux-gnu-gcc` (-> gcc-14, not installed) and a missing `/usr/aarch64-linux-gnu/sysroot`; the snapshot `aarch64-linux-gnu-gcc-11.0.0` (theradcolor/aarch64-linux-gnu) knows -mcpu=cortex-a72 but cannot link (absolute /usr/aarch64-linux-gnu/lib paths in its libc.so script). Fix: `apt install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu` (not run, system change) or a symlink /usr/aarch64-linux-gnu -> /mnt/data/opt/aarch64-linux-gnu/aarch64-linux-gnu (untested).
- [x] qjs-opencv: menu knobs `OPENCV_PREFIX` and `OpenCV_DIR` (2026-11-20; OpenCV_DIR is only offered while OPENCV_PREFIX is empty; FindOpenCV.cmake accepts both, OpenCV_DIR is CMake's own variable and is in tools/kconfig/check-options.ignore). Decision: no BuildOpenCV.cmake in qjs-opencv by default (about 35 modules incl. contrib, 1.7 GB build, several versions side by side under /opt/opencv-<version>-x86_64, Termux already ships OpenCV 5.1.0); revisit as an opt-in BUILD_OPENCV (OFF, minimal BUILD_LIST, Deps.cmake dep_declare pattern) when a target without a package needs it (aarch64 Pi first).
- [x] libcamera in qjs-opencv (2026-11-20): the qjs-opencv session added cmake/FindLibcamera.cmake + BuildLibcamera.cmake (uncommitted there; upstream v0.5.2 pinned, nothing needs the Pi fork; USE_LCCV is now ON/AUTO/OFF, default AUTO, OFF where no libcamera). Menu: USE_LCCV and BUILD_LIBCAMERA choices plus LIBCAMERA_* strings (USE_LIBCAMERA and the libcamera-opencv submodule were removed by qjs-opencv on Roman's request); USE_LCCV defaults to OFF for Termux/Android/mingw/emscripten/musl/diet. Open: the Pi needs a libcamera for the target (aarch64 cross build untested; generated <build>/libcamera-cross.ini; needs the sysroot copy and a cross compiler); nothing tested on a real Pi; the /usr/local libcamera on this host has only the ipu3 and soft_simple IPAs (no rpi), so a Pi-capable one must be built (BUILD_LIBCAMERA=ON). Status relayed by the qjs-opencv session (2026-11-20, not verified by me): committed there as b062ce5; upstream v0.5.2 builds with rpi/vc4 and rpi/pisp on x86_64 and qjs-opencv links and loads against it; NOT verified on a real Pi: a native build on the raspi4 was running, but that Pi has its own libcamera 0.7.0 in /usr/local and no camera attached, and its default cmake 3.18.4 cannot configure qjs-opencv (needs 3.25+; /opt/cmake-3.28.3-linux-aarch64 there works), so a Pi target of the menu needs that newer cmake. Still open in general: the menu passes the defaults of choices as explicit -D...=OFF (harmless), and unset plain bools still emit nothing.
- [x] qjs-sound MODULE_<NAME> (labsound stk portaudio aubio portmidi sndfile samplerate soundtouch rubberband sndobj) as per-module AUTO/ON/OFF choices (2026-11-20), then CHANGED the same day to plain bools (default y; qjs-sound MODULE_AUTO no longer exists, it stops the configure): an unset MODULE_ bool is passed as =OFF (config2cmake.sh reads the `# ... is not set` lines), qjs-modules got MODULE_ARCHIVE/MAGIC/MYSQL/PGSQL/SQLITE too (default n on WASI/Emscripten), MODULE_GPIO defaults y only for the aarch64 target, DEPS_MISSING defaults to FAIL. Open: BUILD_<lib> (where each library comes from, made by dep_declare at configure time) is not modelled.
- [ ] Local sysroot copies (2026-11-20): `tools/sysroot/sysroot.sh` + `make sysroot-pi|sysroot-termux|sysroots` written and dry-run tested (Pi about 1.1 GB, Termux about 1.2 GB into ~/sysroots/<target>, 17 GB free on /); RUN 2026-11-20 into /mnt/data/sysroots (~/sysroots is a symlink to it): pi 1.1 GB (28 absolute links made relative, 38 left absolute and dangling: /etc/alternatives, and about 300 more dangling relative links to libraries of the Pi that are excluded or missing), termux 1.2 GB (no libc.so there: bionic comes from the NDK). Next: run them; make `cfg-termux` (c-utils/cfg.sh) use the copy (TERMUX_SYSROOT, default ~/sysroots/termux/usr, fall back to ~/mnt/termux/usr); fix `cfg-aarch64` (dangling gcc-14 symlink: apt install gcc-aarch64-linux-gnu g++-aarch64-linux-gnu, or clang --target=aarch64-linux-gnu --sysroot=~/sysroots/pi; the Pi's glibc must be matched); add a SYSROOT string to the menu; test a libcamera cross build with it; document in remote-targets (termux.md, a Pi note).
- [ ] Cross-build order (user, 2026-11-20): (1) DONE cfg-termux uses ~/sysroots/termux/usr (falls back to the mount), tested with a zlib hello; (2) DONE cfg-aarch64 rewritten: host clang 22 + lld + ~/sysroots/pi, generated toolchain file and pkg-config wrapper, a zlib hello ran on the Pi 4 (192.168.178.63); no cross gcc needed (the old gcc-14 symlink path is gone). Not done: the shish/cfg-cmake.sh copies of cfg-termux/cfg-aarch64; a SYSROOT string in the menu; a real project (qjs-modules) cross build for both; libcamera cross build for the Pi. (3) PARTLY DONE 2026-11-20: `mach configure` for Termux now PASSES on the phone with the recipe in NOTES.md ("SpiderMonkey on Termux": fake NDK with a real r27c sysroot, pkg rustc, cbindgen, a platform.uname shim). DONE: folded into build-spidermonkey.sh as an autodetected Termux mode (the --host/--target=-gnu lines are gone; CONFIGURE_ONLY=1 tested on the phone). The user is downloading a real NDK r29 (~/Downloads/android-ndk-r29-linux.zip): unpack it to /opt/android-ndk-r29 and copy its sysroot and source.properties to the phone to drop the spoof. DONE 2026-11-20: the build finished (22 min, one fix: libc++_shared.a link script, now in the script) and `dist/bin/js` 153.8.0 runs on the phone; next is the wrapper (qjs-api-wrap/spidermonkey.mk, SMOBJ=the phone's objdir) built and tried on the phone. Was: RUNNING since ~18:40 (local): real NDK r29 (/opt/android-ndk-r29, sysroot copied to the phone's build/fake-ndk, no spoof) and `JOBS=4 bash build-spidermonkey.sh` on the phone, detached with termux-wake-lock, log ~/tmp/sm-build.log on the phone (objdir build/spidermonkey-esr153-obj there); configure passed. When it ends: check dist/bin/js, then the wrapper against it. (old plan: run `mach build` on the phone (hours, ask first), then the wrapper against it. (3-history) harness findings 2026-11-20 (ollama-repl with a local model, logged in auto.log/auto.json, 08:00-08:52 UTC): on the phone `~/.cargo/bin/cbindgen` 0.29.4 was installed with cargo and runs (Android/bionic binary, fine as a build tool); the pkg rustc 1.100.0 in /data/data/com.termux/files/usr/bin is a native aarch64-linux-android one, but ~/.cargo/bin also holds rustup 1.29.3 plus rustc/cargo shims with NO toolchain installed (rustup was installed on the phone at 08:57-08:58 phone time, after the harness's "rustup: command not found" at 08:48 UTC; by whom is unknown); clang target is aarch64-unknown-linux-android24, so the build-spidermonkey.sh `--host/--target=aarch64-unknown-linux-gnu` workaround cannot work (no glibc on Termux). The harness then built a fake NDK `~/fake-ndk` (source.properties r29, toolchains/llvm/prebuilt/linux-aarch64/sysroot/usr/lib/aarch64-linux-android24 with libunwind.a, lib/clang symlink) and `mach configure --enable-project=js --target=aarch64-unknown-linux-android24 --with-android-ndk=~/fake-ndk` got through the compiler, assembler and header checks, then died at `rustup which rustc` because mach picked the rustup shim ~/.cargo/bin/rustc, and rustup has no toolchain (fix idea: put /data/data/com.termux/files/usr/bin before ~/.cargo/bin in PATH, or set RUSTC and CARGO to the pkg binaries; keep ~/.cargo/bin for cbindgen only). It edited no source file and ran no build. Not done: finish that configure, then a full build (hours). Earlier: SpiderMonkey native build on Termux fails: build-spidermonkey.sh run on the phone (~/js-engines) reaches mozilla configure, which sees target aarch64-unknown-linux-android and stops with "You must specify --with-android-ndk=/path/to/ndk when targeting Android" (no NDK on the phone). Not investigated yet: options are a mozconfig with --with-android-ndk, treating Termux as a cross build from this host with NDK r27c, or skipping SpiderMonkey on Termux.
- Blacklisted for now (user, 2026-11-20): qjs-imgui and qjs-rgfw (`depends on MENU_BLACKLISTED` in Config.qjs-projects.in); not offered, not checked.
- [ ] Static for qjs-opencv: `BUILD_SHARED_LIBS` defaults ON there, mapping it needs an explicit `-D..=OFF` (the converter only emits ON) and the menu defaults of all options checked against the cmake defaults (extend check-options.sh to compare option() defaults).
- [ ] Decide which of the 57 unmodelled switches belong in the menu (DO_TESTS, DEBUG_OUTPUT, BUILD_<lib>, USE_SPAWN, ...) and put the rest in `tools/kconfig/check-options.ignore`.
- [ ] Per-project YAML description (options, requires, not-on, libs) as source of the generated `Config.qjs-projects.in`, only if the checker keeps finding drift (discussed 2026-11-20, not started).
- [x] Engines and wrappers in the menu (2026-11-20): `Config.engines.in` with `ENG_spidermonkey|v8|jsc` (+ their script variables: OBJ, CBINDGEN / OUT / STATIC, BUILD, CC, CXX), `DRIVER_JOBS`, `WRAP_spidermonkey|v8|jsc` (+ CHECK); `config2cmake.sh` prints `engine-<e>` and `wrap-<e>` steps (wrapper gets the engine dir as JSC/V8OUT/SMOBJ), `stack.sh` runs them (engines only with `--engines`), `check-options.sh` checks every knob against build-<e>.sh and <e>.mk. Verified: dry run of a mixed plan, real run of the three wrapper `check` targets (7 s, outputs untouched), engines skipped without --engines, negative checker test, menu drawn in a pty; NO engine build was run.
- [ ] Next: the N-API adapter (`qjs-api-wrap/napi.mk loader` -> qjs-napi.node, `tests/adapter/run.sh` per runtime) and the matrix (`matrix/Makefile`) in the menu; read their makefiles first. Also: the JSC wrapper vs STATIC (jsc.mk links the shared lib; the menu hides WRAP_jsc when STATIC is on), V8/SM build options beyond OUT/OBJ (args.gn and mozconfig are hard-coded in the scripts), and a real `make stack --engines` run once the user wants one.
- [ ] Preset defconfigs in `configs/` (musl, termux, mingw, wasi) so `make termux_defconfig` works; help texts for the menu entries.
- [ ] Licence check of the vendored kconfig headers (GPL-2.0, COPYING.GPL-2.0 is in `tools/kconfig`).
- Moved here from `~/Sources/rsenn/skills/tool-registry` (qstack, committed there as a first cut) on the user's request; the old copy is removed from tool-registry.
- [ ] qjs-nanovg options (from the qjs-nanovg session, 2026-11-20): `BUILD_WEB` (option(), default ON; builds web/nanovg-web.js + .wasm through emcc, skipped with a STATUS message when emcc is not found; `-DEMCC=/path/to/emcc` or `$EMSDK` selects it) exists in qjs-nanovg/CMakeLists.txt. `BUILD_EXAMPLE` (default OFF) builds the upstream C example, `BUILD_SHARED`/`BUILD_STATIC` come from `quickjs_module_options()`. `PROJ_nanovg` in Config.qjs-projects.in has no sub-options yet: add `PROJ_nanovg__BUILD_WEB` (suggest default n for MENU_TARGET__EMSCRIPTEN/WASI/Termux, y only when emcc exists on the host), plus `BUILD_EXAMPLE`, and rerun `tools/kconfig/check-options.sh`.
- [ ] qjs-nanovg `BUILD_WEB` verified (qjs-nanovg session, 2026-11-20): `cmake -DBUILD_WEB=ON` configures and `cmake --build --target qjs-nanovg-web` produced web/nanovg-web.js (93 KB) and web/nanovg-web.wasm (195 KB) with emcc from /mnt/data/opt/emsdk; not loaded in a browser or runtime. Caveat for the menu: the emsdk cache dir is not writable by the user, so emcc fails with "cache directory ... is not writable" unless `EM_CACHE` points at a writable dir (the first build then compiles the system libs, over 10 minutes); the menu should pass or document `EM_CACHE` for the BUILD_WEB step. The outputs are now git-ignored in qjs-nanovg (4bb53bd, pushed). Still to do: add `PROJ_nanovg__BUILD_WEB` (see the entry above).

### 16.x Portable linux x86_64 build (user, 2026-11-21; idea, not started)
The host build links against this system's glibc (2.39, Ubuntu 24.04), so the binaries need glibc >= 2.39. Wanted: `make stack` for
x86_64 binary compatible with as many systems as possible.
- Plan: same route as the Pi: a debootstrap of an old Debian (bullseye, glibc 2.31; buster 2.28 if older is needed) as sysroot
  (`make sysroot-x86_64-compat`), host clang `--target=x86_64-linux-gnu --sysroot=...` + lld, new menu target and `cfg-x86_64-compat`
  helper next to `cfg-aarch64` (c-utils/cfg.sh). The sysroot's gcc supplies libstdc++/libgcc, so the C++ ABI matches the old system.
- Libraries (sqlite, archive, openssl, ...) come from the same sysroot, so they are old too; DEPS_BUILD=ALL covers what is too old.
- Alternatives: musl static (target exists; no dlopen of the .so modules, so not for the module loader), zig cc with a glibc version
  suffix, a manylinux-style container.
- Check afterwards: `objdump -T` shows no GLIBC_ symbol above the baseline; smoke test in the old chroot.
- CI (user, 2026-11-21): binary packages are built by GitHub Actions. In CI the old-glibc baseline needs no debootstrap: run the job in a
  `debian:bullseye` container (or the same sysroot made with a cached debootstrap step). Per target one job (x86_64-compat, aarch64
  via the Pi sysroot or an arm runner, termux, mingw, musl), artifacts = cpack packages, then release-management for the GitHub release.
  Order: the local `make stack` per target works first, CI reproduces it; the menu `.config` (configs/*_defconfig) is the CI input.
- Consumers of the full stack (user, 2026-11-21): ~/Sources/glassloom, ~/Sources/wild-beauty, ~/Sources/quickjs/qjs-sound/tonnetz,
  ~/Sources/bass-doctor. Not looked at yet; once the stack is smoke tested on every target, check per project which modules, engines
  and targets it needs, so the packages (CI, 16.x) cover them.
  Platforms (user, 2026-11-21): all four target linux only for now, no Termux and no Pi. So the host x86_64 build (portable glibc, 16.x) is what they need first.
  Runtimes (user, 2026-11-21): bun and qjsm only (no node, no deno). The alternative engines (SpiderMonkey/V8/JSC wrappers) are not needed by these four projects for now.
  Surveyed by hand (2026-11-21): glassloom is a browser/PWA app (index.html, sw.js, app/, server/, vendor/qjs-sound submodule); its logic is DOM-free and runs under tests and qjsm; no native .so import found. wild-beauty imports ffi.so, xml.so, inspect.so; tonnetz and bass-doctor only the qjs std/os built-ins. Not yet checked: how tonnetz/glassloom reach audio at run time.
- 16.x host stack status (2026-11-21): `make stack STACKFLAGS=--build` passes modules, ffi, lws, opencv; qjs-sound fails to link labsound.so and
  stk.so (third_party static libs without -fPIC); handed to the qjs-sound session. nanovg, glfw, debugger not reached yet (stack stops at
  the first failure). OPEN: rerun after the fix.
- qjs-sound -fPIC failure (2026-11-21): not reproducible from a fresh build dir (qjs-sound session: all 10 modules link, rc=0). The user's
  build/x86_64-linux-gnu had stale nested ExternalProject builds of stk and LabSound (no PIC, Release); fix = delete third_party/stk,
  third_party/LabSound and the stk/ LabSound/ stamp dirs, or a new build dir. Cause of the stale configure unknown (my earlier accidental
  real `make stack` configure may have run with different args). Under DEPS_BUILD=ALL only stk and LabSound are vendored; the other 8
  use system copies: for the portable build (16.x) pass -DBUILD_<LIB>=ON so they come from the old sysroot or are vendored.
- 16.x qjs-sound -fPIC failure came back in the user's stack run (2026-11-21, 2nd time; libnyquist under LabSound and libstk without -fPIC). Handed
  to the qjs-sound session to reproduce through the stack path (`make stack STACKFLAGS="--build --only sound"`) and fix in the sub-builds (PIC
  passed down explicitly, sub-build reconfigures when the args change). OPEN until that command passes from a clean and from the existing dir.
- 16.x host stack: build dirs of the 8 projects cleaned 2026-11-21 (stale config); the user reruns make stack STACKFLAGS=--build from scratch. A make stack-clean target is proposed, not written.
- 16.x qjs-lws "configured, but no build directory found" (2026-11-21): an untracked in-source CMakeCache.txt/Makefile/CMakeFiles in qjs-lws made cmake configure the source dir; removed the generated files, stack.sh now checks for it. The in-source configure came from before 18:36, origin unknown.
- 16.x qjs-opencv host build fails (2026-11-21): the configure picks the system OpenCV 4.6.0, which has no objdetect/barcode.hpp and charuco_detector.hpp (both from 4.8); USE_BARCODE=ON compiles js_barcode_detector.cpp unconditionally and js_aruco.cpp includes the charuco header unguarded. Handed to the qjs-opencv session (guard/detect, and say which OpenCV the host stack should use: /opt/opencv-5.1.0-x86_64?). OPEN: an OpenCV_DIR symbol in the menu once they answer.
  USER DECISION: the bindings must NOT be disabled or guarded away. build-opencv.sh has to produce a host OpenCV (/opt/opencv-5.1.0-x86_64, check it is complete) that has objdetect barcode/charuco/aruco, and the qjs-opencv configure has to find that one (OpenCV_DIR), not the system 4.6. Sent to the qjs-opencv session as a correction.
  DONE 2026-11-21: qjs-opencv session fixed the barcode/aruco detection in its CMakeLists (4.6 still fails in feature2d/dnn/videoio, project needs >= 4.7/5.x); host stack now selects OPENCV_PREFIX=/opt/opencv-5.1.0-x86_64 (configs/host_defconfig). 5.1.0 built opencv.so in a scratch dir. OPEN: run the stack path.
- barcode and aruco are required features (user, 2026-11-21: "important, I will want to use them"): they stay ON in every config (USE_BARCODE=ON; the aruco/charuco
  binding always built). The host stack uses OpenCV 5.1.0 for them (OPENCV_PREFIX). Smoke test per target, not only "it links": a qjsm script that
  detects a QR/barcode from a generated image and an ArUco marker (and a ChArUco board) and prints the result. Check the same on the Pi and Termux
  OpenCV 5.1.0 builds (aarch64_defconfig has USE_BARCODE=y; Termux config still to be written) and in the portable build (16.x).
- MILESTONE 2026-11-21 ~19:20: `make stack STACKFLAGS=--build` (configs/host_defconfig, linux x86_64 host) ran end to end from clean build dirs: modules, ffi,
  lws, opencv (OpenCV 5.1.0), sound (10 modules), nanovg, glfw, debugger all built; engines skipped (existing builds), wrappers up to date.
  NEXT: smoke test of what was built (load every module, barcode/aruco functional test, engine wrappers), then Pi and Termux through the same menu, then the portable glibc build and CI.
- Smoke test, host x86_64 (2026-11-21), first pass: all 49 built .so modules load in qjsm (qjs-modules 34, ffi, lws, opencv, 10 sound, nanovg, glfw; LD_LIBRARY_PATH=/opt/opencv-5.1.0-x86_64/lib for opencv.so).
  barcode: qjs-opencv tests/test_barcode.js passes (constructor shapes, detect/decode on a blank image; no real code decoded yet).
  FINDING aruco: the binding exports only cv.aruco.drawDetectedMarkers / drawDetectedDiamonds / drawDetectedCornersCharuco: no ArucoDetector, Dictionary, detectMarkers, generateImageMarker, CharucoBoard/CharucoDetector, so aruco cannot detect yet. The user wants to use it: feature request for the qjs-opencv session (user said go 2026-11-21, handed to the qjs-opencv session: Dictionary, ArucoDetector, generateImageMarker, Board/CharucoBoard/CharucoDetector, tests/test_aruco.js, real QR decode in test_barcode.js).
  OPEN smoke tests: real barcode/QR decode from an image, wrappers (libqjs-sm/v8/jsc), nanovg/glfw (needs a display), lws server round trip, sound (device-free: sndfile/samplerate offline), debugger.
- Fisheye camera on the Pi (user, 2026-11-21): needs calib3d to undistort. Handed to the qjs-opencv session. Host build exports cv.fisheye (calibrate, initUndistortRectifyMap,
  undistortImage, estimateNewCameraMatrixForUndistortRectify, projectPoints, ...), remap, convertMaps, calibrateCamera, findChessboardCorners(SB); NOT at top level: undistort,
  initUndistortRectifyMap, getOptimalNewCameraMatrix, cornerSubPix, solvePnP, projectPoints, undistortPoints, calibrateCameraRO, stereoCalibrate, general CALIB_* constants; LCCV undefined on
  the host. Asked for: verify, bind the missing pieces, tests/test_fisheye.js (synthetic fisheye calibrate + undistort), examples/fisheye-undistort.js, Pi capture path (LCCV vs V4L2) and
  speed note. Then run on the Pi with the deployed OpenCV 5.1.0 build (smoke target). Unknown: which camera module the user has.
- qjs-opencv answer (2026-11-21): confirmed missing: undistort, initUndistortRectifyMap, getOptimalNewCameraMatrix, getDefaultNewCameraMatrix, cornerSubPix, solvePnP(Ransac/Generic), projectPoints, undistortPoints, undistortImagePoints, calibrateCameraRO, stereoCalibrate, drawFrameAxes, Rodrigues, findCirclesGrid, initCameraMatrix2D, CALIB_*/SOLVEPNP_* constants. Plan: aruco detection first, then calib3d + fisheye test/example/Pi note. User decision: close the whole gap (also calibrateCameraRO, stereoCalibrate, solvePnPGeneric, undistortImagePoints, findCirclesGrid, initCameraMatrix2D); plus a gap list of the rest of calib3d for the user.
- USER PRIORITY (2026-11-21): only `make menuconfig` + `make stack` matter for now; functional tests of the bindings (barcode/aruco/fisheye decode, sound, lws round trip, wrappers) come later. "Smoke test" for the stack = built and loads (49 modules on the host), per target.
- qjs-opencv delivered (2026-11-21, uncommitted, verified in a scratch dir with OPENCV_PREFIX=/opt/opencv-5.1.0-x86_64, not through the stack path): aruco detection (Dictionary, ArucoDetector, Board/GridBoard/CharucoBoard, CharucoDetector, generateImageMarker; test_aruco 9 ok), calib3d gap closed (undistort, initUndistortRectifyMap, getOptimalNewCameraMatrix, cornerSubPix, undistortPoints, projectPoints, solvePnP*, Rodrigues, findCirclesGrid, initCameraMatrix2D, calibrateCameraRO, stereoCalibrate + CALIB_*/SOLVEPNP_*), fisheye bugs fixed (calibrate returned undefined, projectPoints, stereoRectify), VideoCapture.release, real EAN-13 decode in test_barcode; test_fisheye 16 ok; examples/fisheye-undistort.js, doc/fisheye.md. Still unbound (their list): findEssentialMat, findFundamentalMat, recoverPose, triangulatePoints, ... see their report; user decides.
  Pi capture: a CSI fisheye module needs cv.RaspiCam (LCCV, USE_LCCV with libcamera found at configure); V4L2 VideoCapture only for USB cameras. OPEN: aarch64_defconfig passes BUILD_LIBCAMERA=OFF, check that the Pi cross build finds libcamera (sysroot) so RaspiCam exists; `typeof cv.RaspiCam` on the Pi.
  qjs-opencv committed 2026-11-21 (8bb220a, 07af815). OPEN: next `make stack` run rebuilds qjs-opencv with these sources: that is the stack-path verification.

### 16.y SpiderMonkey shim milestone for qjs-sound (requested by the qjs-sound session 2026-11-23, NOT yet confirmed by the user here)
- Goal: stk.so + sndobj.so unchanged on SpiderMonkey; the shim (poc/qjs-sm.cpp) must export the 53 JS_*/js_* symbols they import
  (stk 52, sndobj 50; confirm with tools/qjs-symbol-audit.sh), a host loading two modules in one process, and a loader contract
  (globals per module, args via a global array; no ESM/TLA/std/os on SM).
- Acceptance (run by qjs-sound): (1) sndobj alone (HammingTable, pushIn, PVA->PVS, block energy > 0); (2) stk alone (Bowed noteOn/tick toFloat32);
  (3) both in one run; (4) morph-instrument (MIDI via RtMidiIn, RtWvOut blocking loop ~5.8 ms).
- Open: user go-ahead, then it competes with the stack priority (Pi/Termux stack, smoke tests).

### 16.z Toolchain detection (user request 2026-11-24)
- [x] tools/kconfig/toolchains.sh: `list` (gcc cross, clang+~/sysroots/*, Android NDKs per ABI, emscripten, wasi-sdk, musl-gcc), `gen ID`, `env ID`;
      `make toolchains`, `make toolchain-file TC=id`; DRIVER_TOOLCHAIN in Config.in; stack.sh uses plain `cfg` with TOOLCHAIN/builddir/PKG_CONFIG of the
      selected id (dry run verified for clang-pi; no real configure yet).
- [ ] Real configure with clang-pi (replaces cfg-aarch64) and with an NDK entry; check OPENCV_PREFIX outside the sysroot (find-root-path ONLY).
- [ ] Menu: a choice generated from `list` (now a free string); Termux (NDK + sysroots/termux find root), mingw/musl/emscripten/wasi verify with one project.
- Found: /usr/bin/aarch64-linux-gnu-gcc is a dangling symlink (gcc-14 missing), so it is not listed; the Pi goes through clang-pi.

### 16.w Binary tarball of the whole stack (user 2026-11-24; scripts written, not run)
- [x] `stack.sh --stage DIR` (cmake --install --prefix DIR), `tools/kconfig/package.sh` (`make package`, PACKAGEFLAGS="--name N", MAX_GLIBC=2.31 fails when a file needs newer):
      stage, report newest GLIBC_/GLIBCXX_, tar.gz + sha256 in build/package/.
- [x] `tools/sysroot/debian-sysroot.sh` (`make sysroot-bullseye|sysroot-buster`, SYSROOTFLAGS=-n): debootstrap an old Debian into /opt/debian-<suite>; needs
      root and `apt install debootstrap` (neither installed yet): the user runs it. toolchains.sh then lists `clang-debian-bullseye`.
- [ ] After the sysroot: set DRIVER_TOOLCHAIN="clang-debian-bullseye" in a portable_defconfig, `make package`, expect max GLIBC 2.31.
- Catches: /opt/opencv-5.1.0-x86_64 was built on the host glibc 2.39: the portable build needs an OpenCV built against the sysroot (build-opencv.sh with
  the toolchain file); engines (SpiderMonkey/V8/JSC) are host builds and would need the same; libs from the sysroot are .so of bullseye: bundle or link static?
  (decide: the tarball carries only our modules + bundled non-glibc libs; glibc and libstdc++ stay the system's, check with MAX_GLIBC.)

### 16.v qjs-ort design notes (project dir created 2026-11-24 in ~/Sources/quickjs/qjs-ort, its TODO.md has the task order; user 2026-11-24; quickjs-native-bindings skill loaded; NOT started, stack has priority)
Survey (section 0 of the skill; from knowledge of the APIs, not freshly fetched, redo before implementing): onnxruntime-node/-web (JS),
onnxruntime (Python), ort (Rust), onnxruntime_go. They agree on:
- a Session created from a file path or a Buffer plus options (execution providers, threads): `InferenceSession.create(pathOrBuffer, opts)`;
- metadata: inputNames/outputNames, per input type and shape;
- `run(feeds)` takes a dict name -> tensor and returns a dict name -> tensor (optional list of output names to fetch);
- a Tensor is (type, typed-array data, dims); `.data`, `.dims`, `.type`; data is a view, not decoded elements;
- errors are exceptions; explicit release/dispose next to GC.
Proposed qjs-ort API (module `ort`, ORT 1.32 C API from ~/sysroots ort-1.32.0 headers; the C API has no C++ needed):
- `class Tensor(type, data, dims)`: type 'float32'|'int64'|'int32'|'uint8'|'bool'|'string'..., data a matching TypedArray (zero copy, keep a reference),
  `.dims`, `.type`, `.data`. Splice-onto-TypedArray not needed: a normal class with opaque OrtValue.
- `class Session(pathOrArrayBuffer, {providers, intraOpThreads, interOpThreads, graphOptimization, logLevel})`; `.inputNames`, `.outputNames`,
  `.inputs` / `.outputs` ([{name,type,dims}]), `run(feeds, outputNames?)` -> {name: Tensor} (sync first; `runAsync` via a worker thread +
  promise only after, QuickJS is not thread-safe, see section 13), `release()`.
- `ort.version`, `ort.providers` (available execution providers).
- One JSClassID per class (Strategy: no hierarchy). Finalizers call OrtApi Release*; Tensor output views must own or copy (JS_NewArrayBufferCopy first,
  zero-copy later with a free callback that releases the OrtValue).
- CMake: FindONNXRuntime (ORT_PREFIX, pkg-config, else NuGet fetch like build-opencv.sh's fetch_onnxruntime), module `ort`, doc/native/ort.md, tests/ort-test.js
  with a tiny model generated in the test (no download). Runs on Bun/Node/Deno through the N-API adapter once the stack milestone is done.
- Use cases: user-trained sequence models for sound design / synth parameters / basslines (train on the workstation, export ONNX, run on Pi and phone).
