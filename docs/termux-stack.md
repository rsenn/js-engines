# Building the QuickJS stack for Termux (aarch64, cross from this host)

State 2026-11-26: modules, ffi, lws, opencv, sound and debugger build for Termux through `make stack` (clean run, then a rerun on the
existing dirs with `--stage`), and the result runs on the phone (SM-G991B, Android 15, aarch64): `qjsm` starts, all 23 installed
native modules load, `opencv.so` creates a `Mat` and exposes `aruco.ArucoDetector` and `solvePnP` against the phone's OpenCV 5.1.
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

## Deploy and run on the phone

The install prefix is the Termux prefix, so `--stage` lays the files out under `DESTDIR/data/data/com.termux/files/usr`. Nothing is
written into the phone's `$PREFIX`; the tree goes to `~/deploy/qjs-stack-termux`:

```sh
cd build/stage-termux/data/data/com.termux/files && tar -C usr -cf - . | ssh termux 'mkdir -p ~/deploy/qjs-stack-termux && tar -C ~/deploy/qjs-stack-termux -xf -'
ssh termux
D=$HOME/deploy/qjs-stack-termux
export LD_LIBRARY_PATH=$D/lib/x86_64-linux-gnu:$D/lib/x86_64-linux-gnu/quickjs:$PREFIX/opt/opencv-5.1.0/lib:$PREFIX/lib
export QUICKJS_MODULE_PATH=$D/lib/quickjs:$D/lib/x86_64-linux-gnu/quickjs
$D/bin/qjsm script.js
```

- The library directory is called `x86_64-linux-gnu` although the files are aarch64 (the multiarch directory is taken from the host).
- The module directory must be on `LD_LIBRARY_PATH` too: modules depend on each other (`lexer.so` needs `location.so`).
- `QUICKJS_MODULE_PATH` needs both the JS libraries (`lib/quickjs`) and the native modules.
- OpenCV comes from the phone (`$PREFIX/opt/opencv-5.1.0`, built by `build-opencv.sh termux`), sndfile/samplerate/png from the Termux packages.
- `qjsm` prints "Possibly unhandled promise rejection: Failed loading module 'globals'" at start: the node-compat preload needs
  `futimes` from `misc.so`, which the Android build does not export (`BUGS`). Scripts still run.
- Write temporary files under `$D/tmp`: `/tmp` is not writable for Termux's user.

## Rerunning

With the 2026-11-26 `c-utils/cfg.sh` a second configure of an existing `build/termux` keeps the NDK toolchain. Before that patch
the compiler cache flipped to host gcc: remove `build/termux` before a rerun if `cfg()` still passes `-DCMAKE_C_COMPILER`.

## Not done

A tarball for Termux (the `~/deploy` copy is a manual `tar | ssh`), functional tests on the phone beyond "loads" (sound, lws round trip, ffi), the toolchain forwarding of the dependency builds that are
not on this path (lws OpenSSL/MbedTLS and others), aubio. See `TODO.md` section 16.
