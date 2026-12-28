# js-engines index (read this first; paths relative to repo root)

Sub-indexes: qjs-api-wrap/INDEX.md (engine wrappers, N-API and Emscripten adapters, script shell),
tools/INDEX.md (menu, stack build, sysroots, bundles), tests/INDEX.md (tests), docs/INDEX.md (documentation)

Jump targets (open directly, no search needed):
- QuickJS C API on SpiderMonkey / V8 / JavaScriptCore: qjs-api-wrap/{sm,v8,jsc}-qjs-wrap.cpp
- QuickJS C API on Node-API (Bun, Node, Deno), `napi_register_module_v1`, `load()`: qjs-api-wrap/napi-qjs-wrap.cpp
- qjs-sm, qjs-v8, qjs-jsc `main()`: qjs-api-wrap/qjs-sm.c
- menu symbols (`ENG_*`, `PROJ_*`, targets, dependencies): Config.in, Config.engines.in, Config.qjs-projects.in
- `make menuconfig`, `make plan`, `make stack` targets: Makefile
- .config to build plan: tools/kconfig/config2cmake.sh; running the plan: tools/kconfig/stack.sh
- `import 'stk'` on Bun/Node/Deno, `os` and `std` shims: matrix/README.md, matrix/shims/

Task -> files:
- configure and build: Makefile, docs/getting-started.md, docs/linux-stack.md, tools/kconfig/README.md
- build an engine: build-spidermonkey.sh, build-v8.sh, build-jsc.sh, build-txiki.sh (long; see NOTES.md first)
- add a preset: configs/*_defconfig
- tests: tests/INDEX.md, matrix/tests/
- known defects, roadmap, history: BUGS, TODO.md, ChangeLog, PROMPTS.md
- verified facts and traps of this machine: NOTES.md

matrix/ (see matrix/README.md):
- Makefile: builds the adapter and one ESM shim per prebuilt module into build/matrix
- bin/qjs-run, bin/qjs-bun, bin/qjs-txiki: start a runtime with the modules importable by bare name
- hooks/, shims/: Bun plugin and Node hooks; `os` and `std` for runtimes without them
- matrix/tests/{sweep,sweep-all,run-tests}.sh: compare each runtime with qjsm

Other directories:
- android-app/: NativeActivity app running QuickJS scripts (app.c, build-apk.sh, push.sh); see its README.md
- examples/: scripts run by qjs-sm and the other runners (cv-edges.js, dsp-report.js, gen-wav.js)
- poc/: first proof of concept, QuickJS's point example on SpiderMonkey (`make -C poc`)
- patches/: PatchWebKitAndroid.cmake (JSC on Termux), txiki-native-modules.patch
- v8/, WebKit/, spidermonkey/: engine submodules; build/: all build output (neither is indexed)
