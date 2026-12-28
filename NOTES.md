# Knowledge base: JS engine builds and the QuickJS compatibility wrappers

Everything learned so far, so it can be picked up cold. Open work is in `TODO.md`, changes in `ChangeLog`.
Facts below were verified on this machine (Ubuntu, 8 cores, 31 GB RAM) on 2026-11-17/18 unless marked "unverified".

## Goal

Run native modules written against the QuickJS C API (`js_init_module*`, `JS_NewCFunction`, `JS_SetOpaque`, ...)
on SpiderMonkey, V8 and JavaScriptCore through a compatibility layer (`qjs-api-wrap/*-qjs-wrap.cpp`).
First test modules: `~/Sources/quickjs/examples/` (see "Test modules").

## Toolchain on this host

- clang/clang++ 22.1.8 (Ubuntu), gcc/g++ 16.0.1 (PPA trunk), cmake 3.28.3, ninja 1.11.1 (`/opt/depot_tools/ninja`),
  gn (`/opt/depot_tools/gn`, a wrapper that needs the checkout's `buildtools`), python3 3.14.8 (pyenv),
  python2.7 2.7.5 (`/usr/local/bin`, no pip, no virtualenv), rustc/cargo in `~/.cargo/bin`, autoconf2.13, gperf, ruby, perl.
- `/opt/aarch64-linux-android-4.9/lib/python2.7` leaks into python2.7 and prints harmless `_strptime` tracebacks
  during NSPR configure/make; ignore them.
- `rtk` wraps shell output on this machine; if a result looks truncated or empty re-run as `rtk proxy <cmd>`.
- `git status` in the WebKit checkout takes many minutes (9.5 GB incl. LayoutTests/JSTests); run it in the background
  or restrict it to paths. `git status` there also refreshes the index, later calls are faster.

## Build scripts (all verified, all resumable)

Run from the repository root: `./build-spidermonkey.sh`, `./build-v8.sh`, `./build-jsc.sh` (`JOBS=n` to limit cores).
Each ends with a smoke test. Outputs live under `build/` (ignored) except V8, which uses `v8/out/x64.release`.

### JavaScriptCore (`build-jsc.sh`) - clang, CMake + Ninja, port JSCOnly

- Builds from the `WebKit/` tree (`-S WebKit`); `Source/cmake/WebKitCommon.cmake` lives there. The old top-level
  `JavaScriptCore/` directory is a stale standalone mirror (github.com/apple-opensource/JavaScriptCore, 2021) and is not
  a buildable project; it is ignored by git.
- Flags: `-DPORT=JSCOnly -DCMAKE_BUILD_TYPE=Release -DENABLE_STATIC_JSC=OFF -DDEVELOPER_MODE=OFF -DENABLE_API_TESTS=OFF`.
  `STATIC=1` gives `libJavaScriptCore.a`.
- Output: `build/jsc/bin/jsc`, `build/jsc/lib/libJavaScriptCore.so` (41 MB). Public C API headers:
  `build/jsc/JavaScriptCore/Headers/JavaScriptCore/` (generated; also `WebKit/Source/JavaScriptCore/API/`).
- Fresh configure takes ~85 s, full build is long (unmeasured, tens of minutes on 8 cores). Run `jsc` with `LD_LIBRARY_PATH=build/jsc/lib`.
- Trap: a CMake build dir is bound to its source path. `WebKit/WebKitBuild/JSCOnly/Release` was configured from
  `/home/roman/Sources/js-engines` (tree was moved) and fails with "source directory does not exist". Never reuse it.

### V8 15.9 (`build-v8.sh`) - GCC, GN + Ninja, monolith

- A bare clone is not buildable. `gclient sync --nohooks --no-history` fetches `build/`, `buildtools/`, abseil, zlib,
  icu, libc++, perfetto ... (several GB). The gclient root is `./.gclient` (solution `v8`); `v8/.gclient` has the wrong
  root (it would put deps in `v8/v8`). `v8/v8/` is an old nested gyp-era checkout, unused.
- gclient refuses a dependency path that goes through a symlink: the hand-made `v8/third_party/googletest/src ->
  /usr/src/googletest` had to be removed. gclient also refuses to rebase a dirty dependency: `third_party/icu` had
  generated gyp makefiles and an edited `scripts/make_data_cpp.py`; the script stashes them (`git stash list` there).
- Hooks are skipped (they download clang, sysroot, rust, cpython). Compensations: `gn gen --script-executable=python3`
  (`.gn` points at a CIPD python that is not fetched), `use_dummy_lastchange = true`.
- Why GCC: Chromium's `build/config/compiler` adds `-fno-lifetime-dse`, `-fdiagnostics-show-inlining-chain` and
  `-fsanitize-ignore-for-ubsan-feature=...` unconditionally for `is_clang`; stock clang 22 rejects them
  ("unknown argument"). Using stock clang would also need a shim for `libclang_rt.builtins.a` (Ubuntu keeps it in
  `lib/linux/libclang_rt.builtins-x86_64.a`, GN expects `lib/<triple>/libclang_rt.builtins.a`, and `clang_version`
  defaults to 24). Dropped in favour of GCC.
- args.gn (see script): `is_clang=false use_sysroot=false use_custom_libcxx=false use_siso=false enable_rust=false
  treat_warnings_as_errors=false use_dummy_lastchange=true symbol_level=0 v8_enable_sandbox=false
  v8_enable_temporal_support=false v8_enable_ecma402_icu4x=false v8_enable_partition_alloc=false
  cppgc_enable_object_section_gcinfo=false v8_monolithic=true v8_use_external_startup_data=false`.
  Reasons: sandbox asserts `use_safe_libcxx`; Temporal and ICU4X need Rust crates (`enable_rust` asserts);
  partition_alloc has a missing `<cstddef>` under GCC 16 (`internal_allocator_forward.h`); cppgc's
  `gc_info_section` variable-template attribute is a "section type conflict" under GCC.
- Output: `v8/out/x64.release/d8`, `obj/libv8_monolith.a`; `d8 -e 'print(version())'` prints `15.9.0 (candidate)`.
  V8 is built with pointer compression (`V8_COMPRESS_POINTERS`, shared cage): embedders MUST compile with the same
  `-D` defines (take them from `obj/d8.ninja`, `defines =`), `qjs-api-wrap/v8.mk` does that.
- `v8/CMakeLists.txt` only builds cppgc (generated by `tools/cppgc/gen_cmake.py`), it cannot build V8; the old
  `build-v8-cmake.sh` was deleted.
- Local edits in the V8 checkout, not needed and not committed: `DEPS` (only rewrites `Var('chromium_url')` to the
  literal URL) and `tools/cppgc/gen_cmake.py` (skips `FormatCMake`). Untracked: `CMakeLists.txt`, `GNUMakefile`,
  `gcc-RelWithDebInfo/`.

### SpiderMonkey ESR 153 (`build-spidermonkey.sh`) - clang, mach + mozconfig (verified, clean rebuild ~7 min)

- Source: submodule `spidermonkey` = github.com/mozilla-firefox/firefox, branch `esr153` (Firefox 153.8.0), shallow
  (`.gitmodules`: `shallow = true`). Clone with `git clone --depth 1 --branch esr153 --single-branch` (about 470k
  files in the checkout); `git submodule add --depth 1 -b esr153` FAILED ("origin/esr153 is not a commit"), so clone
  first and then `git submodule add <url> spidermonkey` to adopt it.
- Built through `./mach build` with a generated mozconfig (`build/spidermonkey.mozconfig`): `CC=clang CXX=clang++`,
  `--enable-project=js --enable-optimize --disable-debug --disable-tests`, `MOZ_OBJDIR=build/spidermonkey-esr153-obj`.
  `--without-wasm-sandboxed-libraries` is not a valid option for the js project (configure: "Unknown option").
- `MOZBUILD_STATE_PATH=build/mozbuild-state` keeps mach's virtualenvs/toolchain state out of `~/.mozbuild`.
- configure needs `cbindgen`; the script `cargo install cbindgen --locked --root build/tools` when none is on PATH
  and passes `CBINDGEN`. rustc/cargo 1.99.1 from rustup were fine. No `mach bootstrap` needed.
- mach prints only warnings/errors when it detects an AI agent, so a failed configure shows just "Fix above errors":
  run `./mach --no-interactive configure` with `MOZCONFIG` and `MOZBUILD_STATE_PATH` set to see the cause.
- Use a dedicated objdir name per SpiderMonkey version: the first objdir was shared with the 45.0.2 build and kept its
  stale files (`libmozjs-45.so`, nspr).
- Output: `build/spidermonkey-esr153-obj/dist/bin/js` (274 MB, statically linked engine), `dist/bin/libmozjs-153.so`
  (268 MB), `js/src/build/libjs_static.a`; headers in `dist/include`. `js -e 'print(1+1)'` works.
- Embedders need the platform defines `-DXP_UNIX -DXP_LINUX` (otherwise `mozilla/UniquePtrExtensions.h`: "Unsupported
  OS?"); `qjs-api-wrap/spidermonkey.mk` sets them.

### SpiderMonkey 45.0.2 (HISTORICAL, replaced by ESR 153; tarball logic removed from the script)

- Source: `mozjs-45.0.2.tar.bz2` (97508152 bytes, sha256 `570530b1e551bf4a459d7cae875f33f99d5ef0c29ccc7742a1b6f588e5eadbee`),
  from `https://archive.mozilla.org/pub/spidermonkey/releases/45.0.2/`. The archive's releases end at 45.0.2.
- The tree the user had compiled by hand was patched (Wasm.h, jsobj.h, ParseNode, libffi, editline, ...) and its edits
  were NOT needed: the pristine tarball builds with the flags below. That tree was deleted on request.
- Mozilla virtualenv bootstrap cannot run (pip 6.0.6 wheels, python2.7 without pip). Bypass: `DONT_POPULATE_VIRTUALENV=1`
  plus a `PYTHONPATH` with the directories the `virtualenv_packages.txt` `.pth` entries would add (python/mozbuild,
  mach, which, jsmin, blessings, configobj, mock, futures, psutil, pystache, pyyaml/lib, requests, redo,
  other-licenses/ply, build, config, layout/tools/reftest, xpcom/typelib/xpt/tools, dom/bindings(+parser), tools/docs,
  every `testing/mozbase/*`), and `buildconfig.py` copied into `<objdir>/build` (the virtualenv would do that).
- clang 22 rejects the 2015 code and the old autoconf tests: use `CFLAGS="-std=gnu89 -w -fPIC"`,
  `CXXFLAGS="-std=gnu++11 -w -fPIC"`; `-fPIC` is needed to link `libmozjs-45.so`.
- configure: `--disable-debug --enable-optimize --disable-tests --disable-ctypes --without-intl-api --disable-jemalloc
  --enable-nspr-build`. `--with-system-icu` is dropped (ICU 74 is too new). `--disable-jemalloc` because mozjemalloc
  needs `<sys/sysctl.h>`, which modern glibc no longer ships.
- make: pass `VISIBILITY_FLAGS="-I<obj>/dist/system_wrappers"`: the default adds `-include config/gcc_hidden.h`, which
  hides the declarations of libc (`ceil floor calloc ...`) and fails at link ("hidden symbol not defined locally").
- The first make pass races `selfhosted.out.h` against the compile; a second `make` finishes (the script retries once).
- Output: `build/spidermonkey-obj/js/src/shell/js` (also `dist/bin/js`), `js/src/libjs_static.a`,
  `js/src/libmozjs-45.so`. `js -e` works; `version()` returns 0 unless set.
- SM 45 API: `JSAutoCompartment`, `JS::CompartmentOptions`, `JS_NewGlobalObject`; there is no `js/Realm.h`.

## Wrappers in `qjs-api-wrap/` (copied from `~/Desktop/qjs-api-wrap/`, unchanged)

Makefiles: `jsc.mk`, `v8.mk`, `spidermonkey.mk` (`make -f X.mk check` = syntax only, no target = shared library into
`build/qjs-api-wrap/`). Tutorials (`quickjs_to_*_wrapper_tutorial.md`) describe the intended design. State 2026-11-18, none compiles:

| Wrapper | Errors |
|---|---|
| `jsc-qjs-wrap.cpp` | typo `JSEvaluatedScript` -> `JSEvaluateScript` (line 288); otherwise the only error |
| `v8-qjs-wrap.cpp` | `FunctionCallbackInfo::Data()` is now `DataV2()`; `External::New/Value` need an `ExternalPointerTypeTag`; `Isolate` without `v8::` (lines 357-372); `Local<Data>` to `Local<Value>` conversion (line 372) |
| `sm-qjs-wrap.cpp` | against ESR 153 (9 errors): `JSAtom` typedef redefinition (line 22), `JS::NewContext`/`JS::DestroyContext` do not exist (121, 131: the context API is `JS_NewContext`/`JS_DestroyContext`), `JS_GetRuntime` language-linkage clash (135), `JS::Object` is not a type (200-244: use `JSObject*`/`JS::RootedObject`), `JS::Evaluate` needs `js/CompilationAndEvaluation.h` (255) |

Design facts from reading `jsc-qjs-wrap.cpp`: the wrapper declares the QuickJS types itself inside the `.cpp`
(`JSValue` is a struct holding a `JSValueRef`; `JS_EXCEPTION` is the sentinel `0xDEADBEEF`; `JS_NULL` and
`JS_UNDEFINED` are both `{NULL}`, which cannot tell them apart); there is NO public header, so a module compiled against
`quickjs.h` cannot link against it yet. No wrapper has a test.

## Test modules: `~/Sources/quickjs/examples/` (QuickJS git `3343b0c`, 2026-11-14)

- `fib.c` -> `fib.so`: one function. `test_fib.js` imports it: `import { fib } from "./fib.so"`.
- `point.c` -> `point.so`: a class `Point` with accessors and a method; `test_point.js` subclasses it
  (`class ColorPoint extends Point`), so the constructor must honour `new_target.prototype`.
- `hello.js`, `hello_module.js` (+ `fib_module.js`, `message.json`): plain JS/JSON modules, no native code.
- Built with `-DJS_SHARED_LIBRARY` the entry point is `js_init_module` (otherwise `js_init_module_<name>`);
  `#include "../quickjs.h"`.

QuickJS API surface the two native examples need (the minimum for the wrappers, in order of first use):

- Values: `JSValue JS_EXCEPTION JS_UNDEFINED`, `JS_IsException`, `JS_FreeValue`, `JS_NewInt32`, `JS_NewFloat64`,
  `JS_ToInt32`.
- Functions: `JS_CFUNC_DEF`, `JSCFunctionListEntry`, `JS_NewCFunction2(.., JS_CFUNC_constructor, 0)`,
  `JS_SetPropertyFunctionList`, `JS_CGETSET_MAGIC_DEF` (getter/setter with a `magic` int).
- Modules: `JSModuleDef`, `JS_NewCModule`, `JS_AddModuleExport`, `JS_AddModuleExportList`, `JS_SetModuleExport`,
  `JS_SetModuleExportList`. The importing side needs ES-module loading of `./x.so` (dlopen of `js_init_module`).
- Classes: `JSClassID`, `JS_NewClassID`, `JSClassDef` (name + `finalizer`), `JS_NewClass`, `JS_GetRuntime`,
  `JS_NewObject`, `JS_NewObjectProtoClass`, `JS_GetPropertyStr`, `JS_SetConstructor`, `JS_SetClassProto`,
  `JS_SetOpaque`, `JS_GetOpaque`, `JS_GetOpaque2` (throws a TypeError when the class does not match).
- Memory: `js_mallocz`, `js_free`, `js_free_rt` (finalizer runs with a runtime, not a context).
- Semantics to honour: finalizer gets a possibly NULL opaque; the constructor must create the object from
  `new_target`'s prototype so subclassing works; getter/setter pairs share one C function through `magic`.

## SpiderMonkey on Termux, native configure (verified 2026-11-20, build not run)

`mach configure` for ESR 153 passes on the phone (aarch64, Termux, clang 21.1.8, Python 3.14) as an Android
target. It needs five things, none of them in `build-spidermonkey.sh` yet (its `--host/--target=...-gnu`
workaround cannot work: Termux has no glibc):

1. `mozconfig`: `--target=aarch64-unknown-linux-android24`, `--with-android-ndk=~/fake-ndk`,
   `--with-android-toolchain=~/fake-ndk/toolchains/llvm/prebuilt/linux-aarch64`,
   `--with-android-lldb-server=$PREFIX/bin/true`, `CC=clang CXX=clang++`.
2. A fake NDK `~/fake-ndk` (the only thing configure checks is its shape): `source.properties` saying
   `Pkg.Revision = 29.0.13113456` (ESR 153 accepts exactly r29, a spoof), and `toolchains/llvm/prebuilt/linux-aarch64/`
   with `sysroot/` copied from a real NDK of the workstation (the sysroot is plain data: `rsync` from
   `/opt/android-ndk-r27c/toolchains/llvm/prebuilt/linux-x86_64/sysroot/`, 144 MB) and `lib/clang` linked to Termux's
   `$PREFIX/lib/clang`. In `sysroot/usr/lib/aarch64-linux-android/` link `libc++_shared.so` and `libunwind.a` to
   `$PREFIX/lib/` (Termux's clang 21 headers must link against Termux's libc++). A hand-made sysroot of symlinks
   failed at the `clock_gettime` link check (`-lc++_shared`).
3. The pkg `rustc`/`cargo` first: `RUSTC=$PREFIX/bin/rustc CARGO=$PREFIX/bin/cargo`, and `~/.cargo/bin` (rustup shims
   with no toolchain) behind `$PREFIX/bin` in `PATH`, else mach runs `rustup which rustc` and fails.
4. `CBINDGEN=~/.cargo/bin/cbindgen` (0.29.4, built with cargo on the phone, runs fine).
5b. (found by the first real build) mozglue links with `-static-libstdc++`, but Termux's patched clang still emits
   `-lc++_shared`, in static mode, so lld wants `libc++_shared.a`: write a linker script
   `sysroot/usr/lib/aarch64-linux-android/libc++_shared.a` containing `INPUT(libc++_static.a libc++abi.a)` (NDK r29 is
   clang 21 like Termux's). Without it `libmozglue.so` fails with `unable to find library -lc++_shared`.
5. A `sitecustomize.py` on `PYTHONPATH` that makes `platform.uname().system` say `Linux` when it says `Android`:
   Python 3.13+ reports `Android`, `mozinfo` falls back to `unknown` and crashes in `config.status` with
   `TypeError: expected string or bytes-like object, got 'unknown'`.

No `ulimit -v` on the phone (Python aborts at startup with 6 GB). Scratch files of that run are on the phone in
`~/tmp/sm-configure/` (`mozconfig`, `shim/sitecustomize.py`, `configure.log`, `obj/`). `build-spidermonkey.sh` now has this as an autodetected Termux mode (`CONFIGURE_ONLY=1` stops after configure;
tested on the phone 2026-11-20: configure complete). With a real NDK r29 (copy its `source.properties` and sysroot, see
the script header) the revision spoof is skipped. BUILT 2026-11-20: with a real NDK r29 (`/opt/android-ndk-r29`, aarch64 sysroot rsynced to the phone) the full
`mach build` took about 22 minutes at `JOBS=4` on the phone (8 cores, 7 GB RAM, 2.5 GB free) and produced
`dist/bin/js` (`JavaScript-C153.8.0`, 274 MB unstripped, PIE aarch64, RUNPATH into the objdir),
`dist/bin/libmozglue.so` and `js/src/build/libjs_static.a` (485 MB); `js -e` runs. Not done: the QuickJS API wrapper
against it (`qjs-api-wrap/spidermonkey.mk` on the phone).

## Decisions and open questions

- Repository: `git init` in the project root; engines vendored as submodules, not staged:
  `v8` (github.com/v8/v8 @ `87b0595e60b`, an ancestor of origin/main), `WebKit` (github.com/WebKit/WebKit @
  `c275395462b`, a current ref), `spidermonkey` (esr153 @ `7a005ddca7c`, see next). Submodule `ignore = dirty`. `.gitignore` covers
  `build/`, `.gclient*`, `.gcs_entries`, `.cipd/`, `du.txt`, the tarball and the stale `JavaScriptCore/`.
  Upstream: bare repo `/var/lib/git/js-engines.git` (other repos there are `*.git`, mode 2775), then `origin`, push `main`.
  No source patches were needed for any engine, hence no `.diff` files; the build scripts only use flags.
- SpiderMonkey: 45.0.2 is the last tarball on archive.mozilla.org, newer versions exist only in VCS. Decided and done
  2026-11-18: `github.com/mozilla-firefox/firefox` branch `esr153` as a shallow submodule (other branches there:
  `release`, `main`, `esr140`, `esr128`, `esr115`). The modern API matches `sm-qjs-wrap.cpp` better (`js/Realm.h`).
- Not yet checked: whether WebKit's working tree has local edits (its `git status` was still running); the build used the
  tree as it was, and no WebKit patch was needed.
- Not yet done: public `quickjs.h`-compatible header for the wrappers, a loader for `.so` modules, tests with the
  examples above, ASan/valgrind run.

## Facts moved out of TODO.md (2026-11-26 cleanup; full history in `git log -p TODO.md`)

### Raspberry Pi (`raspi4`): network setup (applied 2026-11-19)
- Problem was an unsupervised `dhclient` plus three network stacks at once (ifupdown, NetworkManager, systemd-networkd). Fix, applied with a
  timed rollback: NM `managed=true`, profile `eth0-dhcp` (dhcp-timeout infinite, autoconnect), eth0 stanza commented out in
  `/etc/network/interfaces`, `eth0.network` renamed `.disabled`, systemd-networkd disabled, persistent journal (`/var/log/journal`).
  Backup `/root/net-backup`, rollback `/root/net-rollback.sh`. The dhclient `ntp` hook no longer runs (ntpd uses its own servers).
- WiFi: NM profile `ankh-morporkh` (route-metric 600, key only in the root-only keyfile on the Pi). Dispatcher
  `/etc/NetworkManager/dispatcher.d/90-wifi-off-on-ethernet` (copy `tools/pi/90-wifi-off-on-ethernet`): wlan0 disconnected while eth0 is up and
  its gateway answers ping. Verified by hand (wifi dropped; with eth0 down for 50 s wlan0 took over, ssh on 192.168.178.67).
  `nmcli dev connect wlan0` fails; use `nmcli con up id <profile> ifname wlan0`.
- Not verified: a real renewal after 5 days, a cable replug, boot without cable, cable pull with the link up. `wpa_supplicant.conf` has
  `country=US`; set the right country if a 5 GHz DFS channel misbehaves. `dump1090-fa` crash-loops (no SDR stick): unrelated, untouched.

### OpenCV 5.1.0 builds for the Pi and Termux (2026-11-21, `build-opencv.sh` in qjs-opencv)
- Usage: `./build-opencv.sh [-n] host|pi|termux|pi-cross|termux-cross [configure|build|install|deploy|smoke|where]`; variables `version`, `sourcedir`,
  `PROFILE=full|min`, `BUILD_LIST`, `prefix`, `STAGE`, `JOBS`, `FORCE=1`. Toolchain files are generated per run. Prefixes: host
  `/opt/opencv-<ver>-x86_64`, pi `/opt/opencv-<ver>-aarch64` (cross stage `...-aarch64-stage`), termux `$PREFIX/opt/opencv-<ver>` (cross stage
  `...-aarch64-termux-stage`). `OpenCV_DIR` is `<prefix>/lib/cmake/opencv<major>` everywhere.
- Pi cross traps fixed: mlas needs `CMAKE_ASM_COMPILER_TARGET`; the Pi's TBB 2020.3 breaks clang 22 (`WITH_TBB=OFF`, pthreads); libavif 0.8.4 too
  old (`WITH_AVIF=OFF`); the sysroot's OpenJPEG cmake config names missing files (bundled OpenJPEG). ORT 1.32.0 comes from a repacked NuGet tgz
  (github releases 404 here; `-DWITH_ONNXRUNTIME=ON -DDOWNLOAD_ONNXRUNTIME=ON -DONNXRUNTIME_VERSION=1.32.0`); the NuGet lib has no versioned
  name, so `libonnxruntime.so.1` needs a symlink by hand.
- Pi: full profile with GTK3, FFmpeg, GStreamer, V4L, ORT, no AVIF; deployed to `pi@...:~/ci-work/deploy/opencv-5.1.0-aarch64`, smoke tested.
- Termux: full profile, GStreamer 1.28.9, ORT (Termux package), TBB (OpenCV's bundled 2022.1, not the installed 2023.2), Tesseract; no FFmpeg,
  gphoto2, GTK or MediaNDK. The NDK camera lists 4 cameras but `openCamera` is PERMISSION DENIED from Termux, `/dev/video*` too (SM-G991B,
  Android 15). Deployed stripped (106 MB); stage `/opt/opencv-5.1.0-aarch64-termux-stage/`.
- The Termux sysroot copy is refreshed by hand (`make sysroot-termux` over `~/mnt/termux`, mounted through the tunnel
  `sshfs -p 22222 localhost:.. ~/mnt/termux`). Needed cmake on the Pi for qjs-opencv: 3.28 (`/opt/cmake-3.28.3-linux-aarch64`).

### opencv.js (wasm) versus native qjs-opencv (measured 2026-11-18)
- `@techstark/opencv-js` 5.0.0 (single thread) under Node, models from `~/.local/share/opencv-imgproc/models/`: all four load (u2netp 109 ms,
  MobileSAM encoder 351 ms, decoder 185 ms, MI-GAN 239 ms). u2netp forward 320x320: wasm 9056 ms vs native 218 ms (about 40x), same saliency.
- MobileSAM does not run as the production code uses it: opencv.js has no `Mat.reshape`, no n-d Mat constructor, no `cv.CV_64S`, no
  `Net.getLayerNames/getLayer/dump`, no `setPreferableTarget`, no `imwrite`; an NCHW `blobFromImage` input throws a native exception. Native
  MobileSAM encoder (8 cores, 1024x1024): load 195 ms, forward 757 ms.
- Conclusion: heavy models stay native on the server; wasm is for the in-browser cell and small models (u2netp, YuNet). Closing the gap needs a
  custom emscripten build of qjs-opencv or an extended whitelist, plus threads+SIMD (COOP/COEP).

### Local sub-agent harness: `ollama-repl` with the freellmapi gateway (2026-11-19, from the qjs-lws session)
- Installed in `/usr/local/bin` (`ollama-repl`, `ollama-repl-ctl`, `lib/*.js`); the binary will be renamed (TUI rework), qjs-lws will tell.
- Start: `FREELLMAPI_KEY=<unified key> ollama-repl --provider freellm --model auto:fast --root <dir> --listen --name je1 --yes` (the key only in the
  command's environment, never in the repo; `FREELLMAPI_URL` defaults to `http://localhost:3001/v1`). `--provider freellmapi` is rejected.
  Models `auto:fast`, `auto:smart`, `auto:<profile>` or an id from `/gateway models`. Modes `--mode plan|auto|manual|edits` (`--yes` = auto);
  `manual` blocks under ctl (exit 3), so unattended runs use `auto` or `edits`. `--failsafe` = no tools, `--verbose` shows reasoning.
- Drive: `ollama-repl-ctl list`; `ollama-repl-ctl -s je1 send '<prompt|/command>'` (exit 0 done, 3 waiting for the human, 124 timeout `-t`,
  1 error); `watch`, `--json`. Without a socket: `printf 'prompt\n/usage\n' | ollama-repl --provider freellm`.
- Bulk: one fresh conversation per item; `/each <shell cmd> :: <task with {}>`; check every result with `/diff`, `/undo` restores; `/clear` wipes
  context, `/reset` keeps system prompt and scan; state in `<model>.json` in the cwd. Cost: `/last`, `/requests`, `/usage`, `/gateway ...`.
- Whether this use is within Anthropic's terms was asked and not answered with a citation: the user checks the current terms if it matters.

### Termux stack, cross build from this host (verified 2026-11-26)
- `make termux_defconfig && make stack STACKFLAGS="--build"` (`cfg-termux`: NDK r27c clang, `~/sysroots/termux/usr`) builds modules, ffi, lws, opencv, sound
  and debugger; every `.so` is aarch64 with RUNPATH `/data/data/com.termux/files/usr/lib`. `make termux_defconfig` overwrites `.config`: keep a copy.
- Remove `build/termux` of a project before a rerun unless `c-utils/cfg.sh` has the 2026-11-26 patch: `cfg()` used to pass `-DCMAKE_C_COMPILER=gcc` next to the
  toolchain file, so a second configure of an existing dir rebuilt the cache with host gcc.
- Traps that cost runs: (1) nested ExternalProject/sub-builds get the toolchain file but not `ANDROID_ABI`/`ANDROID_PLATFORM`, so they build armeabi-v7a at API 21
  (`libquickjs.so` 32-bit ARM, `getifaddrs` undeclared): forward the `ANDROID_*` cache variables (`toolchain_cache_args()`); (2) the cross build needs a HOST `qjsc`
  (`quickjs-host-build`); (3) two ExternalProjects configuring one source dir race (libserialport `config.h`, libressl download dir); (4) pkg-config output
  `-idirafter <dir>` is parsed by cmake as an include dir called `-idirafter`: leave the sysroot include dir out and put `-idirafter` in CMAKE_C/CXX_FLAGS;
  (5) `pkg_check_modules` `_LIBRARIES` are bare names, use `_LINK_LIBRARIES` (full paths) so no sysroot-wide `-L` shadows a newer staged OpenCV; (6) a prefix outside the
  sysroot (the OpenCV stage) is invisible to `find_package` unless it is in `CMAKE_FIND_ROOT_PATH` (`DRIVER_FIND_ROOT`); (7) a stray in-source configure of the vendored
  libwebsockets (`lws_config.h` with `LWS_WITH_ROUTING`) shadowed the build dir's config: undefined `_lws_route_*` at link time.

## Termux clang and aligned_alloc (2026-11-26)

Termux's clang defaults to `aarch64-unknown-linux-android24` (`__ANDROID_API__` 24) although the phone runs SDK 35, so APIs introduced later are
not declared: `aligned_alloc` (API 28) broke `bmalloc/SystemHeap.cpp`. `-D__ANDROID_API__=28` does not help (the macro comes from the target);
`--target=aarch64-unknown-linux-android28` does (syntax check of SystemHeap.cpp clean). `build-jsc.sh` passes it on Android.

## JSC link on Termux (2026-11-26)

Linking libJavaScriptCore.so on the phone failed with undefined `__android_log_write/print`, `WTF::logLevelString()` and
`WTF::HighPriorityThreads::*`. Termux's CMake reports `CMAKE_SYSTEM_NAME=Android`, so `PlatformJSCOnly.cmake` takes its generic branch
(no `linux/HighPriorityThreads.cpp`), `unix/LoggingUnix.cpp` is empty under `OS(ANDROID)` and nothing lists `android/LoggingAndroid.cpp`
or `log`. Flags cannot add sources, so `patches/PatchWebKitAndroid.cmake` (one block in `PlatformJSCOnly.cmake`, idempotent, no git; the unix MemoryPressureHandler is not usable on Android, so only the three missing pieces are added) is applied by
`build-jsc.sh` when `uname -o` is Android. Untested on the phone yet: rerun `make stack` there (the patch file must be in the phone checkout).

Verified on the phone 2026-11-26: with the patch (adds `android/LoggingAndroid.cpp`, `linux/HighPriorityThreads.cpp`,
`linux/CurrentProcessMemoryStatus.cpp`, the `linux/` public headers `jsc.cpp` includes, and `-llog`) `build-jsc.sh` links
`libJavaScriptCore.so` and `jsc` prints `JavaScriptCore ok 2`; `jsc` needs `$PREFIX/lib` on `LD_LIBRARY_PATH` (libicu).
Traps: the phone's `WebKit/.git` has no valid HEAD (do not `git checkout` files there; it deleted
`PlatformJSCOnly.cmake`), and CMake does not track an include file that was missing at configure time: after restoring it
run `cmake .` in `build/jsc`. `make stack` skips engines unless `--engines`; run `build-jsc.sh` first.

## quickjs-ng vs the vanilla QuickJS the qjs-* stack targets (2026-11-28)
Clone `~/Sources/quickjs-ng` (v0.18.0-50, 8e7b152), built with the vanilla `cfg.sh` (`source ~/Sources/quickjs/cfg.sh; TYPE=Release cfg`,
then `cmake --build build/x86_64-linux-gnu -j8`; cfg leaves an untracked `.log` in the clone): `qjs`, `qjsc`, `libqjs.so.0.18.0` (not
`libquickjs`), `libqjs-libc.a` (std/os), `api-test`, `run-test262`. Headers in the source dir: `quickjs.h`, `quickjs-libc.h`, `cutils.h`.
Compared `quickjs.h`/`quickjs-libc.h` by symbol and by normalised prototype against `~/Sources/quickjs` (the user's fork, with debugger):
- Symbols the whole stack uses that ng lacks: only `JS_GetPropertyInternal` (qjs-lws, qjs-modules), `JS_SetPropertyInternal`,
  `JS_GetModuleStatus`, `JS_IsModuleAsync` (qjs-modules). The other nine projects use nothing else missing.
- Signature changes that break compiles (every call site): `JS_NewClassID(rt, &id)` (extra runtime arg; ng) ; `JS_NewArrayBuffer(ctx, buf, len,
  max_len, realloc_func, opaque, shared)` and `JSReallocArrayBufferDataFunc` instead of a free func; `JS_IsArray(val)` and `JS_IsError(val)` lose
  `ctx`; `JSInterruptHandler(JSContext*, opaque)` takes a context, not a runtime; `JS_SetOpaque` returns int; `JS_LoadModule` has an `attributes`
  argument; `JS_WriteObject2(..., JSSABTab*)`; `js_std_loop` returns int; `JS_BOOL`/`BOOL` become `bool` (ng `cutils.h` has no `typedef int BOOL`).
  Compatible: `JS_NewCModule`, `JS_ToCStringLen2`, `JS_GetTypedArrayBuffer`, `JS_NewTypedArray`, `JS_Eval`, `JS_ReadObject`, `JS_WriteObject`,
  `JS_Call`, class/exotic structs (same hooks), `JS_SetModuleLoaderFunc` (+ `JSModuleNormalizeFunc2`, ng only), `JS_PROP_INT32_DEF` and the rest.
- ng only (usable later): `JS_NewCFunction3`, `JS_NewCClosure`, `JS_NewUint8Array*`, `JS_IsPromise/IsMap/IsSet/IsDate/IsProxy...`, `JS_GetLength/SetLength`,
  `JS_AddIntrinsicBigInt/DOMException/AToB`, `JS_AddPerformance`, `JS_SetPromiseHook`, `JS_FreeValues`, `JS_GetVersion`, `QJS_VERSION_*`, `js_calloc`.
- Missing in ng because vanilla-fork specific: the debugger patch (`quickjs-debugger.h`, `-d`), `JS_SetStripInfo`, `JS_PrintValue*`, `js_realloc2`.
Probed 2026-11-28 (ng 0.18.0 `qjs`; vanilla fork = `~/Sources/quickjs/build/cosmopolitan/qjs`, same engine source):
- Native modules: ng's `js_module_loader` (`quickjs-libc.c:~960`) loads a `*.so` import with `dlopen`, but a bare name gets `./` prepended, so it is
  never searched in system paths; there is no `QUICKJS_MODULE_PATH` and no module-path search (the fork has `quickjs-find-module.c` for that, a
  standalone file that only uses public API, so it is portable). ng imports: JS, `.so`/`.dll`, JSON, text and bytes via import attributes.
- Debugging: none. `debugger;` is parsed and skipped (`quickjs.c:30544`), no `quickjs-debugger.*`, no breakpoints or stepping; only `-T` allocation trace,
  `-d` memory dump, `-D` dump flags, `Error.stack`. The fork's qjs-debugger needs the C patch in its `quickjs.c`; it is not in ng.
- Built-ins ng adds over the fork: `Iterator.zip`, `Array.fromAsync`, `DisposableStack`/`AsyncDisposableStack`/`SuppressedError`, `atob`/`btoa`,
  `queueMicrotask`, `navigator`, `os.sleepAsync`, `os.Worker`, `std.urlGet`, `qjs -c` standalone executables, WASI reactor. Both lack `structuredClone`,
  `TextEncoder`/`TextDecoder`, `Temporal`, `Intl`, `fetch`, `setTimeout` as a global (ng: only `os.setTimeout`).
- qjs-modules code that touches engine internals: `src/pointer.c` (`JS_GetPropertyInternal`/`JS_SetPropertyInternal` with a receiver) and `src/qjsm.c:2780`
  (`JS_GetModuleStatus`, `JS_IsModuleAsync`); no other qjs-modules file uses a missing symbol.
First port result, reported by the rsenn session 2026-11-28 (qjs-ffi on ng, `BUILD_QUICKJS=ON -DQUICKJS_SOURCES_ROOT=~/Sources/quickjs-ng`, links `libqjs.so`):
builds and loads on ng and vanilla, `test-c-function` 36 ok and `test-dlopen-symbols` 15 ok on both. Compat header `cmake/quickjs-compat.h`
(canonical in the quickjs-native-bindings skill), detection in `FindQuickJS`/`BuildQuickJS` (`QUICKJS_NG`, `QUICKJS_ENGINE`, `QUICKJS_VERSION`).
- Errors seen at first build: `JS_NewClassID` (4 sites), `JS_IsArray` (3), `JS_NewArrayBuffer` (3), `JS_IsBigInt` (8; also lost its `ctx` in ng, not in
  the list above, now a macro), `BOOL`/`TRUE`/`FALSE` undeclared. A prototype diff of both headers found nothing else. No guard, link-name or missing-symbol
  errors in qjs-ffi. The port itself: `#include <quickjs-compat.h>` instead of `<quickjs.h>`, `JS_NewClassID(JS_GetRuntime(ctx), &id)`.
- Not coverable by macros: callback typedefs returning `bool` (exotic methods, module loader still return `int`; recheck with GCC 14), the `JS_SetOpaque`
  int result (ignored), a boxed `JS_NewArrayBuffer` free func cannot grow, `JS_SetInterruptHandler` box leaks one small block per call.
- `cmake --install` of ng ships only `quickjs.h`, `libqjs`, `qjs`, `qjsc`, `lib/cmake/qjs/qjsConfig.cmake`: no `quickjs-libc.h`, `cutils.h`,
  `libqjs-libc.a` or `.pc`, so bindings using `js_std_*` or `DynBuf` build against the source/build tree (`BUILD_QUICKJS`), not an installed ng.
  ng `cutils.h` also lacks `pstrcpy`, `unicode_to_utf8`, `unicode_from_utf8`.
Report 2 (rsenn session 2026-11-28): qjs-nanovg (75 exports on ng) and qjs-glfw (259 exports) build and import on ng and vanilla. Only new errors: `JS_NewClassID`
(3 sites nanovg, ~9 glfw, sed to `JS_NewClassID(JS_GetRuntime(ctx), &id)`) and `unicode_from_utf8` (dropped from ng `cutils.h`, nanovg uses it): the compat header now
carries `unicode_to_utf8`/`unicode_from_utf8` with the fork's semantics and maps `pstrcpy`/`pstrcat`/`strstart` to ng's `js__` names. No warnings left; open list unchanged.
Next in the rsenn queue: imgui, rgfw, opencv, ort, sound, lws, then qjs-modules.
Report 3 (rsenn session 2026-11-28, stopped by the user for a summary). Built on ng and vanilla, `.so` imports on ng: qjs-ffi, nanovg, glfw, imgui, ort, sound
(all 10 modules), lws. qjs-modules: all C compiles and links on ng, but the `qjsc` bytecode step stops it, so `qjsm` and the `lib/*.js` builtins are NOT built or
run on ng, and the vanilla build of modules was not re-checked after the edits. Not done: opencv (untouched), rgfw (unmaintained, reverted).
- CORRECTION to the first comparison above: `JSRefCountHeader` does not exist in ng (the refcount sits in ng's allocator header), so it is not identical to the fork;
  qjs-sound's labsound sweep falls back to "always reachable" on ng. The `JS_TAG_*` values are identical.
- More errors by cause: callback param `BOOL is_handled` of the promise-rejection tracker needs `bool` on ng (`JS_CB_BOOL`, by hand); missing: `unicode_from_utf8`,
  `has_suffix`, `JS_ToInt64Clamp`, `JS_GetPropertyInternal`/`JS_SetPropertyInternal` (pointer.c, lws-spa.c: header helpers, receiver via `Reflect.get`, no rewrite),
  `lre_compile`/`lre_exec`/`lre_hash_key` (libqjs hides libregexp: modules compile ng's `libregexp.c`+`libunicode.c` plus `src/ng-regexp.c`), `js_std_*` (not exported
  by `libqjs`: FindQuickJS appends `libqjs-libc.a` to `QUICKJS_LIBRARY` on ng); ng `cutils.h` is not C++-clean (wrap includes in `#ifndef QUICKJS_NG`), no
  `CONFIG_VERSION`, `JS_IsUncatchableError` takes 1 argument, no `JSMallocState`/`-T` trace allocator (guarded in `qjsm.c`); `qjsc` in ng has no `-v`/`-c`
  (`qjsm.cmake` `QJSC_BYTECODE_OPTIONS`).
- `qjsm.c:2780` (`JS_GetModuleStatus`/`JS_IsModuleAsync`) is guarded by `HAVE_JS_GETMODULESTATUS`/`HAVE_JS_ISMODULEASYNC`; it compiles on ng with the probe off.
- Not coverable by macros: bool-typed callback params, `JS_SetOpaque` int, resizable ArrayBuffer, the trace allocator, the debugger.
- Unverified (needs `qjsm` on ng): the module search path (`quickjs-find-module.c`) and the debugger.
Report 4 (rsenn session 2026-11-28): qjsm builds AND runs on ng; vanilla rebuilt clean afterwards. Changed repos are uncommitted: `~/Sources/quickjs/qjs-modules`,
`rsenn/skills`, and the earlier ported qjs-* projects.
- Fixes needed on ng: `QJSC_BYTECODE_OPTIONS` (ng `qjsc` has no `-v`/`-c`), `-Wl,--allow-multiple-definition` (`js_init_module_bjson` also lives in `libqjs-libc.a`),
  `src/ng-regexp.c` (lre_* hooks), trace allocator guarded, error messages keep the inner exception.
- Root cause of the `requireModule('globals')` stall: ng's `JS_EvalFunction` on a module returns a promise, and `lib/terminal/internal.js` has a top-level
  `await import('misc')`, so terminal_core, util, globals and node all stayed pending. `jsm_builtin_init` (`src/qjsm.c`) discarded that promise. Fix, ng only
  (`#ifdef QUICKJS_NG`): after `JS_EvalFunction` run `JS_ExecutePendingJob` until `JS_PromiseState != PENDING`; `jsm_eval_str` already turns a rejected module
  promise into an exception. Bisect trick: import a file that queues a microtask logging MICRO, then the module, then log BODY: BODY after MICRO = the module
  is async, no BODY = it never settles.
- Module search: nothing in libqjs or `quickjs-libc` searches `QUICKJS_MODULE_PATH` (`quickjs-find-module.c` is a fork file), but `qjsm` has its own search
  (`jsm_search_path`, `src/qjsm.c`, separators `:` and `;`), always compiled. Verified on ng, node layer on and with `-N`: bare `import('nanovg')` through
  `QUICKJS_MODULE_PATH` (plain, `x:dir`, `x;dir`), an absolute `.so` path and `./x.so` all load (75 exports), same as vanilla.
- Debugger: not available on ng. `js_debugger_build_backtrace` is a fork feature, qjsm's probe turns it off, `qjsm-debugger`/`qjs-debugger` are not built in the ng tree.
- Smoke (`timeout 60 systemd-run`, MemoryMax=4G): ng `qjsm -e` prints URL/Blob/TextEncoder/process types. A script importing fs, path, inspect, child_process works on
  both engines up to the first `String(...)`/`.toString()` of `execSync` output, where BOTH throw `TypeError: toPrimitive` (same on vanilla, not an ng issue, not investigated).

## Termux stack: what broke and why (2026-11-29)

`make stack STACKFLAGS="--build"` with the Termux target (`cfg-termux`, quickjs-ng, `~/sysroots/termux`) built nothing past qjs-modules. Each item
below was a separate failure; the causes repeat in other cross builds.
- **An ndk `DRIVER_TOOLCHAIN` replaced `cfg-termux`**: the generic toolchain file has no Termux pkg-config wrapper, `-idirafter`, prefix or rpath, so png/exiv2
  came from the host. `stack.sh` now keeps `cfg-termux`/`cfg-android` and prints a note. `termux_defconfig` sets no toolchain; the `.config` did.
- **`OpenCV_DIR` re-rooted by the NDK toolchain** (`CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY`): qjs-opencv `FindOpenCV.cmake` searches explicit hints with `NO_CMAKE_FIND_ROOT_PATH`.
- **`pkgcfg` (c-utils) ignored `--cflags-only-I/-other`** (the filter tested `libs_mode`; `--libs-only-other` kept `-L`), so `-pthread` landed in cmake's include dirs.
  Fixed in `c-utils/src/toolchain/pkgcfg.c`, installed to `/usr/local/bin` (old one: `pkgcfg.bak-20261129`); the `cfg-termux` wrapper maps the options too (`cfg.sh`).
- **Nested ExternalProject builds do not inherit the command line**: `ANDROID_ABI` (they came out armeabi-v7a, `incompatible with aarch64linux`), `CMAKE_FIND_ROOT_PATH`,
  `CMAKE_PREFIX_PATH`. Forwarded in qjs-sound `BuildStk/BuildLabSound` and qjs-glfw `BuildGLFW`; LabSound's own nested libnyquist needs `patches/labsound-zz-nyquist-android-abi.patch`.
- **`ApplyPatches.cmake` saw only the first patch**: ExternalProject writes `PATCH_COMMAND` unquoted into the makefile, so a `;` list is split by the shell (now `|`-separated).
  Overlapping patches cannot each be reverse-checked: everything up to the last cleanly reversible patch counts as applied.
- **bionic has no `pthread_cancel`, `pthread_testcancel`, `pthread_attr_setinheritsched`, no libpthread**: `patches/stk-android-pthread.patch`; `pthread` dropped from link lists on Android.
- **Bare `-l` names do not find the sysroot's libs** (`pulse`, `samplerate`, `asound`): `find_library` full paths. JACK is off for STK on Android (`-ljack` from its pkg-config cannot be linked).
- **A sed script with `;` inside an ExternalProject command is split into arguments** (qjs-glfw `BuildGLFW.cmake`): use one `-e` per expression.
- **GLFW's CMake keys the Linux joystick sources on `CMAKE_SYSTEM_NAME STREQUAL "Linux"`**: patched to include `Android` (sed in the source-prep step).
- **No `GL/gl.h` in the Termux sysroot** (only glew.h/glu.h; the phone mount was down): decided to use GLES. qjs-glfw defines `GLFW_INCLUDE_ES3` on `__ANDROID__`; qjs-nanovg has
  `-DNANOVG_GL_API=GL3|GLES3|GLES2` (default GLES3 on Android) and exports `CreateGLES3/DeleteGLES3/CreateImageFromHandleGLES3/ImageHandleGLES3` (or the `GLES2` set) instead of the GL3 ones.
- **Not verified**: running any of it on the phone. `nanovg.so` has `NEEDED libGLESv3.so` and `libEGL.so.1` (the NDK stub and the sysroot's); whether Termux's mesa
  provides those names (or the Android system ones win) needs a device test.
- A poisoned cmake cache survives the fix: after a pkg-config bug delete the `*_PC_*` entries (or the build dir) of the project.

## Android app through NDK: the proof of concept (2026-11-29)

`android-app/` (README there) packs the stack into an APK without Gradle: `aapt2 link` the manifest and assets, `zip -0` the `lib/arm64-v8a/*.so`,
`zipalign -p`, `apksigner` with a debug key. SDK facts of this machine: build-tools 36.1.0, platforms android-30/36, JDK 21 at `/usr/lib/jvm/java-21-openjdk-amd64`
(`apksigner` runs the `java` of the PATH, and the first one here is MPLAB's Java 8, which cannot read the Java 21 keystore: `build-apk.sh` puts `JAVA_HOME/bin` first).
- The app target uses the **plain NDK toolchain** (`DRIVER_TOOLCHAIN=ndk-r27c-arm64-v8a`, no `cfg-termux`, no Termux sysroot): nanovg then links the NDK's
  `libEGL.so`/`libGLESv3.so` (Android system libraries). The Termux build links the sysroot's glvnd names (`libEGL.so.1`), which a plain app does not have.
- `stack.sh` passes `build-apk.sh` the build directories of this run only; the record in `build/stack/` also holds other targets' directories.
- Native modules are found by `dlopen("lib<name>.so")`: Android extracts only `lib*.so`, so `build-apk.sh` renames `nanovg.so` to `libnanovg.so` (the SONAME stays `nanovg.so`, which `dlopen` by file name does not mind).
- One runtime for the process life: a second `JS_NewContext`/runtime in the same process would register the modules' classes again (`JS_NewClass` on an existing class id fails), so
  live pushes are evaluated as new modules in the running context.
- Not verified: running it (no device, no emulator images under `/opt/Android/Sdk`).

### canvas2d on Android (2026-11-29)
`qjs-nanovg/lib/canvas2d.js` was tied to the `glfw`, `os` and `dom` modules. It now takes `globalThis.CANVAS2D_PLATFORM = { os, glfw, dom }` when a host sets it (desktop default
unchanged, via top-level `await import`) and creates its context with `nvg.CreateGL3 ?? nvg.CreateGLES3`. `android-app/assets/canvas2d-android.js` supplies the platform: the host (app.c) owns
window, GL context, clear and swap, so the shim's own loop (`os.setTimeout(tick, 16)`) is driven by the per-frame callback; timers of up to 20 ms fire on the next frame (a tick skipped by timing jitter
would swap a cleared frame). The desktop default path (real glfw window) was not run: it is the same file, only parsed and imported with the platform given. `android-app/test/run.sh` runs the whole thing on the host with mocks.

### qjs-lws on the NDK toolchain (2026-11-29)
`stack.log` showed `EVP_MD_CTX_destroy` undeclared in libwebsockets: `cmake/BuildOpenSSL.cmake` ran `Configure` with `CC=<ndk clang>` only, so OpenSSL 4.1.0 was built for x86_64
("libssl.a ... is incompatible with aarch64linux" in `CMakeConfigureLog.yaml`), lws' `LWS_HAVE_EVP_MD_CTX_free` link check failed and `private-lib-tls.h` defined `EVP_MD_CTX_free` as `EVP_MD_CTX_destroy`, which OpenSSL 4 defines back as `..._free`.
Fix: `Configure android-arm64 -D__ANDROID_API__=24` with `ANDROID_NDK_ROOT` and the NDK `bin` first on PATH. Stale build dirs must be wiped (`deps-libwebsockets`, `libwebsockets`, the openssl stamps). `lws.so` links as aarch64.

### APK dependency names (2026-11-29)
Android extracts only `lib*.so`, but the CMake modules link each other by plain SONAME (`location.so`, `pointer.so`, `syscallerror.so`), and every qjs-* project builds its own engine (`libqjs.so` for nanovg/ort, `libquickjs.so` for qjs-modules).
`build-apk.sh` therefore renames SONAME/NEEDED to `libX.so` with `patchelf` and points every engine NEEDED at the one packed engine: two engine copies in a process would have separate class ids and atoms.
The ONNX Runtime (`ORT_LIBRARY` of the ort build, 35 MB) is packed too, which is why the APK grows to 64 MB. Not run on a device.

## qjs-modules build with quickjs-ng installed in /usr/local (2026-11-29)
`/usr/local/bin/qjsc` + `libqjs.so.0.18.0` are quickjs-ng (installed 2026-11-28) while `.config` says `QUICKJS_ENGINE=vanilla`: the ng `qjsc`
has no `-v`/`-c`, so every `lib/*.js` step of qjs-modules fails (Error 1). Fix without touching /usr/local: `cmake -DQJSC=~/Sources/quickjs/build/x86_64-linux-gnu/qjsc
build/x86_64-linux-gnu` in qjs-modules (vanilla qjsc, 2026-06-04), then rebuild: `qjsm` links with 61 JS modules. Also: `/usr/local/lib` was missing from
the ld cache (`sudo ldconfig`), which showed up as `libqjs.so.0: cannot open shared object file`.

## V8 as a QuickJS engine: qjs-v8 (2026-11-29)
`qjs-api-wrap/v8-qjs-wrap.cpp` (about 2000 lines) is the QuickJS C API on V8 15.9 and `v8.mk` builds `libqjs-v8.so` (monolith
linked in, 62 MB stripped, 80 MB not), the runner `qjs-v8` (`qjs-sm.c` unchanged) and `v8-qjs-test` (`sm-qjs-test.c` with
`-DJS_SM_ModuleExports=JS_V8_ModuleExports`). Verified: `make -f qjs-api-wrap/v8.mk test` 93 checks, 0 failures; `qjs-v8` runs a module
with std, os, `os.setTimeout`, top-level await, dynamic import and `Intl.NumberFormat('de-DE')`; point.c, aubio, samplerate, list and
opencv load as `.so` (opencv: `new cv.Mat(4, 4, cv.CV_8UC1, [7])`, 1348 exports). Modules built for QuickJS NEED `libquickjs.so.1.4`: copy
the library to that name, `patchelf --set-soname libquickjs.so.1.4` it, `patchelf --replace-needed libqjs-v8.so libquickjs.so.1.4` the
runner, and put the directory on LD_LIBRARY_PATH.
- Design: one isolate per process, `ENTER(ctx)` opens isolate, handle and context scope in every entry point (a call without it, here
  `JS_RunGC`, crashes inside the collector). A Box holds a `v8::Global`; after `Isolate::Dispose` a Box is leaked, not released.
- A class object is an `ObjectTemplate` instance with one internal field holding `ObjData{id, opaque}`; a weak `Global` (kParameter) runs
  the class finalizer in the second pass callback. Exotic classes are named plus indexed interceptors with `kNonMasking` (the hooks only see
  what the object and its prototypes lack, the QuickJS order).
- Jobs: `MicrotasksPolicy::kExplicit`, `JS_ExecutePendingJob` drains with `PerformMicrotaskCheckpoint` and returns 0, `JS_IsJobPending` is 0.
- V8 15.9 API changes met: `FunctionCallbackInfo::DataV2`, `External::New/Value` take a tag, no `Holder()` on function callbacks, property
  callbacks have `Holder()` only (no receiver), `Isolate::EnqueueMicrotask(cb, data)` is deprecated but works, `Context::GetIsolate` is gone.
- ICU: the build reads `icudtl.dat` from a file, found next to the library (`dladdr`), override with QJS_V8_ICU. The installer copies it.
- `import.meta.url` of the main script is undefined with `qjs-sm.c` on both engines (it never calls `js_module_set_import_meta` for the main module).

## JavaScriptCore as a QuickJS engine: qjs-jsc (2026-11-29)
`qjs-api-wrap/jsc-qjs-wrap.cpp` is the QuickJS C API on the public JSC C API (JSValueRef protected in a Box, the layout of the SM and V8
wrappers); `jsc-qjs-glue.cpp` is the only file that sees WebKit internals. `jsc.mk` builds `libqjs-jsc.so`, `qjs-jsc` and
`jsc-qjs-test` (`-DJS_SM_ModuleExports=JS_JSC_ModuleExports`); `make -f jsc.mk test`: 93 checks, 0 failures. Same `libquickjs.so.1.4`
soname trick as V8 for prebuilt modules (deep, list, bjson, opencv verified).
- ES modules: the C API has none. The glue subclasses `JSGlobalObject` with a `GlobalObjectMethodTable` (copy of `JSAPIGlobalObject`'s table,
  with `moduleLoaderImportModule/Resolve/Fetch/CreateImportMetaProperties` set) and calls `JSC::loadAndEvaluateModule`/`importModule`/
  `checkModuleSyntax`, exported by libJavaScriptCore.so. It compiles with the flags of jsc.cpp from `build/jsc/compile_commands.json`
  (`-I`/`-D` only, no hmap) and needs `WebKit/` plus the build's PrivateHeaders. Module names travel as the url `qjs:<name>`.
  A QuickJS C module becomes a generated source module that re-exports an object its init filled (`globalThis.__qjs_jsc_cmod(id)`).
- Traps: `JSC::Heap::shutDown` aborts in `~VM` (so the process never tears the VM down: `_exit` in the probe, `g_alive=false` in
  `JS_FreeRuntime`); `JSGarbageCollect` is asynchronous (finalizers need `vm.heap.collectNow(Sync, Full)` + `sweepSynchronously()`,
  `qg_gc`); `JSObjectSetProperty` of `name`/`length` on a callback object silently fails (inherited read-only from Function.prototype,
  use `Reflect.defineProperty`); a JSClass with `hasProperty` set only consults `getProperty` when `hasProperty` is true, so the
  wrapper sets it only for classes with `has_property` or `get_own_property`; the typed array enum order is Int8, Int16, Int32,
  Uint8, Uint8Clamped, Uint16, Uint32, Float32, Float64, ArrayBuffer, None, BigInt64, BigUint64.
- A C function is a callback object (JSClass `QJSFunction`, private `FnRec`) with `Function.prototype` as prototype; a constructor is a
  prelude JS function that passes `new.target` to it (`class P3 extends Point` works). Jobs are queued as `Promise.resolve().then`,
  JSC drains them when the outermost API call returns, so `JS_ExecutePendingJob` is a no-op.
- The installed runner (`install-engine.sh jsc`) carries `libJavaScriptCore.so.1` and sets the wrapper's rpath to `$ORIGIN`; ICU 74
  comes from the system.

- Old Debian sysroot (`/opt/debian-bullseye`, `clang-debian-bullseye`), 2026-11-29: (1) lld follows an absolute symlink such as `libpthread.so`
  on the HOST, so `find_package(Threads)` failed until `tools/sysroot/relink.sh` made the links relative (needs `chown` of the tree first).
  (2) A cmake cache filled before the relink keeps `libz.a` (non-PIC, `z_errmsg` relocation error in `mysql.so`): `cmake -U _zlib_library -U 'ZLIB_*' .`
  or delete the build directory. (3) A sysroot without `libcap-dev` needs the built libcap's include dir on qjs-lws' include path (fixed in
  `qjs-lws/cmake/BuildLibwebsockets.cmake`: `include_directories` for the qjs-lws sources, `-idirafter` in the lws external build, whose own include_directories never reached its websockets target).
- qjs-sound vendored libs, 2026-11-29: a host with portmidi/rubberband/soundtouch `-dev` packages hid wrong include dirs of the vendored copies
  (`porttime.h`, `<rubberband/rubberband-c.h>`, `<soundtouch/SoundTouch.h>`); fixed in `qjs-sound/cmake/deps/Build{PortMIDI,RubberBand,SoundTouch}.cmake`.
  All ten modules link on `clang-debian-bullseye`. Expect the same class of bug in any vendored dep that was only ever tested against system headers.
- qjs-nanovg on `clang-debian-bullseye`, 2026-11-29: `find_library(... CMAKE_FIND_ROOT_PATH_BOTH)` took the host's libGLEW.so and `/usr/include`
  into a sysroot build; with a sysroot only the sysroot is searched and GLEW is built from source. The sysroot has no `libglu1-mesa-dev`, so
  `GLEW_NO_GLU` is defined (NanoVG does not use GLU). A plain variable left empty by an earlier branch also stops a later `find_library()`: `unset()` it.
- qjs-glfw on `clang-debian-bullseye`, 2026-11-29: GLFW 3.4 builds its Wayland backend by default and stops at configure when the sysroot has no
  wayland-client/cursor/egl and xkbcommon `-dev` packages; `qjs-glfw/cmake/BuildGLFW.cmake` now checks them through the toolchain's pkg-config and passes
  `-DGLFW_BUILD_WAYLAND=OFF` when they are missing (X11 only). `apt install libwayland-dev libxkbcommon-dev` in the sysroot would bring it back.
- Runners vs bullseye-built modules, 2026-11-29: qjs-sm, qjs-v8 and qjs-jsc load the stack's modules with identical results (sqlite, opencv with
  1346 exports, sndfile, samplerate, stk, nanovg, glfw, archive, magic, ffi, lws). Three things were needed: (1) `install-engine.sh` installs the wrapper
  library as `libquickjs.so.1.4` (the name the modules NEED) and remaps the runner; (2) the V8 and JSC runners link with `-Wl,--export-dynamic`, since
  `lws.so` resolves `js_std_loop` (quickjs-libc, linked into the runner) at dlopen, which only SpiderMonkey's wrapper library exports (`nm -D`); (3)
  `tools/kconfig/bundle-libs.sh` (run by `stack.sh --install` for `clang-*` toolchains): `ffi.so` NEEDs `libffi.so.7` and `lws.so` NEEDs `libssl.so.1.1`/
  `libcrypto.so.1.1`, none on a glibc 2.39 host, and `lws.so`'s RUNPATH into `/opt/debian-bullseye` made the loader take the sysroot's old
  `libdl.so.2`/`libpthread.so.0` (`undefined symbol: _dl_catch_error, GLIBC_PRIVATE`). It copies only what `ldconfig -p` lacks next to the modules and sets
  RUNPATH `$ORIGIN` (plus RUNPATH entries outside the sysroot, e.g. an OpenCV stage). Of 34 installed modules only `ffi.so` and `lws.so` change.
- Runner defaults and `import()`, 2026-11-29: (1) `quickjs-find-module.c` builds its default search path from `QUICKJS_PREFIX` and `HOST_SYSTEM_NAME`;
  the `.mk` files defined only the prefix, so a runner without `QUICKJS_MODULE_PATH` looked in `/usr/local/lib/quickjs` only and an import of a native module
  failed with an unhelpful `undefined` / `Error: error` (V8, JSC) or a segfault at exit (SM). They now pass `-DHOST_SYSTEM_NAME="$(cc -dumpmachine)"`.
  (2) SpiderMonkey calls the load hook for `import()` with a Promise as payload; the hook has to run `JS::LoadRequestedModules` on the target before
  `FinishLoadingImportedModule`, else the record stays `New` (`InternalError: module record has unexpected status: New`, labsound in `qjs-sound/examples/fx-test.js`).
  The engine's shell does the same in `js/src/shell/ModuleLoader.cpp` (`doDynamicImport`). Test: `tests/runners/run.sh` (the installed runners). `qjs-sm` exit
  with `std.exit` still crashes, see `BUGS`.

- 2026-11-30: libcamera for the Pi stack (`build/clang-pi`): meson runs the compiler directly, so the cross file must repeat
  the clang `--target`/`--gcc-install-dir`/`-fuse-ld` (CMake adds them itself); `pkg_config_path` only extends the host's
  dirs (host `yaml-0.1.pc` was found), use `[properties] pkg_config_libdir` + `sys_root`. The Pi sysroot has no libyaml-dev,
  meson falls back to the libyaml wrap (needs network). meson does not reconfigure when the cross file changes: delete
  `deps/libcamera-build`. The toolchain's `clang-pi-pkg-config` wrapper pins PKG_CONFIG_LIBDIR to the sysroot, so
  a libcamera outside the sysroot needs the plain `pkg-config`.

- 2026-11-30: `make stack` for the Pi bundle (`.config-bundle-pi`) builds all projects through qjs-debugger (rc 0). qjs-sound
  needs `BUILD_RUBBERBAND=ON`: the sysroot's rubberband is API 2.6 and quickjs-rubberband.c uses 3.x calls. The vendored
  copy is a static -fPIC archive, nothing to bundle. check-config cannot see BUILD_<lib> (built as BUILD_${upper} in
  qjs-sound cmake/Deps.cmake): listed in tools/kconfig/check-options.ignore.

- 2026-11-30: Pi package with the SpiderMonkey runner: `make package CONFIG=$PWD/.config-bundle-pi NAME=js-engines-pi-aarch64
  PACKAGEFLAGS="--root usr/local"` (never `ROOT=` on the make line: it reaches the wrapper makefiles and breaks them; never
  `--install` with this config: it writes into the host /usr/local). `DRIVER_INSTALL_PREFIX=/usr/local` puts the runner under
  usr/local/lib/js-engines/spidermonkey, linked from bin/qjs-sm. Smoke test without a Pi: `QEMU_LD_PREFIX=~/sysroots/pi
  LD_LIBRARY_PATH=<stage>/usr/local/lib/js-engines/spidermonkey qemu-aarch64 <stage>/usr/local/bin/qjs-sm x.js`. bundle-libs
  looks at the host /usr/local, not the stage (it reports "not a x86_64 module" for every Pi module), so it does nothing for a staged build.

## QuickJS C API on Emscripten: qjs-api-wrap/emscripten.mk (2026-12-02)
Request from the qjs-sound session: its quickjs-sndobj.cpp / quickjs-stk.cpp (unmodified, `~/Sources/quickjs/qjs-sound/`, read only) as WASM
that runs in a browser AudioWorklet. Files: `emscripten-qjs-wrap.cpp` (the C API, C++ half), `emscripten-qjs-lib.js` (`--js-library`, the
handle table and every operation that touches a JS value), `emscripten.mk`, tests in `tests/emscripten/`. emsdk: `/mnt/data/opt/emsdk` (emcc 6.0.10).
- **Value layout**: wasm32 makes the fork's quickjs.h use NaN boxing (`JSValue` is a uint64). Scalars unboxed; a string, symbol or object is
  a pointer to `Box { pad, rc, Body{ h, kind, fin_id, fin_opaque } }` (rc at ptr-4, as the inline Dup/Free want), `h` = slot of the JS handle
  table `QJS.H`. Every library function takes `const JSValue *` and writes results through an `out` pointer: an i64 would reach JS as a BigInt.
- **Opaque pointers and classes** live in a JS `WeakMap` (object -> {id, p}); a `FinalizationRegistry` (held value without the target) calls
  `qjs_finalize(id, p)`, which gives the class finalizer a FINAL box (`JS_GetOpaque` of it returns the pointer, as in the napi wrapper).
  Checked: 2000 dropped generators, ~all finalized after gc(), the handle table stays flat (`Module.qjsStats()`).
- **No `prototype` on a C constructor**: QuickJS gives `JS_NewCFunction2(JS_CFUNC_constructor)` no own `prototype` until `JS_SetConstructor`, and a
  binding that reads `new_target.prototype` falls back to the class prototype (stk's `StkFrames` never calls JS_SetConstructor). A JS function
  always has one, so `qjs_get` reports the untouched default `prototype` as undefined.
- **Buffers**: a JS ArrayBuffer is not in linear memory. `JS_GetArrayBuffer` copies it into a shadow malloc that is copied back and freed when the
  outermost C call returns. `JS_NewArrayBuffer(ptr, ...)` (C memory handed to JS: stk `buffer`, sndobj `view_array`) makes a real ArrayBuffer that
  mirrors it: copied when created, C -> JS when C returns, JS -> C (only changed bytes, snapshot compare) when JS enters C; `qjs_ext_free` runs the
  free callback when it is collected. Cost: O(bytes of live mirrors) per call into C. A pointer kept past the call that produced it is not seen by JS.
- **Gotchas hit**: (1) Emscripten serializes the `$QJS: {...}` library object literal; a `new Float64Array(1)` in it became `{}`, so doubles lost their low
  32 bits (only exact values like 0.5 survived: a sine came out as 0 and 0.5). Typed arrays are created in `QJS.init()`. (2) `-sENVIRONMENT=web` alone
  still detects the environment; in an AudioWorkletGlobalScope (no window) the build aborts "shell environment detected". Link the worklet build with
  `-sENVIRONMENT=web,shell` and pass `Module.wasmBinary` (no fetch). `-sINCOMING_MODULE_JS_API=...wasmBinary...` is needed for that.
  (3) memory is fixed (`ALLOW_MEMORY_GROWTH=0`, 64 MB): a growth would detach `HEAPU8.buffer`, which JS_GetArrayBuffer returns for the wasm memory.
  (4) quickjs-stk.cpp needs `-DUSE_STK` or the module has no exports; `-D__OS_LINUX__ -D__LITTLE_ENDIAN__` for stk's headers. The Rt*/Inet*/RtMidi*/RtAudio
  classes are the qjs-sound shims' job: until then `emscripten.mk stk` links with `--unresolved-symbols=ignore-all` and calling them aborts.
- **C++ exceptions**: quickjs-stk.cpp catches `stk::StkError`; without `-fwasm-exceptions` (binding TUs, shim, link; `EXFLAGS` in emscripten.mk) a throw aborts the
  instance. With it a `new stk.Flute()` error is a catchable RangeError, twice in a row; libstk.a built without the flag still works (tests/emscripten/both.mjs).
- **Several modules in one instance**: `QJS_MODULE_LIST='X(sndobj) X(stk)'` (em-sound.js); `qjs_init` runs once (a second `qjsLoad` used to replace the
  FinalizationRegistry and orphan the first module's objects).
- **Mirror cost** (measured, node 23, `s.tick()` of an stk SineWave): 2-3 us per call without a mirror; with one live 44100-frame (176 KB) mirror 340 us (the
  JS -> C word compare plus the C -> JS copy at every call into C), 33 us with `Module.qjsMirrorIn(false)` (JS writes into a mirror then never reach C).
  A mirror disappears when its ArrayBuffer is collected, so short-lived `buffer` views are cheap, a long-lived big one is not.
- **qjs-sound wiring (verified by that session, 2026-12-02)**: `emcmake cmake -B build/wasm -S wasm -DWASM_MODULES=ON` (QJS_API_WRAP_DIR points here) builds
  em-sound.js and em-sound-worklet.js; tests both/stk/sndobj/worklet pass against it (ctest wasm-*). InetWvIn/InetWvOut are unresolved too (their shims stub them);
  `-fwasm-exceptions` is global there, so libstk.a/libsndobj.a carry it. The Chrome AudioWorklet run is still open (their wasm/shims/ come first).
- **Not done**: JS_Eval, BigInt, Promise, exotic classes, ES module loading, `JS_NewCFunctionData` freeing, atoms are never freed, symbol-keyed
  `JS_GetOwnPropertyNames`. The same JS library would serve any other qjs-* binding; add the missing `JS_*` as the link reports them.
- Run: `make -f qjs-api-wrap/emscripten.mk test-all` (point, sndobj, stk, worklet-like scope; every run under `systemd-run` limits).

### Emscripten mirrors: one per C address (2026-12-03)

qjs-sound measured morph-instrument at 0.2-0.4x real time: 1000 mirrors alive after 200 blocks, because `StkFrames.buffer`
makes a new ArrayBuffer over the same frames on every read and each was a mirror until GC. `qjs_new_extbuf` now keeps a
Map address -> live mirror (`QJS.MBY`); the same address and length returns the same ArrayBuffer and frees the new record
at once. Safe because a mirror's free callback holds the C memory alive, so the address cannot be reused while it lives.
Not verified against their example here: my build lacks their RtMidi shims (they rebuild and re-measure).

Second mirror source (2026-12-03): `JS_NewArrayBuffer(p, n, free_fn, NULL)` (js-typedarray.c `js_typedarray_malloc`) hands a fresh
malloc'd block to JS; a new address each call, so the address map never matched. Rule now: `fn == NULL || opaque != NULL`
means C may still write to it (live mirror); otherwise it is a plain copy and `fn` runs on collection. A borrowing buffer
that passes a callback with NULL opaque would not see C's later writes.

### Emscripten flavour: qjs-modules as the C API driver (2026-12-03)

`make -f qjs-api-wrap/emscripten.mk modules` builds `em-modules.js` with nine unmodified qjs-modules plus their `src/*.c`
helpers, cutils.c, libregexp.c, libunicode.c, libutf and `compat/qsort_r.c`; `QM_MODS` / `QM_SRC` choose the set. Traps met:
- a module compiled twice for one name aborts: `quickjs-location.c` is already registered by lexer (`QM_LIB`: linked, not loadable).
- WebAssembly traps on a function pointer called through another signature (`writer_free` in stream-utils.c): link with
  `-sEMULATE_FUNCTION_POINTER_CASTS=1` (`QM_LINK`); BUGS has the entry.
- C may read a value after `JS_FreeValue` when the object is still referenced elsewhere (deep.c); freed boxes now wait on a
  list (`g_dead` in the wasm, `QJS.dead` in the lib) until the outermost C call returns, unless C took a new reference.
- a class with a `call` hook is created as a JS function (`qjs_new_callable`); `JS_CFUNC_iterator_next` builds the
  `{value, done}` object (done 2 = result already made).
- the host runs the microtasks: `JS_ExecutePendingJob` returns 0 and `JS_PromiseState` knows only promises made through
  `JS_NewPromiseCapability`; `JS_Eval` is indirect eval of global code (a CSP can forbid it, modules unsupported).
- `json` and `xml` need their `lib/json` / `lib/xml` C sources; `tree-walker` does not compile (syntax error line 636).
- consequence of "no job queue": C code that waits for a promise by looping on `JS_ExecutePendingJob` (qjs-modules `src/utils.c:2643`,
  `qjsm.c`) returns at once with the promise still pending; such code needs an async path (await from JS) in the browser.
- `JS_NewBigInt64/Uint64` are library functions here, so C never produces the engine-internal short-bigint tag (7); `rd()`
  needs no case for it.

## phalanx `repl.js` on qjs-sm, qjs-v8, qjs-jsc (probed 2026-12-15)

`~/Sources/phalanx/repl.js` is a qjsm program: `std`/`os`, the qjs-modules JS libraries (`terminal/*`, `repl`, `fs`, `util`), the
native modules that qjsm links in statically (`misc`, `textcode`, `sockets`, `path`, ...) and `lws.so`. Verified:

- The runners find the statically linked modules only as `.so` from a shared qjs-modules build:
  `Q=~/Sources/qjs-modules; B=$Q/build/x86_64-linux-gnu; QUICKJS_MODULE_PATH="$B;$Q/lib;/usr/local/lib/x86_64-linux-gnu/quickjs;/usr/local/lib/quickjs" LD_LIBRARY_PATH=$B`.
  `LD_LIBRARY_PATH=$B` is needed because `misc.so` lists `syscallerror.so` as NEEDED by bare name. Without the path every
  `import 'fs'|'util'|'terminal'|'textcode'|'sockets'` fails (the installed `x86_64-linux-gnu/quickjs` dir has no `misc.so`, `textcode.so`, `sockets.so`).
- A native module that calls `js_std_*` needs the runner to export them: qjs-sm lacked `-Wl,--export-dynamic` (fixed, see ChangeLog).
- With that, `repl.js --help` runs on all three runners, and all 139 `lib/*.js` of phalanx import on each (138 plus `wasm-bridge.js`,
  which needs the `TextEncoder` global; qjsm preloads it through `globals`).
- Starting the REPL: `lib/tui/chat-repl.js:286` reads `console.options`, which only qjs-modules' `console.js` global has; qjs-sm.c
  preloads `globals` and `ConsoleSetup()` itself now (`--no-globals` skips it), so the runners start `repl.js` directly.
- With those globals the REPL runs on all three (verified 2026-12-15, pty session, `/help`, a chat request and `/exit` with Ollama):
  `OllamaClient.chat()` and `chatStream()` give the same answers as qjsm. Three wrapper bugs stood in the way, found with gdb:
  1. `JS_DupContext` was a no-op while `JS_FreeContext` destroyed the context: qjs-modules' `jsfunc_free` pairs them
     (`writer_free` after every `misc.ttyWrite(std.out, ...)`), so the live context was freed and the next call crashed
     (`ctx->rt` = 0x100000000). Contexts now count references.
  2. `JS_LoadModule` must return a promise that settles with the module NAMESPACE (quickjs.c `JS_LoadModuleInternal`), not
     the evaluation promise (undefined); qjs-lws `js_module_namespace_sync("os")` got `undefined`, so no
     `os.setReadHandler` was ever set and lws never serviced a socket. A missing or broken module rejects the promise.
  3. JSC runs promise jobs only when the outermost API call returns: `JS_ExecutePendingJob` now calls `VM::drainMicrotasks`
     (`qg_drain` in the glue), which `js_module_namespace_sync` needs.
  Also: SpiderMonkey aborts in its static destructors on any `std.exit()` (a Mutex still in use), so qjs-sm leaves
  through `_exit(status)` from an `on_exit` hook (glibc only, `QJS_SM_FAST_EXIT`).

- phalanx `smoke.sh` passes on all three runners (2026-12-15), after: `process` in the qjs-sm.c preload; `import.meta.url` and `.main` of the main module (qjs-sm.c evaluates it with JS_EVAL_FLAG_COMPILE_ONLY, `js_module_set_import_meta`, `JS_EvalFunction`, as qjs.c does);
  and qjs-modules `quickjs-sockets.c`, whose `js_sockets_init` called `JS_NewClass(rt, js_sockaddr_class_id, ...)` without `JS_NewClassID`: the id stayed 0, which real QuickJS tolerates by accident (qjsm works) and the wrappers treat as "no class", so every SockAddr getter threw "not a SockAddr object" and `--listen` failed. One line added in ~/Sources/qjs-modules (not committed there). A module that registers a class must call JS_NewClassID first.
- 2026-12-16: the runners need no `QUICKJS_MODULE_PATH`/`LD_LIBRARY_PATH` when qjs-modules is installed with `-DQJSM_INSTALL_BUILTIN_NATIVE=ON` (default OFF, so the modules qjsm links statically are not installed as .so otherwise); the .so files find libquickjs.so.1.4 and syscallerror.so through their RUNPATH. Verified with `env -u QUICKJS_MODULE_PATH -u LD_LIBRARY_PATH qjs-{sm,v8,jsc} -e "import('misc')"`.
- 2026-12-16: qjs-sm.c carries the registerHooks machinery (a JS source in install_hooks, normalize and load functions in C): with a hook registered every import goes through JS, resolve hooks give the module key (path or bare name), a load hook that returns source gets it compiled by hook_loader. Modules evaluated by JS_Eval must have distinct names on JSC (two `<preload>` modules shared one registry entry). A requireModule() on V8 must not read JS_PromiseResult of a pending promise (fatal error in v8_Promise_Result). Remaining phalanx test failures per runner: TODO 21.8.
- 2026-12-16: SM and V8 cannot run jobs from inside a job (js::RunJobs and the V8 microtask checkpoint do nothing when nested), unlike QuickJS: code that pumps `while(pending && JS_ExecutePendingJob())` (qjs-lws js_module_namespace_sync, requireModule in qjs-sm.c) inside a promise job saw a never-settling promise. After a module with top-level await the rest of the importing graph runs in a job, so lws requests failed (`dropped`, `closed before established`, a 10 s timeout). JS_LoadModule now settles at once when the evaluation promise is already settled. JSC still goes through a job (TODO 21.9).

## shish.wasm on qjs-sm, qjs-v8 and qjs-jsc (verified 2026-12-17)

- Two ways, both bounded by `tests/wasm/run.sh [RUNNER...]` (`SHISH=` picks the checkout, default `~/Sources/shish`; 15 of 15 ok on the three runners):
  - **WASI preview1** (`build/wasi/shish.wasm`, `build/wasm32-unknown-wasi/shish.wasm`): phalanx's `lib/wasm-bridge.js` over the `wasm` module of
    qjs-modules (`wasm.so`, backend wamr, in `/usr/local/lib/x86_64-linux-gnu/quickjs`). Run `PHALANX_SHISH_WASM=<wasm> tests/run-test.sh tests/test-shish-wasi.js`
    with the runner linked as `qjsm` first on PATH. `build/wasi-tty/shish-web.wasm` imports `wasi_tty` as well and is not covered.
  - **Emscripten** (`build/emscripten`, `emscripten-all`, `emscripten-shutil`): `qjs-sm tests/wasm/emsh.mjs <dir> shish -c 'echo hello'`. The engine's own
    `WebAssembly` runs it (SpiderMonkey, V8 and JSC each have one; wasm.so is not involved). Three traps: the glue takes its node path only when
    `process.versions.node` is set (else it wants `fetch`); V8 and JSC finish an async `WebAssembly.instantiate` only when the host pumps the engine's tasks,
    which the runners do not, so the module is compiled synchronously through `Module.instantiateWasm`; `-sINVOKE_RUN` is off, `Module.callMain(args)` runs it.
    The "keepRuntimeAlive() is set" line of the plain and shutil builds goes to stderr.
- `wc` and other utilities are builtins of `emscripten-all` only; the plain and shutil builds know `echo` and the shell language.
- qjs-sm exit 139 after loading `wasm.so`: at `JS_FreeRuntime` SpiderMonkey finalizes every object in an order of its own, and the Module finalizer
  of wasm.so read its env through a reference whose rooted value was already gone. The wrapper answers NULL from `JS_GetOpaque` while it destroys
  the context, and wasm.so's finalizers skip the backend free when the env is NULL.
- JSC: a module loaded from inside a graph with top-level await (a lazy global read while lws/streams.js evaluates) hangs the main module: the nested
  `drainMicrotasks` runs the continuation of the graph being evaluated. A nested drain cannot be skipped either (`requireModule('globals')` in the
  preload needs it), and `VM::defaultMicrotaskQueue()` is not exported. The preload therefore reads `DOMException` up front; other lazy globals first read
  inside such a graph remain open (TODO.md 22.7).
- phalanx tests still failing on the runners after this (phalanx side): test-exploration (`redeclaration of const probeCells` on SM, V8 and JSC; qjsm accepts it),
  test-lag on JSC (lib/lag.js reads QuickJS stack lines), test-subagent-dir (fails on qjsm too).
- phalanx `smoke.sh` with each runner first on PATH as `qjsm` (2026-12-17): `smoke ok: 159 modules, repl started and ran 8 commands` on qjs-sm, qjs-v8 and
  qjs-jsc at phalanx c6723d7. At the later phalanx HEAD (9d7c85c, `bootRepl` / `bootClient` hoisting in progress) the REPL step fails on all three runners
  (`ReferenceError: availability is not defined` on V8) while qjsm passes: a phalanx refactor bug that QuickJS tolerates, not a runner problem.

## Bun through the N-API adapter and phalanx (verified 2026-12-17)

- `make -f qjs-api-wrap/napi.mk loader && make -C matrix RUNTIMES=bun check`: 51 of 51 prebuilt modules import on Bun 1.4.2 (`wasm.so`, `lws.so`, `misc.so` among them).
  The adapter had been built on 2026-11-18 and lacked about a dozen C API functions that qjs-modules uses now (`undefined symbol: JS_StrictEq` and the
  like, the ChangeLog lists them): after a qjs-modules change that uses a new API function the adapter has to follow, `nm -D <module>.so | grep ' U JS_'`
  against `nm -D build/qjs-api-wrap/qjs-napi.node` shows the gap. Not modules: `libonnxruntime_providers_{tensorrt,cuda,shared}`.
- Bun ignores the object a native constructor returns and has no `new.target`, so a constructor that reads `new_target.prototype` without a fallback to
  the class prototype gets `undefined`: wasm.so's five constructors now fall back (`target_proto` in quickjs-wasm.c), and `JS_GetClassProto` of a class
  without prototype is null, not undefined (`Object.create(undefined)` throws).
- shish.wasm on Bun: Emscripten builds run on Bun's own WebAssembly (`tests/wasm/emsh.mjs`, needs `require` from `node:module`), WASI builds on `node:wasi`
  (Bun 1.4.2 prints a `buf`/`bufLen` dump to stdout before the output) and on wasm.so with phalanx's `lib/wasm-bridge.js` (`matrix/bin/qjs-run bun`).
- (2026-12-17, superseded below) phalanx's own tests did not run on Bun: the os/std shims lacked mkdir, lstat, close, realpath, pipes, exec, and the
  qjs-modules JS libraries were not on Bun's NODE_PATH.

## Bun as a peer runner (2026-12-17)

`matrix/bin/qjs-bun` is Bun's `qjsm` (installed to `/usr/local/bin/qjs-bun` by `make install ONLY=bun`, see below): `qjs-bun script.js [args]`, `qjs-bun -e CODE`; link it as `qjsm` first on PATH and phalanx's own scripts
(`smoke.sh`, `tests/run-test.sh`) run unchanged. No `QUICKJS_MODULE_PATH`, `LD_LIBRARY_PATH` or `NODE_PATH`: everything is done by
`matrix/hooks/bun-plugin.js` (run with `bun --no-install --preload`), after `make -C matrix`.

- **Why a source rewrite.** Bun does not offer bare specifiers to `onResolve`: `os` is Bun's builtin, `std` was shadowed by an npm package left in
  Bun's auto-install cache (`~/.bun/install/cache/std@0.1.40`), and an unknown bare name gets auto-installed from npm (a `lodash` came in through
  `@75lb/deep-merge`). So `--no-install` is on and the plugin's `onLoad` rewrites every bare import of a source as it loads (`qjsRewrite`):
  a QuickJS shim (`std`), a native module (`lws`, `lws.so`, `misc`, ...), a JS library of qjs-modules (`lws/context.js`, `terminal`, `serve`, found on
  `QUICKJS_MODULE_PATH`, default `/usr/local/lib/quickjs`) becomes the file's absolute path. Names Bun has as builtins stay Bun's.
- **Specifier decision: `quickjs:<name>`.** Bare `os`, `util`, `repl`, `assert`, `process` are Node builtins on Bun, so code that means the QuickJS module writes
  `quickjs:os` (and `quickjs:util`, `quickjs:repl`, ...). Bare `os` and `node:os` stay Bun's (`node:os` is Node's os; the shims use it). `quickjs:<name>`
  resolves to the shim (`os`, `std`) or the qjs-modules module `<name>`. Inside the qjs-modules libraries themselves (files under the module path, written
  for QuickJS) the bare `os`, `util`, `assert`, `repl`, `process`, `console`, `path` mean qjs-modules' (`quickOwned` in the plugin); `timers`, `url`, `events`,
  `stream`, `fs` stay Bun's there (their qjs-modules versions sit on QuickJS's os/std; the `timers.js` library calling the shim's `os.setTimeout`, which
  called the global it had replaced, recursed).
- **Handoff chain (who did what).** js-engines asked qjs-modules (`src/qjsm.c`, `jsm_module_normalize_core()`) for the prefix: `quickjs:os`/`quickjs:std`
  first (qjs-modules 4af3962f), then any name (c99b219e), installed in `/usr/local/bin/qjsm`; the wrappers qjs-sm, qjs-v8, qjs-jsc take their normalizer
  from `quickjs-libc`, so js-engines did the same strip in `qjs-api-wrap/qjs-sm.c` (`normalize_quickjs`) and reinstalled them. The phalanx session switched its
  `os` imports (105 of them) to `quickjs:os`, then `repl` and `util` to `quickjs:repl` / `quickjs:util` (`tools/extract-js.js` keeps bare `os`: it runs under bun and
  wants Node's), and fixed what Bun's stricter parser and run found on its side (below). Nobody edited another session's tree. `import.meta.resolve('quickjs:os')` still returns the specifier unchanged on qjsm.
- **os shim** (`matrix/shims/os.mjs`): real fds over `node:fs`; `open close read write seek mkdir remove rename symlink readlink realpath getcwd chdir readdir utimes stat lstat
  kill isatty ttyGetWinSize signal exec waitpid pipe`, the O_/S_/SIG constants. `seek` keeps a position per fd (Node has no lseek). `exec` is `spawn`/`spawnSync` with the
  fds as stdio; a non-blocking exec reports its status through `waitpid`, which polls `/proc/<pid>/stat` for a zombie when asked to block (the exit event cannot
  fire while the thread blocks). `pipe()` is a real `pipe2` from the adapter (a FIFO opened twice was non-blocking, which the shish harness child read as EOF).
  Not provided: `Worker`. **std shim**: `open fdopen popen tmpfile loadFile loadScript getenv setenv in out err Error` (FILE objects with own position, getline, printf, ...); `popen` runs the
  command to completion when opened ('r') or closed ('w').
- **`setReadHandler` / `setWriteHandler`** are implemented for every pollable fd (pipes, tty, sockets, FIFOs), natively: Bun gives a `net.Socket` made from an fd no
  handle to poll (`_handle` is an empty object, no `readStart`; `data` never fires on a FIFO), so the adapter has a watcher thread running `poll(2)`
  (`fdInit`/`fdWatch` in `napi-qjs-wrap.cpp`). One entry per fd with a read|write mask, so a read and a write handler on the same fd share one registration (no EEXIST);
  `setWriteHandler(fd, null)` leaves the read handler alone. Level-triggered as QuickJS: an fd is polled again only after its handler ran. The fd stays the caller's: nothing
  closes it, `os.close` works after the handlers are cleared. A fd found invalid (`POLLNVAL`, closed behind our back) drops its handlers. The `flags` argument is accepted
  and ignored (QuickJS defines none). The watch keeps the event loop alive only while a handler is set. `matrix/tests/os-handlers.mjs` checks all of this.
- **N-API adapter additions.** `JS_LoadModule` (lws's constructor looks up `os` through it and must be settled at once): the plugin preloads the namespaces of `os` and `std`
  (`globalThis.qjsNs`) because a module loaded through a plugin counts as async for `require()`; other names go through `require()` then `import()`. JS **symbols** are values now
  (`napi_symbol` boxed like an object, symbol atoms by identity): `Symbol.iterator` came back `undefined`, so qjs-lws's `to_valuearray` failed and the context constructor
  crashed Bun (`strdup(NULL)` after a pending exception) as soon as `protocols` was set. `matrix/tests/adapter-lws.mjs`.
- **console goes through `std.out.puts`.** qjsm's `console.log` writes through `std.out.puts` (stderr: `std.err.puts`), and phalanx's TUI replaces those to count every row it draws. Bun's own `console.log` bypasses them, so a resumed session's replay reached the terminal but not the TUI's accounting and the next repaint of the live panel overwrote it ("it doesn't read the cached session", 2026-12-17: the session was loaded, the history was drawn and then painted over). `matrix/run-script.mjs` routes `console.log/info/debug` and `warn/error` through the std shim (formatted with `node:util` `format`). Found by diffing the raw terminal streams of qjsm and Bun in tmux (`pipe-pane`).
- **Other Bun glue.** `console.options` (qjsm's inspect options, which `repl.js` reads) and `console.config` come from `matrix/run-script.mjs`; `-e CODE` runs through an
  indirect eval with the rewrite applied.

### phalanx on the five runners (2026-12-17, phalanx working tree after its `quickjs:` switch, `tests/runners/phalanx-matrix.sh`)

Each runner linked as `qjsm` first on PATH, no `QUICKJS_MODULE_PATH` / `LD_LIBRARY_PATH` / `NODE_PATH`, bounded 4 GB / 120 s:

| check | qjsm | qjs-sm | qjs-v8 | qjs-jsc | Bun |
|---|---|---|---|---|---|
| smoke.sh (213 modules, REPL ran 8 commands) | ok | ok | ok | ok | ok |
| test-context-recovery | ok | ok | ok | ok | ok |
| test-fetch-json-cache | ok | ok | ok | ok | ok |
| test-openai-stream | ok | ok | ok | ok | ok |
| test-exploration | ok | ok | ok | ok | ok |
| test-lag | ok | ok | ok | FAIL | ok |
| test-file-refs | ok | ok | ok | ok | ok |
| test-subagent-dir | ok | ok | ok | ok | ok |
| test-shish-wasi (*) | ok | ok | ok | ok | ok |
| test-bounded-task | ok | ok | ok | ok | ok |
| test-shell-ui | ok | ok | ok | ok | ok |
| test-shish-portable | ok | ok | ok | ok | ok |

(*) without `PHALANX_SHISH_WASM` the test skips the real wasm; `tests/wasm/run.sh bun` runs it (7 of 7 ok on Bun: three Emscripten builds, two WASI builds on `node:wasi` and on wasm.so;
with `PHALANX_SHISH_WASM=build/wasi/shish.wasm` the phalanx test passes on Bun too). Only `test-lag` on JSC fails (`lib/lag.js` reads QuickJS stack lines), as before.

- Failures that were phalanx's, found by Bun and fixed by the phalanx session: `test-exploration` declared `probeCells` twice (a SyntaxError in Bun's parser, QuickJS accepted it);
  `lib/gateway/explore-run.js` read an undeclared `availability` (the "REPL step fails with `availability is not defined`" of 2026-12-17 above was this, not the hoisting refactor).
  The earlier "test-bounded-task and test-subagent-dir fail on qjsm" and "exploration fails on sm/v8/jsc" no longer apply at this phalanx tree.
- Bun-specific failures that were ours and are fixed: no `os`/`std` calls (shims), no module resolution (plugin), `JS_LoadModule` unsupported, symbols as keys (`protocols` crashed
  `new LWSContext`), `setReadHandler` on a non-pollable socket handle, `pipe()` non-blocking (shish harness read EOF), `console.options` missing for qjs-modules' `repl`, `std.Error` and `std.loadScript` missing.

### Installing qjs-bun (2026-12-17)

`make install ONLY=bun` (symbols `WRAP_bun`, `INST_bun` in `Config.engines.in`; `make menuconfig` > engines): the `wrap-bun` step is `qjs-api-wrap/bun.mk` (the N-API adapter and the generated ESM shims
through `make -C matrix esm`), `install-bun` is the `bun` case of `tools/kconfig/install-engine.sh`. Layout under `<prefix>/lib/js-engines/bun/`: `bin/qjs-bun`, `hooks/bun-plugin.js`,
`run-script.mjs`, `esm/*.mjs`, `qjs-napi.node`; `<prefix>/bin/qjs-bun` is a relative link to `bin/qjs-bun`. The installed shims name the adapter relative to themselves
(`new URL('../qjs-napi.node', import.meta.url)`), the plugin finds `../esm` before the repository's `build/matrix/esm`, so the tree can be moved (checked with the build adapter hidden).
It needs `bun` on PATH at run time and the qjs-modules libraries/modules installed as for the other runners; no environment variable. phalanx `smoke.sh` passes with `/usr/local/bin/qjs-bun` linked as `qjsm`.
Note: `install-engine.sh` computes `top` without `pwd -P`, so it can differ from the path the Makefiles baked into generated files (`/home/roman/Sources/js-engines` vs `/mnt/data/Projects/js-engines`): match patterns, not the literal path.

### shish's wasi-tty build on every runtime (2026-12-17/18)

`build/wasi-tty/shish-web.wasm` imports `wasi_tty` (`interrupted`, `tcgetattr`, `tcsetattr`) besides preview1, so `node:wasi`, Bun's WASI and wasm.so's `WASI` object refuse it
(`No WASI namespace found`). shish's own JS host `web/wasi-host.js` (in-memory VFS, a line discipline written in JS, `wasi_tty`) runs it on all seven runtimes (`tests/wasm/tty.mjs`, scripted keys; in `tests/wasm/run.sh`).
Interactive on a terminal: `<runner> tests/wasm/shish-tty.mjs [-c CMD]` (qjsm, qjs-sm, qjs-v8, qjs-jsc, qjs-bun, node; checked in tmux: echo, `$((6*7))`, Ctrl-C ending `sleep 30`, Ctrl-D, terminal restored). Facts:
- The guest runs on the main thread and blocks, so there is no event loop to wait on: stdin is read non-blocking (`misc.fcntl` O_NONBLOCK) and polled every 5 ms in the host's `input.read/ready/sleep`; the real terminal is raw with
  ISIG off (`misc.ttySetRaw(0, false, true)`: `os.ttySetRaw` keeps ISIG, so ^C killed the runner and its tmux pane); a Ctrl-C while the guest computes is found by `input.flag.peek()` (its `interrupted()` import) looking at the keys waiting
  on stdin; a changed window size is sent as the `ESC [ 8 ; rows ; cols t` report the host's line discipline reads.
- JSC and V8: `WebAssembly.compile` and `instantiate` run on the engine's task queue, which the runners do not pump (JSC: neither promise ever settles, V8: only `instantiate(module)` does): qjs-sm.c (`QJS_SYNC_WASM`, set in jsc.mk and v8.mk) replaces both by
  promises over the synchronous constructors. SpiderMonkey needs nothing.
- JSC: `JSObjectGetArrayBufferBytesPtr` gives no pointer for the buffer of a `WebAssembly.Memory`, so `TextDecoder.decode(new Uint8Array(memory.buffer))` threw `not an ArrayBuffer`: `JS_GetArrayBuffer` falls back to a typed array over it (`jsc-qjs-wrap.cpp`).
- The earlier doc `shish/doc/wasm-runtimes.md` (2026-12-10) says wasm3 is qjsm's default and fails with `unknown memory`: the installed wasm.so is WAMR 2.4.3 (`import('wasm').backend`).


## Exotic classes on N-API: a Proxy can carry them (probed 2026-12-24)

Node-API has no property interceptors. Probed with a small addon on Node 23.11.1, Bun 1.4.2 and Deno: a `Proxy` can
serve computed and virtual properties; `napi_unwrap` of the proxy does not see what was `napi_wrap`ped on its target,
but `napi_wrap` on the proxy itself works on all three. Implemented the same day;
`make -f qjs-api-wrap/napi.mk loader exotic && tests/adapter/run.sh` compares a module with exotic classes on qjsm,
Node, Bun and Deno. QuickJS throws on `Object.freeze` of such an instance too.

## txiki.js and other QuickJS-based runtimes (2026-12-27)
txiki.js 84ab142 (`~/Sources/txiki.js`, engine quickjs-ng 0.17.0 in `deps/quickjs`):
- Stock: no native modules. `tjs` exports 0 `JS_*` symbols (measured, `nm -D`); by reading `src/modules.c`, every
  non-`tjs:`, non-http import is read as a file (a stock `.so` import was not run). `tjs:ffi` calls C functions only.
- `patches/txiki-native-modules.patch` (a `.so` branch for local files with `uv_dlopen`, `ENABLE_EXPORTS` on `tjs-cli`,
  `BUILDING_QJS_SHARED` on `qjs` (without it `JS_EXTERN` is empty and the symbols stay hidden). 250 `JS_*` exported.
- Build: `git submodule update --init` plus `git -C deps/mbedtls submodule update --init --recursive` (else configure
  fails on `mbedtls_framework`); `cmake -S . -B build && cmake --build build --target tjs-cli -j6`.
- A module is built with `-DJS_SHARED_LIBRARY -I deps/quickjs` and no `-lqjs` (a second engine copy otherwise).
  qjs-ffi: `cc -shared -fPIC ... -Icmake *.c -lffi`; all engine symbols resolve, `test-c-function.js` 36 ok,
  a `dlopen('libc.so.6')` call works.
- No `std`/`os` modules in tjs (measured; a `threadsafe: true` JSCallback fails for that reason). quickjs-libc keeps its state apart from the runtime opaque (`js_std_cmd`), which tjs
  uses itself, but tjs never runs `js_std_loop`.
Other runtimes, source read only (nothing built or run):
- njs: `load_js_native_module` in `nginx/ngx_js.c` dlopens a module and calls `js_init_module`; `auto/quickjs` probes
  both QuickJS and quickjs-ng.
- LLRT: Rust on rquickjs 0.15, release targets are musl with `+crt-static`, no native loader found in the tree.
- Javy (wasm32-wasip1/p2) and WasmEdge-QuickJS (last commit 2024-10): wasm, static linking only.

Patched `tjs`, measured 2026-12-27: `ENABLE_EXPORTS` exports 3413 symbols (936 mbedtls, 515 wasm, 315 uv, 261
sqlite3, 250 `JS_`); `file://` and worker imports of `ffi.so` work.

Unpatched `tjs` (84ab142, 0 exported `JS_` symbols), 2026-12-27: `qjs-txiki` (`qjs-api-wrap/txiki.mk`, `docs/runtimes/txiki-wrapper.md`) loads `ffi.so` through `tjs:ffi`;
`test-c-function.js` 36/36, 20000 dlopen/close rounds with forced GC and 3 workers pass. A second engine copy built
without `-DNDEBUG` segfaults in `js_alloc_string` (debug builds add a list link to strings).
`load(path, 'ffi')` in a `--preload` file (before `run`) makes the unmodified `qjs-ffi/tests/test-c-function.js`
pass; 60 worker start/terminate rounds load without a conflicting closure. Relative `import('./ffi.so')` matches only
when the script was started by absolute path. Official release binaries, macOS and aarch64 are untested.
The installed `/usr/local/lib/x86_64-linux-gnu/quickjs` modules are fork builds: in the shim they segfault, so it
refuses a module that NEEDs `libquickjs`.
- Workers (2026-12-27): 8 parallel workers importing `ffi`, 20 rounds, crashed 12 of 20 runs: `js_callback_proto` in
  qjs-ffi `js-callback.c` was a process-global `static JSValue` (fixed 2026-12-27: 0 of 30 runs; plain `qjsm`
  crashed the same way, test `tests/test-js-callback-workers.js`). The shim
  with a trivial module: 0 of 10 crashed; stock `tjs` without the shim: 0 of 10.

## Emscripten dynamic linking with the QuickJS fork (probed 2026-12-27, emsdk `/mnt/data/opt/emsdk`, Node)
The fork's engine built with `-sMAIN_MODULE=1` `dlopen`ed a one-function module built with `-sSIDE_MODULE=1` and ran it
(`add = 42`). `main.wasm` 1459 KB against 861 KB for the same program linked without it; the side module is 517 bytes.

## shish.wasm file system backends under qjsm (verified 2026-12-27)

- shish's `web/wasi-host.js` runs unmodified on `qjsm` (global `WebAssembly` is there): no own WASI host is needed, and
  phalanx's `lib/wasm-bridge.js` has no files at all.
- IndexedDB in the browser (`web/wasi-host-idb.js`) holds one snapshot of the in-memory tree, taken when the guest waits
  for input and when it ends, and only if something changed.
- `dbi.js` with SQLite: `db.exec()` runs the statement as soon as it is called, so saving works while the guest blocks the
  thread (seen with `sqlite3` while an interactive shell was running; the data survived killing it). `await` between
  statements would stall until the guest returns.
- A save must not be a transaction of separate statements: `COMMIT` still runs after a failed `INSERT` and keeps the
  `DELETE`. `vfs-store-dbi.mjs` writes a new revision in one `INSERT`, then deletes the older ones. A 5 MB file saves in
  0.8 s (hex SQL text).
- `db.quote()` turns an `ArrayBuffer` into `X'..'`, but a `Uint8Array` into a JSON object string: pass `u.slice().buffer`.
- The 308 KB `build/wasm32-unknown-wasi/shish.wasm` has no `mkdir` builtin (`type mkdir`: not found), so `mkdir` fails
  there under this host; the other two builds have it.


## IndexedDB outside browsers (2026-12-27)

- No `indexedDB` global on node 23.11.1, bun 1.4.2, deno 2.9.7, qjsm, qjs-sm, qjs-v8, qjs-jsc (probed).
- Deno's request is open (https://github.com/denoland/deno/issues/1699, a maintainer wrote in May 2026 that there is a
  "slim chance"), so is Bun's (oven-sh/bun#2659, seen in the issue list only). Polyfills: `indexeddbshim` (on SQLite),
  `fake-indexeddb` (memory only). Neither tried on qjsm.
- On Bun's `bun:sqlite`: `@b9g/indexeddb` 0.1.0 (bikeshaving/shovel), entry `@b9g/indexeddb/sqlite`, one file per
  database; node 23.11.1 works too (`node:sqlite`). Put/getAll/index/abort and a `Uint8Array` survive two processes,
  **only with a workaround**: reopening an existing database fails with "_open is not a function" (the synchronous
  `getVersion()` runs before the driver is loaded, same code on upstream main). Call
  `(await backend.open(name)).close()` once before `indexedDB.open()`.
- From a CDN (esm.sh, jsdelivr `+esm`): works on deno 2.9.7 (`--allow-import`, SQLite backend persists too); node, bun
  and qjsm do not import `https:` URLs.
- `node:v8` `serialize`/`deserialize` is built into bun. On qjsm it is `lib/node/v8.js` of qjs-modules (over
  `lib/structured-data.js`, uncommitted). A fresh build of that tree runs the SQLite backend from local
  files and persists, with the package source unmodified and the reopen workaround above still in the calling script.
- `bjson.write` alone rejects `Map`, `Set`, `RegExp`, `Error`, `DataView` and getters; the codec is why `node:v8`
  keeps them.

## Cosmopolitan builds stall: Wine takes the APE binaries (2026-12-28)

- Symptom: `cmake` (or `make`) with cosmocc hangs; `ps` shows `start.exe /exec .../cosmocc/bin/fixupobj`.
- Cause: APE files start with `MZ`, so the `wine` binfmt handler matches them too. The handler registered last wins,
  and `binfmt-support.service` registers `wine` after `systemd-binfmt.service` has registered `APE`.
- Fix (installed on this machine): `/etc/systemd/system/binfmt-support.service.d/ape-after-wine.conf` with
  `ExecStartPost=/usr/lib/systemd/systemd-binfmt /etc/binfmt.d/APE.conf`.
- Check: `ls -U /proc/sys/fs/binfmt_misc | grep -x -e APE -e wine` must list `APE` first. A wine package upgrade
  re-registers `wine` and breaks the order: `sudo systemctl restart binfmt-support`.

## qjs-sound's C++ modules linked statically into `qjsm.wasm` (2026-12-28)

Recipe: `make menuconfig` (WASI target, qjs-sound on), `make stack STACKFLAGS=--build`. Verified with
`tests/kconfig/qjsm-sound.sh <qjsm.wasm>` (wasmer): `qjsm.wasm` 19.8 MB against 2.7 MB without them. Traps met:

- LabSound picks no FFT for WASI (undefined `lab::FFTFrame`): `qjs-sound/patches/labsound-fft-wasi.patch` uses kissfft.
- The `LabSound` target alone does not build `liblibnyquist.a`: the non-realtime build names `nyquist` too.
- wasi-sdk has no `__cxa_throw` without wasm exceptions: `qjs-sound/wasi-cxa-abort.c` aborts.
- No `objcopy` localizing on WASI: helpers with the same name in two archives are duplicate symbols.
- `BUILTIN_MODULES=*` is not "the default plus everything": on WASI it drops `mmap` and `globals` fails to
  load. External modules go into `EXTERNAL_MODULES`, which leaves the builtins alone.
