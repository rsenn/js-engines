#!/bin/sh
# `make stack --build` finds the build directory of a helper that does not print builddir=
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d) || exit 1
state=$top/build/stack/qjs-modules.builddir
# the run records its build directory: keep the user's record
[ -f "$state" ] && cp -p "$state" "$tmp/state"
trap 'if [ -f "$tmp/state" ]; then cp -p "$tmp/state" "$state"; else rm -f "$state"; fi; rm -rf "$tmp"' EXIT
mkdir -p "$tmp/src/qjs-modules"
printf 'cmake_minimum_required(VERSION 3.10)\nproject(t NONE)\n' >"$tmp/src/qjs-modules/CMakeLists.txt"
printf 'cfg() { cmake -S . -B build/out "$@"; }\n' >"$tmp/cfg.sh"
echo PROJ_modules=y >"$tmp/config"

out=$(QJS_SRC="$tmp/src" CFG_SH="$tmp/cfg.sh" timeout 60 bash "$top/tools/kconfig/stack.sh" --build "$tmp/config" 2>&1)
case $out in
  *"qjs-modules: built ($tmp/src/qjs-modules/build/out)"*) echo "ok build-dir" ;;
  *) echo "FAIL build-dir"; echo "$out"; exit 1 ;;
esac
