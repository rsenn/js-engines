#!/bin/sh
# `make stack` with builddir, build and host set in the caller's shell: builddir is the parent of one directory per project
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d) || exit 1
rec=$top/build/stack
# the run records its build directories: keep the user's records
for p in modules sound; do [ -f "$rec/qjs-$p.builddir" ] && cp -p "$rec/qjs-$p.builddir" "$tmp/$p"; done
trap 'for p in modules sound; do if [ -f "$tmp/$p" ]; then cp -p "$tmp/$p" "$rec/qjs-$p.builddir"; else rm -f "$rec/qjs-$p.builddir"; fi; done; rm -rf "$tmp"' EXIT
for p in modules sound; do
  mkdir -p "$tmp/src/qjs-$p"
  printf 'cmake_minimum_required(VERSION 3.10)\nproject(t NONE)\n' >"$tmp/src/qjs-$p/CMakeLists.txt"
  printf 'PROJ_%s=y\n' "$p" >>"$tmp/config"
done
printf 'cfg() { : ${build=native} ${host=$build}; : ${builddir=build/$host}; cmake -S . -B "$builddir" "$@"; }\n' >"$tmp/cfg.sh"

out=$(builddir="$tmp/shared" build=x host=y QJS_SRC="$tmp/src" CFG_SH="$tmp/cfg.sh" timeout 60 bash "$top/tools/kconfig/stack.sh" --build "$tmp/config" 2>&1)
case $out in
  *"qjs-modules: built ($tmp/shared/qjs-modules)"*"qjs-sound: built ($tmp/shared/qjs-sound)"*) echo "ok env-build-dir" ;;
  *) echo "FAIL env-build-dir"; echo "$out"; exit 1 ;;
esac
