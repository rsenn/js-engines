# qjs-api-wrap/ index (read this first; paths relative to qjs-api-wrap/)

The QuickJS C API (QuickJS's unmodified header) implemented on other engines, one file per engine, plus the
script shell built on top. Each wrapper is divided by `/* ---- name ---- */` comments (types, conversions,
runtime, exceptions, classes, property access, modules, jobs, ...): search for the `JS_*` name or that word.

Task -> files:
- a `JS_*` function behaves differently from QuickJS: the wrapper of that engine; compare with ~/Sources/quickjs
- build or test one wrapper: <engine>.mk (`make -f qjs-api-wrap/<engine>.mk test`, from the repo root)
- how a wrapper works: ../docs/runtimes/<runtime>-wrapper.md, ../docs/how/
- step-by-step introduction to writing one: quickjs_to_{v8,jsc,spidermonkey,node_api}_wrapper_tutorial.md

Key files:
- sm-qjs-wrap.cpp 2323 - SpiderMonkey
- v8-qjs-wrap.cpp 2177 - V8
- jsc-qjs-wrap.cpp 2170 - JavaScriptCore, public C API only
- jsc-qjs-glue.cpp 242 - what needs WebKit internals: global object, ES module loader, promise state
- napi-qjs-wrap.cpp 1952 - Node-API addon for Bun, Node and Deno; loader mode dlopen()s prebuilt modules
- emscripten-qjs-wrap.cpp 711 - Emscripten, C++ half
- emscripten-qjs-lib.js 575 - Emscripten, JavaScript half
- qjs-sm.c 387 - qjs-sm, qjs-v8, qjs-jsc: std, os, module loader, timers, jobs
- qjs-repl.h 486 - their interactive prompt, imitating the d8, js and jsc shells
- sm-qjs-test.c 589 - test host: QuickJS's point example and its test, plus API probes
- txiki-shim.c 114 - qjsx.so, loads QuickJS modules into txiki.js

Makefiles:
- spidermonkey.mk, v8.mk, jsc.mk: libqjs-<x>.so and the runner
- napi.mk: the adapter and its test modules; bun.mk: adapter with ESM shims
- emscripten.mk: modules compiled to WebAssembly; txiki.mk: the qjs-txiki tree
- Makefile: all, check, clean over jsc, v8, spidermonkey, napi
