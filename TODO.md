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
- jsc and spidermonkey link a `.so` (SM also needs `libjsrust.a`); v8 builds `qjs-v8.o` only, because the GCC-built
  `libv8_monolith.a` is not PIC (TPOFF32 TLS). Rebuilding V8 with PIC is a ~1 h job, postponed.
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
- [ ] V8: rebuild with PIC/`v8_monolithic_for_shared_library` (`build-v8.sh` changed 2026-11-18, **needs a rebuild**, then `make -f
      qjs-api-wrap/v8.mk` should link a `.so`); then port the PoC to V8 and JSC.
- [ ] Retire/merge `qjs-api-wrap/*.cpp` (hand-written API that is not `quickjs.h`-compatible) into this design.
