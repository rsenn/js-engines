# The stack and the three runners on Linux

How to configure, build and install the QuickJS native modules (qjs-modules, qjs-ffi, qjs-lws, qjs-opencv, qjs-sound, qjs-ort,
qjs-nanovg, qjs-glfw, qjs-debugger) together with the three foreign engines, and how to run scripts with `qjs-sm` (SpiderMonkey),
`qjs-v8` (V8) and `qjs-jsc` (JavaScriptCore). The runner internals are in [script-runners.md](script-runners.md), the Termux and Pi
variants in [termux-stack.md](termux-stack.md) and [pi-stack.md](pi-stack.md), verified traps in `NOTES.md`.

## The pieces

| Piece | What it is | Where it ends up |
|---|---|---|
| engines | SpiderMonkey, V8, JavaScriptCore built by `build-*.sh` (minutes to hours) | `build/` of the engine |
| wrappers | `libqjs-sm.so`, `libqjs-v8.so`, `libqjs-jsc.so`: the QuickJS C API on top of an engine (`qjs-api-wrap/`) | `build/qjs-api-wrap/` |
| runners | `qjs-sm`, `qjs-v8`, `qjs-jsc`: the QuickJS shell (std, os, module loader) linked to one wrapper | `<prefix>/lib/js-engines/<engine>/`, linked from `<prefix>/bin/` |
| modules | the qjs-* projects, native `.so` modules plus their JS helpers | the install prefix of the cfg helper (`/usr/local` here): `lib/<triplet>/quickjs` and `lib/quickjs` |

A module is written against the QuickJS C API and links `libquickjs.so.1.4`. A runner makes the wrapper library answer to that name, so the
same module binary loads on all three engines.

## Configure

`make menuconfig` writes `./.config` (the user's choice, never touched by the build). `make plan` prints every step without running it.

| Menu entry | Symbol | Meaning |
|---|---|---|
| engines | `WRAP_spidermonkey`, `WRAP_v8`, `WRAP_jsc` | which wrapper libraries and runners are built |
| the projects | `PROJ_<name>` and its options | which qjs-* projects, and their features |
| Install the engines as script runners | `INST_<engine>`, `DRIVER_INSTALL_PREFIX` | which runners `make install` installs and where (empty prefix: `~/.local`) |
| toolchain | `DRIVER_TOOLCHAIN`, `DRIVER_FIND_ROOT` | a toolchain from `make toolchains` (for example `clang-debian-bullseye`) and more cmake find roots |
| OpenCV | `PROJ_opencv__OPENCV_PREFIX` | the OpenCV stage the binding links |

After a change of the menu itself run `make check-config`. A named configuration: `make <name>_defconfig`, or `CONFIG=<name>` on the verbs.

### Building against an old Debian sysroot

A sysroot with glibc 2.31 (`/opt/debian-bullseye`) keeps the modules free of newer glibc symbols. `make toolchains` lists it as
`clang-debian-bullseye` (host clang with `--target`, `--sysroot` and lld). Set `DRIVER_TOOLCHAIN` to that id; `make stack` writes
`build/toolchains/<id>.cmake` and a pkg-config that only looks into the sysroot. `make toolchain-files` writes the files of all toolchains again, for example after `build/` was deleted.

1. `make sysroot-bullseye` (debootstrap, needs root, run it yourself) creates `/opt/debian-bullseye` with the `-dev` packages of the stack.
2. `bash tools/sysroot/debian-sysroot.sh -u` installs the package list into an existing sysroot (apt in a chroot, then chown and relink). The list
   includes the optional features: Ogg/Vorbis/FLAC/Opus/MP3/Speex codecs, samplerate, freetype, exiv2, GLU, EGL, Wayland and xkbcommon,
   ffmpeg, sqlite, postgres. A feature whose `-dev` package is missing is dropped by its project, with only a configure message.
3. `bash tools/sysroot/relink.sh /opt/debian-bullseye` makes the absolute symlinks of the tree relative (the script of step 2 does it). lld follows an
   absolute link such as `libpthread.so -> /lib/x86_64-linux-gnu/libpthread.so.0` on the host, so without this every `find_package(Threads)` fails and
   shared modules pick the host's libraries.
4. After installing packages or relinking, remove the stale cmake caches: `make stack-clean` (list first with `STACKFLAGS="-n"`). A cache filled
   earlier keeps results such as "libFLAC not found" or the non-PIC `libz.a`.

## Build and install

| Command | Does |
|---|---|
| `make all` | configure and build the wrappers and the projects of `.config` |
| `make install` | `all`, then `cmake --install` of every project and the runners (`DESTDIR=<dir>` stages instead, no root) |
| `make all ENGINES=1`, `make install ENGINES=1` | also run the engine builds first |
| `make stack STACKFLAGS="--build --engines --install"` | the same through the script, any flag of `stack.sh` |
| `ONLY=lws,glfw` | only these steps |
| `DRYRUN=1` | print instead of run |

`ENGINES=1` belongs to the verbs (`all`, `install`, `plan`, `configure`, `clean`); `make stack` takes `STACKFLAGS="--engines"`. A verb ignores
`STACKFLAGS`. Without `--engines` an engine step prints `skipped (no --engines)` and keeps what was built before.

Keep the log: `make install 2>&1 | tee stack.log`. The last block lists one line per step; the first line that says `FAILED` is the one to fix, the
step before it in the log shows why. An engine or WebKit/V8 build takes minutes to hours and gigabytes: run it deliberately, in the background.

### What `make install` does besides copying

- **Runners** (`tools/kconfig/install-engine.sh`): the wrapper library is installed as `libquickjs.so.1.4` (`libqjs-<x>.so` and `libquickjs.so` are
  links to it), the runner is pointed at it, V8 brings `icudtl.dat`, JSC brings `libJavaScriptCore.so.1`. Each engine has its own directory, so the three
  libraries never meet. The V8 and JSC runners link with `--export-dynamic` so a module can call the quickjs-libc functions of the runner (`js_std_loop`).
- **Bundling** (`tools/kconfig/bundle-libs.sh`, for `clang-*` toolchains): a module built against the old sysroot may need a library the host lacks
  (`libffi.so.7`, `libssl.so.1.1`, `libcrypto.so.1.1`, `libFLAC.so.8`) and may carry the sysroot as RUNPATH, which makes the loader take the sysroot's
  `libdl`/`libpthread`. The script copies what `ldconfig -p` lacks next to the module and sets RUNPATH to `$ORIGIN` (plus its entries outside the
  sysroot). It does nothing for modules that need nothing, and can be run again. `-n` lists what it would do.

## Package it

`make package NAME=js-engines-linux-x86_64` builds into `build/package/<NAME>/` (a `DESTDIR` install, so files sit under `<NAME>/<prefix>`), reports the
newest GLIBC and GLIBCXX symbol versions the staged files need, and writes `build/package/<NAME>.tar.gz` with its `.sha256`.

- Set `DRIVER_INSTALL_PREFIX` (menu: "Install the engines as script runners") to the prefix of the modules (`/usr/local`), so the runners and the
  modules land in one tree, and pass `ROOT=usr/local` to tar only that tree: the tarball then unpacks to `bin/`, `lib/`, `share/` and can be extracted
  into any prefix. The runner links in `bin/` are relative.
- `NOBUILD=1` tars an existing stage without rebuilding.
- `MAX_GLIBC=2.31 make package` fails when a file needs a newer glibc. The engines and the wrappers are host builds, so the runners need the
  glibc of the machine that built them; only the modules follow the sysroot.
- After unpacking elsewhere, `QUICKJS_MODULE_PATH` has to name `<prefix>/lib/quickjs` and `<prefix>/lib/<triplet>/quickjs`: the runners' built-in
  search path is the one of `/usr/local`.

## Run scripts

```
export QUICKJS_MODULE_PATH=/usr/local/lib/quickjs:/usr/local/lib/x86_64-linux-gnu/quickjs
~/.local/bin/qjs-v8 script.js        # or qjs-sm, qjs-jsc; put ~/.local/bin on PATH
```

Both directories must be on `QUICKJS_MODULE_PATH`: the native modules are in `lib/<triplet>/quickjs`, the JS helpers (`serve.js`, `fetch.js`, ...)
in `lib/quickjs`. A script that runs on one runner runs on the others, apart from what a runner does not support (`os.Worker`, bytecode, the
interrupt handler; see [script-runners.md](script-runners.md)).

Check that a module loads on every runner:

```
echo "import * as m from 'sqlite'; import * as std from 'std'; std.puts(Object.keys(m).length + '\n');" > /tmp/m.mjs
for r in qjs-sm qjs-v8 qjs-jsc; do timeout 60 ~/.local/bin/$r /tmp/m.mjs; done
```

The export count has to be the same on all three. Run every runner and every unknown script under a limit; a runaway run once froze the machine:

```
timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 qjs-v8 script.js
```

## When the build stops

| Symptom in `stack.log` | Cause and fix |
|---|---|
| `Could NOT find Threads` in a sub-build | absolute symlinks in the sysroot: `tools/sysroot/relink.sh` |
| `relocation R_X86_64_PC32 ... recompile with -fPIC` against `libz.a` | stale cmake cache: `make stack-clean` |
| `sys/capability.h`, `porttime.h`, `rubberband/...`, `soundtouch/...`, `GL/glew.h`, `GL/glu.h` not found | the sysroot has no `-dev` package and the project's vendored copy exposed the wrong include path; fixed in the projects, or install the package with `debian-sysroot.sh -u` |
| `Could NOT find CUDA` while configuring qjs-opencv | the OpenCV stage was built with CUDA; use one without it in `PROJ_opencv__OPENCV_PREFIX` and `DRIVER_FIND_ROOT` |
| `wayland-client ... not found` in the GLFW configure | the sysroot lacks the Wayland packages; qjs-glfw then builds X11 only |
| module import fails with `could not load module ... as shared library` | `LD_DEBUG=libs qjs-v8 script.js 2>&1 \| grep -i error` shows the missing library or symbol |
| a script fails with `undefined`, `Error: error` or a segfault at exit when it imports a native module | the runner did not find the module: without `QUICKJS_MODULE_PATH` it searches `<prefix>/lib/<triplet>/quickjs` and `<prefix>/lib/quickjs` of `/usr/local` only; set the variable for another prefix |
| `skipped (no --engines)` although you passed the flag | the verbs read `ENGINES=1`, only `make stack` reads `STACKFLAGS` |
