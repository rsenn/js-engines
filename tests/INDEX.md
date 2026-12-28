# tests/ index (read this first; paths relative to tests/)

Tests by facility; each script says in its header how to run it. Run runtimes under a memory limit and a
timeout (../CLAUDE.md). Wrapper tests also live in the `test` targets of ../qjs-api-wrap/*.mk, matrix tests in
../matrix/tests/.

Task -> files:
- N-API adapter (qjsm, Bun, Deno give the same numbers): adapter/run.sh, adapter/case.mjs
- exotic classes: adapter/exotic.c, adapter/exotic.mjs
- runners qjs-sm, qjs-v8, qjs-jsc: runners/run.sh; phalanx on every runner: runners/phalanx-matrix.sh
- Emscripten wrapper: emscripten/{point,api,modules,sndobj,stk,both,worklet}.mjs, emscripten/apitest.c
- menu and `make stack`: kconfig/{build-dir,env-build-dir,source-dir,wasi-menus,qjsm-sound}.sh
- toolchain files: toolchains.sh; build-txiki.sh rebuild: build/txiki-source.sh
- txiki.js: txiki/run.sh
- shish as WebAssembly on the runners: wasm/run.sh (terminal: wasm/shish-tty.mjs)
- Termux stack on the device: termux/smoke.js
