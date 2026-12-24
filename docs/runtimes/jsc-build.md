# JavaScriptCore: build and deploy

## Requirements

clang, CMake, Ninja, Perl, Python 3, Ruby, gperf, git, `patchelf` (used by the install step) and the ICU development files. The wrapper also needs a
QuickJS checkout: `QJS=<dir>`, default `~/Sources/quickjs`.

## Get the source

JavaScriptCore only builds inside the WebKit tree, the `WebKit` submodule (about 9.5 GB with its tests). The
build script initialises it when it is missing.

## Build the engine

```sh
./build-jsc.sh            # JOBS=n limits the cores
```

It builds the JSCOnly port with CMake, Ninja and clang.

| Variable | Meaning |
|---|---|
| `JOBS` | parallel jobs |
| `BUILD` | build directory, default `build/jsc` |
| `STATIC=1` | `libJavaScriptCore.a`; the wrapper cannot use it |
| `CC`, `CXX` | compilers |

Results: `build/jsc/bin/jsc` and `build/jsc/lib/libJavaScriptCore.so`. Expect tens of minutes. A CMake build
directory is bound to its source path, so do not reuse a moved one.

## Build the wrapper and the runner

```sh
make -f qjs-api-wrap/jsc.mk check    # syntax only
make -f qjs-api-wrap/jsc.mk          # libqjs-jsc.so and qjs-jsc
make -f qjs-api-wrap/jsc.mk test     # the wrapper test
```

`jsc-qjs-glue.cpp` uses WebKit internals. `jsc.mk` takes its compiler flags from the `jsc.cpp` entry of
`build/jsc/compile_commands.json`, so both the `WebKit` tree and the build directory must still be there.

If the engine was built elsewhere with `BUILD=<dir>`, pass `JSC=<dir>` to `jsc.mk`. The menu does this mapping
by itself.

## Install and deploy

```sh
make menuconfig       # enable the wrapper (WRAP_jsc) and the runner (INST_jsc)
make install          # everything .config selects, the qjs-* projects included
make install ONLY=jsc  # only this wrapper and runner
```

`ENGINES=1` also builds the engine.

| File in `<prefix>/lib/js-engines/jsc/` | What |
|---|---|
| `libJavaScriptCore.so.1` | the engine, 34 MB stripped |
| `libquickjs.so.1.4` | the wrapper |
| `libqjs-jsc.so`, `libquickjs.so` | links to the wrapper |
| `qjs-jsc` | the runner, linked from `<prefix>/bin/qjs-jsc` |

ICU and libatomic come from the system, in the major version the engine was built with. The target needs a glibc
at least as new as the build machine's.

```sh
qjs-jsc script.js
qjs-jsc              # without a script: the engine shell's prompt
```

## Other targets

On Termux the script raises the target API to 28 and applies `patches/PatchWebKitAndroid.cmake`, without which
`libJavaScriptCore.so` does not link.

## Troubleshooting

| Symptom | Cause |
|---|---|
| "source directory does not exist" | a CMake build directory configured elsewhere; delete it |
| the glue does not compile | `build/jsc` is missing or from another WebKit revision |

See [Linux stack](../linux-stack.md).
