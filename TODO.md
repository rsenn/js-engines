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
Experiment makefiles: `make -C qjs-api-wrap -f {jsc,v8,spidermonkey}.mk [check]`. State on 2026-11-18, none compiles yet:
- jsc: 1 error, typo `JSEvaluatedScript` -> `JSEvaluateScript` (jsc-qjs-wrap.cpp:288).
- v8 (15.9): `FunctionCallbackInfo::Data()` -> `DataV2()`, `External::New/Value()` now take an `ExternalPointerTypeTag`,
  `Isolate` needs `v8::` (lines 357-372), `Local<Data>` vs `Local<Value>` conversion (line 372).
- spidermonkey (ESR 153): 9 errors (`JS::NewContext`/`DestroyContext`/`Object`/`Evaluate` misuse, `JSAtom` typedef clash,
  `JS_GetRuntime` linkage); details in `NOTES.md`.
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
