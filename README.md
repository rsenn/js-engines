# js-engines

## Project Overview

**js-engines** is a project that enables running native modules written against the QuickJS C API on other JavaScript engines: SpiderMonkey, V8, and JavaScriptCore through a compatibility layer (`qjs-api-wrap/`), and on Bun, Node, and Deno through an N-API adapter (`tests/adapter/`).

The project also holds engine build scripts (`build-*.sh`), a runtime/module matrix (`matrix/`, `docs/`), and `make menuconfig` stack configuration (`Config.in`, `tools/kconfig/`). `docs/emscripten.md` describes the Emscripten flavour of the QuickJS C API (`qjs-api-wrap/emscripten.mk`): unmodified QuickJS C modules in the browser, an AudioWorklet or node.

### Key Files and Their Purposes

| File | Holds |
|------|-------|
| `NOTES.md` | Knowledge base: verified build recipes, traps, and machine-specific facts |
| `TODO.md` | Open work in numbered sections with checkboxes; idea log of user requests |
| `ChangeLog` | What changed, newest last |
| `PROMPTS.md` | User's prompts, verbatim (see below) |
| `BUGS` | Bugs found and left unfixed |

## Where Documentation Lives

### `NOTES.md` — Knowledge Base
- **Goal**: Run native modules written against the QuickJS C API on SpiderMonkey, V8, and JavaScriptCore
- **Toolchain**: clang 22.1.8, gcc 16.0.1, cmake 3.28.3, ninja 1.11.1, python 3.14.8
- **Build Scripts** (all verified, resumable):
  - `build-spidermonkey.sh`: SpiderMonkey ESR 153 via `mach` + mozconfig
  - `build-v8.sh`: V8 15.9 via GN + Ninja with GCC (stock clang rejected)
  - `build-jsc.sh`: JavaScriptCore (JSCOnly) via WebKit tree + CMake + Ninja
- **Wrappers in `qjs-api-wrap/`**: Makefiles (`jsc.mk`, `v8.mk`, `spidermonkey.mk`) — state 2026-11-18: none compile yet
- **Test modules**: `~/Sources/quickjs/examples/` (`fib.c`, `point.c`, `test_fib.js`, `test_point.js`)
- **QuickJS API surface needed**: Values, functions, modules, classes, memory management

### `docs/landscape.md` — Landscape Analysis
Purpose: know what exists before building the js-engines explorer, find unique features worth copying, and find the gap we fill.

**Key findings:**
1. **Nobody does JS engines** — The only JS-engine explorer found is a stale 2021 V8 bytecode toy; Godbolt has no JS
2. **Nobody offers native modules in a fiddle** — StackBlitz explicitly limits to no native binaries; our adapter/wasm cells give native-module isomorphism at fiddle cost
3. **Profiling is a separate product** everywhere — Reuse speedscope/Firefox Profiler formats instead of writing a viewer
4. **Abuse policy precedents** — Python Tutor caps runtime; Rust Playground fixes crate set; LLVM Explorer avoids servers
5. **Features worth copying** — Shareable short links with whole state in URL, multiple pane types per session, HTTP API, diff view, examples tied to docs

**Layout decided for web UI (2026-11-18):**
```
+----------------+---------------------------------+-----------------------------+
| project /      |  editor (code, tabs)            |  output                     |
| examples tree  |                                 |  (console, result, canvas)  |
| (left)         |                                 |  + analysis tabs: profile,  |
|                |                                 |  call trace, metrics, diff  |
+----------------+---------------------------------+-----------------------------+
```

### `PROMPTS.md` — Prompt Log
Append-only log of developer prompts, newest last. Entry header: `## YYYY-MM-DD HH:MM - <dev>`. Prompts carry requirements or decisions (not "continue" or one-word answers).

Notable prompts include:
- Resolving TODO.md work and building `build-*.sh` scripts
- Verifying wrappers in `~/Desktop/qjs-api-wrap/` compile and work against 3 engines
- Initializing git repo with submodules (v8, WebKit, spidermonkey)
- Making build-v8.sh compile a PIC build
- Planning QJS-API compatibility library for `~/Sources/qjs-*` bindings
- Designing "js-engines" as a godbolt-like playground for JS runtimes
- N-API wrapper example and tutorial in qjs-api-wrap
- Menuconfig configuration for engine selection
- Raspberry Pi DHCP lease loss investigation
- SpiderMonkey + adapter on the Pi
- WebContainers for QuickJS in the browser

### `TODO.md` — Open Work and Roadmap
Structured into 16 sections plus a build matrix:

**Section 1-2**: Engine build scripts (all checked ✅), module loader for `.so` files (in progress)
**Section 3**: Compatibility API wrappers for SpiderMonkey, V8, JSC (partial)
**Section 4**: Testing & integration with QuickJS examples
**Section 5**: Repository setup (git init, submodules, .gitignore — all checked ✅)
**Section 6**: QuickJS-API compat library for `~/Sources/qjs-*` bindings (PoC done, more work needed)
**Section 7**: Engine choice as build option for qjs-opencv/qjs-sound/qjs-lws (idea stage)
**Section 8**: Product idea — "js-engines" as explorer + SaaS (design decided 2026-11-18)
**Section 9**: Build matrix — 31 of 34 prebuilt modules import on bun/node/deno
**Section 10**: Requirements and research (lazy vendoring, emscripten adapter, cmake decision, browser delivery)
**Section 11**: HTTP API, `js-engines` CLI, hosted deployment service (nothing started)
**Section 12**: Direction from user — tests per matrix cell, module selection, SpiderMonkey as REPL PoC
**Section 13**: Detour — Raspberry Pi DHCP lease loss (fixed), SpiderMonkey + adapter on Pi (in progress)
**Section 14**: Idea — interactive touchscreen solution from qjs-sound + qjs-opencv + qjs-glfw + qjs-nanovg
**Section 15**: Question — can an engine's JIT serve as a JS → amd64/arm64 compiler? (short answer: not directly)
**Section 16**: Configuration menu `make menuconfig` — vendor Buildroot kconfig, engine/wrapper menu entries

## Build Scripts Verified

### `build-spidermonkey.sh` ✅
- SpiderMonkey ESR 153 (submodule `spidermonkey`, mach + mozconfig)
- Clean objdir: `build/spidermonkey-esr153-obj/dist/bin/js` runs
- `libjs_static.a` + `libmozjs-153.so` built

### `build-v8.sh` ✅
- V8 15.9, GN + Ninja, **GCC** (stock clang rejects Chromium's patched-clang flags)
- Verified: `v8/out/x64.release/d8` runs, `obj/libv8_monolith.a` built
- Needs `gclient sync --nohooks`; removes hand-made symlinks and stashes local edits

### `build-jsc.sh` ✅
- JavaScriptCore (JSCOnly) via WebKit tree, build dir `build/jsc`
- Verified: `bin/jsc` runs, `lib/libJavaScriptCore.so` built (clang)
- Fresh configure ~85s, full build tens of minutes on 8 cores

### Wrappers Status (2026-11-18)
| Wrapper | Errors |
|---------|--------|
| `jsc-qjs-wrap.cpp` | typo `JSEvaluatedScript` -> `JSEvaluateScript` (line 288) |
| `v8-qjs-wrap.cpp` | `FunctionCallbackInfo::Data()` is now `DataV2()`; `External::New/Value` need `ExternalPointerTypeTag`; `Isolate` without `v8::` |
| `sm-qjs-wrap.cpp` | against ESR 153: 9 errors including `JSAtom` typedef redefinition, context API mismatch |

## Repository Setup
- `git init -b main` in project root
- `.gitignore` covers `build/`, `.gclient*`, `.gcs_entries`, `.cipd/`, tarball, stale `JavaScriptCore/`
- Submodules (adopted existing clones, `ignore = dirty`):
  - `v8` @ `87b0595e60b` (ancestor of origin/main)
  - `WebKit` @ `c275395462b` (current ref)
  - `spidermonkey` (mozilla-firefox/firefox, esr153, shallow) @ `7a005ddca7c`
- No source patches needed (flags only), hence no `.diff` files
- Upstream: bare repo `/var/lib/git/js-engines.git`, `origin`, push `main`

## QuickJS-API Compatibility Library (Section 6)
- Goal: run unmodified `qjs-*` C bindings (qjs-modules, qjs-sound, qjs-ffi, qjs-opencv, qjs-lws, ...) on SpiderMonkey, V8, and JSC
- ~278 distinct `JS_*` symbols dominated by CFUNC/CGETSET tables, class/opaque APIs, module export lists
- **PoC** (`poc/`): real `quickjs.h`, `point.c` unmodified on SpiderMonkey, `make -C poc` passes
- **`JSValue` design**: 16-byte struct; scalars unboxed, objects/strings via refcounted box with refcount at `ptr-4`
- **Hard parts** (risk order): object lifetime/finalizers, exceptions, ArrayBuffer/TypedArray, Promises/job queue, module loading, proper `TypeError`s, multiple contexts
- **V8 PIC rebuild** done (`libqjs-v8.so` links)
- **N-API loader addon** done: `qjs-napi.node` — `load(path)` dlopen()s an UNMODIFIED prebuilt module

## Build Matrix (Section 9)
- Goal: `import 'stk'` / `'opencv'` / `'nanovg'` by bare name on Bun, Node, Deno (SpiderMonkey later) through N-API adapter
- State: adapter + generated ESM shims work; 31 of 34 prebuilt modules import on bun, node and deno
- Order agreed: skip imgui (broken/unmaintained) and ffi (Bun/Deno have their own); labsound fixed 2026-11-19
- Step 4: glfw + nanovg conformance DONE; Step 5: std/os shims DONE; Open: most opencv tests fail even on qjsm

## Product Vision (Section 8)
**"js-engines" as an explorer + SaaS** — Compiler-Explorer-like tool for JS runtimes, a bit like jsfiddle but server-oriented.

**Key features:**
- Runtimes selectable per pane: QuickJS, N-API based (Bun, Deno), SpiderMonkey, more would be cool
- Demos: isomorphic web apps on multimedia stack (WebAudio + OpenCV) whose processing can be moved between browser and server
- Analysis panes: profiling, call trace, performance metrics (reuse speedscope/Firefox Profiler formats)
- Abuse policy: Tier 0 (anonymous): no server code; Tier 1 (identified/reviewed): sandboxed with throwaway per-run sandbox
- Web UI layout: lean editor (CodeMirror), engine picker, side-by-side panes, flame graph + metrics table, permalinks

**Layout (user, 2026-11-18):**
```
+----------------+---------------------------------+-----------------------------+
| project /      |  editor (code, tabs)            |  output                     |
| examples tree  |                                 |  (console, result, canvas)  |
| (left)         |                                 |  + analysis tabs: profile,  |
|                |                                 |  call trace, metrics, diff  |
+----------------+---------------------------------+-----------------------------+
```

## Configuration Menu (Section 16)
`make menuconfig` and friends in the repository root, using Buildroot's kconfig vendored in `tools/kconfig`.

- **Verified**: menuconfig draws, defconfig + cmake-args + savedefconfig give expected results
- **Engines and wrappers in menu**: `Config.engines.in` with `ENG_spidermonkey|v8|jsc` (+ their script variables)
- **Menu knobs**: `OPENCV_PREFIX`, `USE_LCCV`, `USE_LIBCAMERA`, `BUILD_LIBCAMERA`, `qjs-sound MODULE_* choices`
- **Blacklisted**: qjs-imgui and qjs-rgfw (`depends on MENU_BLACKLISTED`)
- **Per-project YAML description** as source of generated `Config.qjs-projects.in` (not started)
- **Preset defconfigs**: musl, termux, mingw, wasi (not started)

## License
The vendored kconfig headers are under GPL-2.0 (COPYING.GPL-2.0 in `tools/kconfig`).

## Get Started
1. Read `NOTES.md` before touching a build
2. Check `TODO.md` for open work items
3. Run `./build-spidermonkey.sh`, `./build-v8.sh`, or `./build-jsc.sh` to build an engine
4. Explore the wrappers in `qjs-api-wrap/` or the N-API adapter in `tests/adapter/`
5. Consult `docs/landscape.md` for landscape analysis and design decisions