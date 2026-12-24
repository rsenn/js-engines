# V8: build and deploy

## Requirements

GCC, Python 3, git, `patchelf` (used by the install step) and [depot_tools](https://chromium.googlesource.com/chromium/tools/depot_tools.git) in
`/opt/depot_tools` (for `gclient`, GN and Ninja). The wrapper also needs a QuickJS checkout: `QJS=<dir>`,
default `~/Sources/quickjs`.

## Get the source

The engine is the `v8` submodule. A bare clone does not build: the script runs `gclient sync` without hooks,
which fetches several gigabytes of dependencies (abseil, zlib, ICU, ...).

## Build the engine

```sh
./build-v8.sh            # JOBS=n limits the cores, OUT=<dir> moves the output
```

V8 15.9 is built as one static library with GN and Ninja, using GCC instead of Chromium's clang. The sandbox,
Temporal, ICU4X and partition_alloc are off, because they need Chromium's toolchain or Rust crates.

Results: `v8/out/x64.release/d8` and `obj/libv8_monolith.a`.

V8 is built with pointer compression, so everything that includes its headers needs the same `-D` defines as the
build. `v8.mk` reads them from `obj/d8.ninja`.

## Build the wrapper and the runner

```sh
make -f qjs-api-wrap/v8.mk check    # syntax only
make -f qjs-api-wrap/v8.mk          # libqjs-v8.so and qjs-v8
make -f qjs-api-wrap/v8.mk test     # the wrapper test
```

If the engine was built elsewhere with `OUT=<dir>`, pass `V8OUT=<dir>` to `v8.mk`. The menu does this mapping
by itself.

## Install and deploy

```sh
make menuconfig       # enable the wrapper (WRAP_v8) and the runner (INST_v8)
make install          # everything .config selects, the qjs-* projects included
make install ONLY=v8  # only this wrapper and runner
```

`ENGINES=1` also builds the engine.

| File in `<prefix>/lib/js-engines/v8/` | What |
|---|---|
| `libquickjs.so.1.4` | the wrapper with the engine inside, 69 MB stripped |
| `icudtl.dat` | ICU data, 11 MB, must sit next to the library |
| `libqjs-v8.so`, `libquickjs.so` | links to the library |
| `qjs-v8` | the runner, linked from `<prefix>/bin/qjs-v8` |

It needs libstdc++ and a glibc at least as new as the build machine's.

```sh
qjs-v8 script.js
qjs-v8              # without a script: the engine shell's prompt
```

## Other targets

`build-v8.sh` builds for the x86_64 host only.

## Troubleshooting

| Symptom | Cause |
|---|---|
| `gclient` refuses a path "that goes through a symlink" | replace the hand-made symlink with the real checkout |
| `gclient` refuses to rebase a dependency | a local edit in it; the script stashes the known ones |
| crashes or link errors in code using V8 headers | the defines differ from the engine build |

See [Linux stack](../linux-stack.md).
