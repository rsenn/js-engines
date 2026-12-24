# SpiderMonkey: build and deploy

## Requirements

clang, Python 3, Rust with cargo, git, `patchelf` (used by the install step), and `cbindgen` (the script installs it under `build/tools` if it is not
on `PATH`). The wrapper also needs a QuickJS checkout for a few helper sources: `QJS=<dir>`, default
`~/Sources/quickjs`.

## Get the source

The engine is the `spidermonkey` submodule, Firefox ESR 153 as a shallow clone. The checkout is large (about
470000 files). The build script initialises it when it is missing.

## Build the engine

```sh
./build-spidermonkey.sh            # JOBS=n limits the cores
```

It writes a mozconfig and runs `mach build`. No `mach bootstrap` is needed, and mach's state stays under
`build/`. A clean rebuild took about 7 minutes on 8 cores.

| Variable | Meaning |
|---|---|
| `JOBS` | parallel jobs |
| `OBJ` | object directory, default `build/spidermonkey-esr153-obj` |
| `CBINDGEN` | cbindgen binary |
| `CONFIGURE_ONLY=1` | stop after `mach configure` |

Results in the object directory: `dist/bin/js`, `js/src/build/libjs_static.a` and the headers in
`dist/include`.

## Build the wrapper and the runner

```sh
make -f qjs-api-wrap/spidermonkey.mk check    # syntax only
make -f qjs-api-wrap/spidermonkey.mk          # libqjs-sm.so and qjs-sm
make -f qjs-api-wrap/spidermonkey.mk test     # the wrapper test
```

The output goes to `build/qjs-api-wrap/`. The engine is linked statically into `libqjs-sm.so`.

If the engine was built elsewhere with `OBJ=<dir>`, pass `SMOBJ=<dir>` to `spidermonkey.mk`. The menu does this mapping
by itself.

## Install and deploy

```sh
make menuconfig       # enable the wrapper (WRAP_spidermonkey) and the runner (INST_spidermonkey)
make install          # everything .config selects, the qjs-* projects included
make install ONLY=spidermonkey  # only this wrapper and runner
```

`ENGINES=1` also builds the engine.

| File in `<prefix>/lib/js-engines/spidermonkey/` | What |
|---|---|
| `libquickjs.so.1.4` | the wrapper with the engine inside, 38 MB stripped |
| `libqjs-sm.so`, `libquickjs.so` | links to it |
| `qjs-sm` | the runner, linked from `<prefix>/bin/qjs-sm` |

It needs zlib, libstdc++ and glibc at run time. The library is a host build, so the target needs a glibc at
least as new as the build machine's.

```sh
qjs-sm script.js
qjs-sm              # without a script: the engine shell's prompt
```

## Other targets

- Raspberry Pi, cross built: `SYSROOT=<dir> TARGET=aarch64-linux-gnu ./build-spidermonkey.sh`, with
  `rustup target add aarch64-unknown-linux-gnu`. The wrapper takes `SMOBJ=`, `OUT=`, `CC=` and `CXX=`.
- Termux: the script detects it and builds for Android. It needs the sysroot of an Android NDK r29 copied from a
  workstation, see the header of the script. The engine build took about 22 minutes with 4 jobs on a phone.

See [Linux stack](../linux-stack.md), [Pi](../pi-stack.md) and [Termux](../termux-stack.md).

## Troubleshooting

| Symptom | Cause |
|---|---|
| configure only says "Fix above errors" | mach hides details; run `./mach --no-interactive configure` with `MOZCONFIG` set |
| `Unsupported OS?` while compiling against the headers | the embedder must define `-DXP_UNIX -DXP_LINUX` |
| stale libraries in the object directory | use one object directory per engine version |
