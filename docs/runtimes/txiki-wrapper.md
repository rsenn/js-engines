# qjs-txiki: QuickJS modules in txiki.js

txiki.js embeds quickjs-ng but has no loader for native modules and exports no `JS_*` symbols. `qjs-txiki` leaves
it unpatched and adds what is missing from outside.

## Build and install

In `make menuconfig`: "JS engines" -> txiki.js, "Adapters" -> qjs-txiki, "Install the engines" -> install qjs-txiki.
Then `make install ENGINES=1 ONLY=txiki` (without `ENGINES=1` when txiki.js is already built). By hand:

```sh
bash build-txiki.sh                        # clones txiki.js/ at the tested revision, builds build/txiki/tjs
make -f qjs-api-wrap/txiki.mk              # build/qjs-api-wrap/txiki/
bash tools/kconfig/install-engine.sh txiki ~/.local STRIP=1
```

## Use

```sh
qjs-txiki script.js args...
qjs-txiki -e "import('ffi').then(m => console.log(Object.keys(m)))"
```

Each `.so` in `~/.local/lib/js-engines/txiki/modules/` is loaded at start-up and importable by its bare name.
`QJS_TXIKI_MODULE_PATH` replaces that directory, `QJS_TXIKI_MODULES=ffi,...` loads only the named ones.

## How it works

`preload.js` runs before the script and in each worker. For every module it calls `qjsx.so` through `tjs:ffi`. The
shim carries a second copy of txiki's quickjs-ng, finds the host's `JSContext` in the memory of a `JSCallback`
closure and calls the module's `js_init_module()` (`qjs-api-wrap/txiki-shim.c`).

## Limits

- A module has to be built against txiki.js's quickjs-ng; one linked to the fork's `libquickjs` is refused.
  Another quickjs-ng version than txiki.js's is not detected.
  Only `ffi.so` is built by `txiki.mk`; other modules have not been tried.
- There is no `os` or `std`: modules that reach for them fail there, such as a `threadsafe` `JSCallback`.
- All modules in the directory load at every start, also the unused ones.
- The shim depends on the engine version, the compile flags and a private struct of `tjs:ffi`, so `tjs` is
  installed along with it. Rebuild both together.
- A module's own process-global state is shared between workers. qjs-ffi needs the 2026-12-27 fix of its
  `js-callback.c`: without it workers that import `ffi` at the same moment can segfault.
- Linux only; tried on x86_64.
