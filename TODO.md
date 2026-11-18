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
      `js-utils.h`, `js-typedarray.h`); coverage report vs. what the compat layer implements (tool-registry scanners).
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
- Order: audit -> `QJS_ENGINE` + SpiderMonkey with host event loop (lws pump + Promise jobs after every callback) -> qjs-lws pilot
  (req/s benchmark: JS handler on QuickJS vs SM/V8) -> qjs-sound -> qjs-opencv -> V8/JSC.
- Engine API drift: pin the compat layer per engine version (ESR major, V8 milestone).
