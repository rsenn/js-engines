# Script runners: qjs-sm, qjs-v8, qjs-jsc

Each foreign engine runs QuickJS native modules through a wrapper library that implements the QuickJS C API
(`qjs-api-wrap/`), with the unmodified `qjs-sm.c` shell (quickjs-libc's std and os, the module loader, the job loop) on top.

| Runner | Engine | Wrapper | Build | Needs at runtime |
|---|---|---|---|---|
| `qjs-sm` | SpiderMonkey | `sm-qjs-wrap.cpp` | `make -f qjs-api-wrap/spidermonkey.mk` | `libqjs-sm.so` |
| `qjs-v8` | V8 | `v8-qjs-wrap.cpp` | `make -f qjs-api-wrap/v8.mk` | `libqjs-v8.so`, `icudtl.dat` |
| `qjs-jsc` | JavaScriptCore | `jsc-qjs-wrap.cpp`, `jsc-qjs-glue.cpp` | `make -f qjs-api-wrap/jsc.mk` | `libqjs-jsc.so`, `libJavaScriptCore.so.1`, system ICU |

Each `.mk` also has `test` (93 checks of `sm-qjs-test.c`, `examples/point.c` as a module), `shell` (only the runner) and `syms`.

## From the menu

`make menuconfig`, section "Install the engines as script runners": the install prefix (empty: `~/.local`) and per engine
`INST_<engine>` with a command name and strip. Then `make all CONFIG=<config>` builds, `make install CONFIG=<config>` installs
into `<prefix>/lib/js-engines/<engine>/` and links `<prefix>/bin/<name>`; `DESTDIR=` stages instead. `make help` lists the verbs.

## What differs per engine

- **SpiderMonkey, V8:** modules are the engine's own. The V8 build reads `icudtl.dat` from the directory of the library.
- **JavaScriptCore:** the public C API has no ES modules, so `jsc-qjs-glue.cpp` uses WebKit internals (a `JSGlobalObject` subclass
  with the module loader hooks, `loadAndEvaluateModule`, `importModule`). It is compiled with the flags of `jsc.cpp` from
  `build/jsc/compile_commands.json` and needs the `WebKit/` tree and the build's PrivateHeaders.

## Prebuilt modules

Modules built for QuickJS list `libquickjs.so.1.4` as NEEDED: copy the wrapper library to that name, `patchelf --set-soname
libquickjs.so.1.4` it, `patchelf --replace-needed libqjs-<x>.so libquickjs.so.1.4` the runner, put the directory on
`LD_LIBRARY_PATH` and the modules' directory on `QUICKJS_MODULE_PATH`.

## Not supported

`os.Worker`, QuickJS bytecode (`JS_ReadObject`, `JS_WriteObject`), the interrupt handler and memory statistics on V8 and JSC;
on JSC also `JS_DetachArrayBuffer`, symbol property names and `define_own_property` in exotic classes. Details and traps: `NOTES.md`.
