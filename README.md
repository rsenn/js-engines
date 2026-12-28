# js-engines

## Project Overview

**js-engines** is a project that enables running native modules written against the QuickJS C API on other JavaScript engines: SpiderMonkey, V8, and JavaScriptCore through a compatibility layer (`qjs-api-wrap/`), and on Bun, Node, and Deno through an N-API adapter (`qjs-api-wrap/napi-qjs-wrap.cpp`).

The project also holds engine build scripts (`build-*.sh`), a runtime/module matrix (`matrix/`, `docs/`), and `make menuconfig` stack configuration (`Config.in`, `tools/kconfig/`). `docs/emscripten.md` describes the Emscripten flavour of the QuickJS C API (`qjs-api-wrap/emscripten.mk`): unmodified QuickJS C modules in the browser, an AudioWorklet or node.

Status: the wrappers for the three engines build and have `test` targets; what they cannot do is listed in
[known gaps](docs/how/gaps.md). Open work is in [TODO.md](TODO.md).

## Build and configure

Needs the QuickJS sources in `~/Sources/quickjs`, the `qjs-*` projects in `~/Sources`, the engine submodules and
their build requirements (see [runtimes](docs/runtimes/README.md)).

```sh
git clone --recurse-submodules https://github.com/rsenn/js-engines.git
cd js-engines
make menuconfig          # engines, qjs-* projects, target, install prefix
make plan                # show every step, run nothing
make install ENGINES=1   # first time: engines, wrappers, modules and runners
qjs-v8 script.js         # or qjs-sm, qjs-jsc
```

An engine build takes minutes to hours and several gigabytes; it only runs with `ENGINES=1`. `make help` lists
all targets. More in [getting started](docs/getting-started.md).

## How it fits together

```
make menuconfig -> .config            (Config.in, tools/kconfig)
make plan|all|install|stack
  tools/kconfig/stack.sh -> config2cmake.sh: .config -> one line per step
    engine-<e>   build-<e>.sh                          (only with --engines)
    wrap-<e>     make -f qjs-api-wrap/<e>.mk           libqjs-<x>.so, qjs-<x>
    install-<e>  tools/kconfig/install-engine.sh
    qjs-<p>      cmake build of that project in QJS_SRC

at run time:
  qjs-sm|v8|jsc  (qjs-sm.c + QuickJS's quickjs-libc.c) -> import of a module .so
                 -> the module's JS_* calls land in <e>-qjs-wrap.cpp -> engine
  bun|node|deno  -> qjs-napi.node (napi-qjs-wrap.cpp) load() dlopen()s the module .so
```

- **State:** each wrapper keeps its one runtime, the class, module and atom tables in file-scope variables
  (`g_rt`, `g_cur`, `g_classes`, `g_atoms`); there is one runtime per process. The build's state is `.config`.
- **Pure code:** none of the directories is free of global state or I/O.

## Where things are

| What | Where |
|---|---|
| SpiderMonkey wrapper | [sm-qjs-wrap.cpp](qjs-api-wrap/sm-qjs-wrap.cpp) |
| V8 wrapper | [v8-qjs-wrap.cpp](qjs-api-wrap/v8-qjs-wrap.cpp) |
| JavaScriptCore wrapper | [jsc-qjs-wrap.cpp](qjs-api-wrap/jsc-qjs-wrap.cpp) |
| N-API adapter (Bun, Node, Deno) | [napi-qjs-wrap.cpp](qjs-api-wrap/napi-qjs-wrap.cpp) |
| Emscripten flavour | [emscripten-qjs-wrap.cpp](qjs-api-wrap/emscripten-qjs-wrap.cpp) |
| script runner `main()` | [qjs-sm.c](qjs-api-wrap/qjs-sm.c) |
| configuration menu | [Config.in](Config.in) |
| stack build | [stack.sh](tools/kconfig/stack.sh) |
| engine build scripts | [build-v8.sh](build-v8.sh), [build-jsc.sh](build-jsc.sh), [build-spidermonkey.sh](build-spidermonkey.sh) |
| module imports on Bun, Node, Deno | [matrix/](matrix/README.md) |

## Source tree

| Where | What |
|---|---|
| [INDEX.md](INDEX.md) | start here: jump targets and tasks |
| [qjs-api-wrap/](qjs-api-wrap/INDEX.md) | wrappers, adapters, script shell |
| [tools/](tools/INDEX.md) | menu, stack build, sysroots, bundles |
| [tests/](tests/INDEX.md) | tests by facility |
| [docs/](docs/INDEX.md) | documentation |
| [matrix/](matrix/README.md) | runtime/module matrix |
| [android-app/](android-app/README.md) | the stack as an Android app |
| [poc/](poc/README.md) | first proof of concept |

[NOTES.md](NOTES.md) holds verified build recipes and traps (read it before touching a build),
[ChangeLog](ChangeLog) what changed, [PROMPTS.md](PROMPTS.md) the prompts, [BUGS](BUGS) known defects.

## License

The vendored kconfig headers are under GPL-2.0 ([COPYING.GPL-2.0](tools/kconfig/COPYING.GPL-2.0)).
