# Building the QuickJS stack for Termux (aarch64, cross from this host)

State 2026-11-26: modules, ffi, lws, opencv, sound and debugger build for Termux through `make stack` (clean run, then a rerun on the
existing dirs with `--stage`), and the packaged result runs on the phone (SM-G991B, Android 15, aarch64): `qjsm` starts, all 23 installed
native modules load, and the smoke test passes (sndfile, samplerate, ffi, OpenCV, an lws loopback).
Facts and the traps found on the way: `NOTES.md` ("Termux stack, cross build from this host").

## Prerequisites

| What | Where |
|---|---|
| NDK r27c | `/opt/android-ndk-r27c` (`NDK=` overrides), `cfg-termux` uses its `android.toolchain.cmake` |
| Termux sysroot copy | `~/sysroots/termux/usr` (`make sysroot-termux`, refresh by hand after `pkg upgrade` on the phone) |
| OpenCV 5.1 for Termux | staged in `/opt/opencv-5.1.0-aarch64-termux-stage` (`build-opencv.sh termux-cross` in qjs-opencv) |
| `cfg-termux` | `~/Sources/c-utils/cfg.sh` |
| qjs-* checkouts | `~/Sources/quickjs/qjs-*` |

## Build

```sh
cp .config .config.host                  # the next line overwrites .config
make termux_defconfig                    # configs/termux_defconfig
make check-config                        # 0 stale expected
make stack STACKFLAGS="-n"               # the plan, nothing runs
make stack STACKFLAGS="--build"          # configure + build each project, build/termux in each
make stack STACKFLAGS="--stage build/stage-termux"   # also install into DESTDIR (no root needed)
```

Result: ELF aarch64 `.so` files with RUNPATH `/data/data/com.termux/files/usr/lib` in `~/Sources/quickjs/qjs-*/build/termux`.
Run the long steps under a memory limit (CLAUDE.md, "Running things safely").

## What the Termux config models

- `MENU_TARGET__TERMUX` selects the helper `cfg-termux`.
- `DRIVER_FIND_ROOT` (a semicolon list) goes to the helper as `CROSS_FIND_ROOT` and is appended to `CMAKE_FIND_ROOT_PATH`:
  a prefix outside the sysroot (the OpenCV stage) is invisible to `find_package` otherwise.
- `PROJ_opencv__OpenCV_DIR` points into that stage; `PROJ_opencv__USE_EXIV2` is off (it only builds `tools/exif-find`).
- sound is limited to sndfile and samplerate (no aubio: there is no libaubio in the Termux sysroot); nanovg, glfw and ort are off.

## Package, deploy and run on the phone

```sh
make termux_defconfig
make package PACKAGEFLAGS="--name js-engines-termux-aarch64-$(date +%Y%m%d) --root data/data/com.termux/files/usr"
```

`package.sh` runs the stack with `--stage`, tars the Termux prefix of the staging tree (`--root`, so the archive unpacks to `bin/ lib/ share/`) and writes the
sha256. Nothing is written into the phone's `$PREFIX`; the archive goes to `~/deploy/qjs-stack-termux`:

```sh
scp build/package/js-engines-termux-aarch64-*.tar.gz termux:deploy/
ssh termux
D=$HOME/deploy/qjs-stack-termux; mkdir -p $D && tar -xzf ~/deploy/js-engines-termux-aarch64-*.tar.gz -C $D
export LD_LIBRARY_PATH=$D/lib:$D/lib/quickjs:$PREFIX/opt/opencv-5.1.0/lib:$PREFIX/lib
export QUICKJS_MODULE_PATH=$D/lib/quickjs
$D/bin/qjsm script.js
```

- The module directory must be on `LD_LIBRARY_PATH` too: modules depend on each other (`lexer.so` needs `location.so`).
- `lib/quickjs` holds both the JS libraries and the native modules.
- OpenCV comes from the phone (`$PREFIX/opt/opencv-5.1.0`, built by `build-opencv.sh termux`), sndfile/samplerate/png/fftw from the Termux packages.
- Write temporary files under `$D/tmp`: `/tmp` is not writable for Termux's user.

### Smoke test

`tests/termux/smoke.js` (sndfile, samplerate, ffi, OpenCV Canny and ArUco, an lws HTTP loopback) and `examples/{gen-wav,dsp-report,cv-edges}.js`:

```sh
$D/bin/qjsm $D/examples/gen-wav.js $D/tmp/melody.wav
TMPDIR=$D/tmp $D/bin/qjsm $D/tests/termux/smoke.js          # PASS lines, exit code 0
$D/bin/qjsm $D/examples/dsp-report.js $D/tmp/melody.wav     # 7 onsets, tempo about 103 bpm
$D/bin/qjsm $D/examples/cv-edges.js                         # edge pixels 1632
```

### SpiderMonkey bundle with the stack's modules

`tools/bundle/build-termux-modules.sh [--stack] --adapter DIR` takes `opencv.so` and `aubio.so` from the stack build and packs them with the
SpiderMonkey adapter (`make-bundle.sh`): `bin/qjs-sm`, `lib/libquickjs.so.1.4` (what `qjs-sm` needs) and the alias `lib/libquickjs.so` (what the stack's modules
need). On the phone `bin/run examples/cv-edges.js` gives the same output as on QuickJS (Canny 5 ms against 11 ms).

## Rerunning

With the 2026-11-26 `c-utils/cfg.sh` a second configure of an existing `build/termux` keeps the NDK toolchain. Before that patch
the compiler cache flipped to host gcc: remove `build/termux` before a rerun if `cfg()` still passes `-DCMAKE_C_COMPILER`.

## Not done

Barcode/QR decode and fisheye on the phone, the toolchain forwarding of the dependency builds that are
not on this path (lws OpenSSL/MbedTLS and others), aubio. See `TODO.md` section 16.
