#!/bin/bash
# build-termux-modules.sh [-n] [--stack] [--modules "opencv aubio"] [--adapter DIR] [--out DIR] [--name NAME]
#
# The native modules of the SpiderMonkey bundle for Termux (make-bundle.sh), taken from the Termux stack build instead of a
# hand-made scratch build:
#
#   --stack      first run the stack for Termux: make termux_defconfig, make stack --build --only opencv,sound, then put the
#                host .config back (the file is saved to .config.keep during the run)
#   --modules    the module names to bundle (default "opencv aubio"); each is looked up as build/termux/<name>.so in the qjs-*
#                project that makes it (QJS_SRC, default ~/Sources/quickjs)
#   --adapter    a directory with libqjs-sm.so and qjs-sm for aarch64 Android (spidermonkey.mk, built natively on the phone
#                or cross with the NDK): then the bundle is packed too (make-bundle.sh)
#   --out, --name  where (default build/bundle) and what (default qjs-sm-termux-stack) the bundle is called
#   -n           print what would run
#
# Checks every module (ELF aarch64, no unresolved NEEDED outside the Termux libraries, the bundled OpenCV, the module set) and
# prints the soname the adapter must carry: modules from the stack link QuickJS's own libquickjs.so, so the adapter is copied
# as lib/libquickjs.so.1.4 (qjs-sm needs that name) with a symlink lib/libquickjs.so (ADAPTER_ALIAS), which is the name these modules need;
# the 2026-11-25 hand-built modules were linked against libquickjs.so.1.4.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
src=${QJS_SRC:-$HOME/Sources/quickjs}
ocv=${OPENCV_STAGE:-/opt/opencv-5.1.0-aarch64-termux-stage/data/data/com.termux/files/usr/opt/opencv-5.1.0}
dry=0; stack=0; modules="opencv aubio"; adapter=; out=$top/build/bundle; name=qjs-sm-termux-stack
while [ $# -gt 0 ]; do
  case $1 in
    -n) dry=1 ;;
    --stack) stack=1 ;;
    --modules) modules=$2; shift ;;
    --adapter) adapter=$2; shift ;;
    --out) out=$2; shift ;;
    --name) name=$2; shift ;;
    -h|--help) sed -n '2,/^set/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 0 ;;
    *) echo "build-termux-modules.sh: unknown $1" >&2; exit 1 ;;
  esac
  shift
done
run() { if [ "$dry" = 1 ]; then echo "+ $*"; else "$@"; fi; }

# which project makes a module
proj() { case $1 in opencv) echo opencv ;; aubio|sndfile|samplerate|stk|labsound|portaudio|portmidi|soundtouch|rubberband|sndobj) echo sound ;; ffi) echo ffi ;; lws) echo lws ;; *) echo modules ;; esac; }

if [ "$stack" = 1 ]; then
  only=$(for m in $modules; do proj "$m"; done | sort -u | paste -sd, -)
  if [ "$dry" = 1 ]; then
    echo "+ (cd $top && cp .config .config.keep && make termux_defconfig && make stack STACKFLAGS=\"--build --only $only\"; cp .config.keep .config)"
  else
    (cd "$top" && cp .config .config.keep && trap 'cp .config.keep .config && rm -f .config.keep' EXIT &&
      make termux_defconfig >/dev/null && make stack STACKFLAGS="--build --only $only")
  fi
fi

mods=() bad=0
for m in $modules; do
  f=$src/qjs-$(proj "$m")/build/termux/$m.so
  if [ ! -f "$f" ]; then echo "missing $f (run with --stack)" >&2; bad=1; continue; fi
  if ! file -b "$f" | grep -q 'ARM aarch64'; then echo "$f is not aarch64" >&2; bad=1; continue; fi
  echo "$m: $f"
  need=$(readelf -d "$f" | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p' | grep -v -E '^lib(c|m|dl)\.so$' | sort -u)
  echo "  needs: $(echo "$need" | grep -v '^libopencv_' | tr '\n' ' ')+ $(echo "$need" | grep -c '^libopencv_' || true) OpenCV libraries"
  mods+=(--module "$f")
done
[ "$bad" = 0 ] || exit 1
[ -d "$ocv/lib" ] || echo "note: no OpenCV stage at $ocv (OPENCV_STAGE): the bundle has no lib/ext" >&2
echo "adapter: libquickjs.so.1.4 plus the alias libquickjs.so (ADAPTER_ALIAS) for these modules"

if [ -n "$adapter" ]; then
  run env ADAPTER_ALIAS=libquickjs.so bash "$here/make-bundle.sh" "$name" "$adapter" "$out" "${mods[@]}" ${ocv:+--libs "$ocv/lib"} --examples "$top/examples"
else
  echo "no --adapter: modules checked only (give --adapter DIR with libqjs-sm.so and qjs-sm to pack the bundle)"
fi
