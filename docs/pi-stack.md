# The qjs-* stack on the Raspberry Pi (cross build from this host)

`make aarch64_defconfig` selects the Pi: clang `--target=aarch64-linux-gnu` with lld against the sysroot `~/sysroots/pi` (`make sysroot-pi`,
toolchain `clang-pi` of `tools/kconfig/toolchains.sh`), OpenCV 5.1 from `/opt/opencv-5.1.0-aarch64-stage` (`DRIVER_FIND_ROOT`). TinyCC and rubberband
are off (BUGS).

```sh
make aarch64_defconfig
make package            # build/package/js-engines-clang-pi-<date>.tar.gz + .sha256
cp /path/to/config.host.bak .config   # make aarch64_defconfig overwrote .config
```

The tarball unpacks to `usr/local/{bin,lib,share}`; native modules sit in `lib/aarch64-linux-gnu/quickjs`, the JS libraries in `lib/quickjs`.

## Deploy and run (verified 2026-11-26, Raspberry Pi 4, glibc 2.36)

```sh
scp build/package/js-engines-clang-pi-*.tar.gz pi@<pi>:ci-work/deploy/
ssh pi@<pi>
D=$HOME/ci-work/deploy/qjs-stack-pi; mkdir -p $D && tar -xzf ~/ci-work/deploy/js-engines-clang-pi-*.tar.gz -C $D
P=$D/usr/local; CV=$HOME/ci-work/deploy/opencv-5.1.0-aarch64
export LD_LIBRARY_PATH=$P/lib/aarch64-linux-gnu:$P/lib/aarch64-linux-gnu/quickjs:$P/lib/quickjs:$CV/lib
export QUICKJS_MODULE_PATH=$P/lib/quickjs:$P/lib/aarch64-linux-gnu/quickjs
$P/bin/qjsm script.js
```

Both module directories must be on `QUICKJS_MODULE_PATH` (`serve.js` and `fetch.js` live in `lib/quickjs`).

Results: 30 of 31 native modules load (each in its own process); `glfw.so` aborts without a display (BUGS). `tests/termux/smoke.js` passes
(sndfile, samplerate, ffi, OpenCV Canny + ArUco, lws loopback); `dsp-report.js` gives 7 onsets and tempo 103, `cv-edges.js` 1632 edge pixels.
`typeof cv.RaspiCam` is `undefined` (aarch64_defconfig passes `BUILD_LIBCAMERA=OFF`), `cv.VideoCapture` is a function.
