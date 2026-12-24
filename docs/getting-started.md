# Getting started

js-engines runs native modules written against the QuickJS C API on other JavaScript engines, which have a JIT.
The module is compiled once. A wrapper library implements the QuickJS C API on top of the engine, and the same
`.so` loads there.

## Pick a runtime

| Runtime | Command | How the module gets in |
|---|---|---|
| SpiderMonkey | `qjs-sm` | wrapper library `libqjs-sm.so` |
| V8 | `qjs-v8` | wrapper library `libqjs-v8.so` |
| JavaScriptCore | `qjs-jsc` | wrapper library `libqjs-jsc.so` |
| Bun, Node, Deno | `qjs-bun`, `matrix/bin/qjs-run node`, `matrix/bin/qjs-run deno` | N-API adapter |

The [runtime overview](runtimes/README.md) links the build and wrapper page of each one.

## Build and run

```sh
git clone --recurse-submodules https://github.com/rsenn/js-engines.git
cd js-engines
make menuconfig     # engines, qjs-* projects, install prefix
make plan           # show every step, run nothing
make install ENGINES=1   # first time: engines, wrappers, modules and runners
```

An engine build takes minutes to hours and several gigabytes. It only runs when asked for with `ENGINES=1`;
later, plain `make install` keeps the built engines. The [Linux stack](linux-stack.md) page has the whole flow and its troubleshooting.

Runners are installed to `~/.local/bin` unless the menu sets another prefix.

```sh
export PATH="$HOME/.local/bin:$PATH"
export QUICKJS_MODULE_PATH=/usr/local/lib/quickjs:/usr/local/lib/x86_64-linux-gnu/quickjs
qjs-v8 script.js    # or qjs-sm, qjs-jsc
```
