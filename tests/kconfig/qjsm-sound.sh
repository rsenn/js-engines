#!/bin/sh
# qjsm-sound.sh [QJSM_WASM] - the menu option "link qjs-sound's modules into qjsm".
# Always checks the stack plan; with the qjsm.wasm of such a stack build it also renders
# audio through labsound, stk and sndobj with wasmer.
#
#   tests/kconfig/qjsm-sound.sh build/wasi/qjs-modules/qjsm.wasm
set -e
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
plan() { printf '%s\n' "$@" >"$tmp/config"; sh "$top/tools/kconfig/config2cmake.sh" "$tmp/config"; }

on=$(plan PROJ_modules=y PROJ_modules__QJSM_SOUND=y PROJ_sound=y PROJ_sound__MODULE_STK=y PROJ_sound__MODULE_SNDOBJ=y)
echo "$on" | grep -qF -- '-DEXTERNAL_MODULES=@qjs-sound@/quickjs-stk.module.cmake;@qjs-sound@/quickjs-sndobj.module.cmake' ||
  fail "sidecars of the switched-on modules are not passed to qjs-modules"
[ "$(echo "$on" | grep -o '^qjs-[a-z]*' | tr '\n' ' ')" = "qjs-sound qjs-modules " ] || fail "qjs-sound is not built first"

off=$(plan PROJ_modules=y '# PROJ_modules__QJSM_SOUND is not set' PROJ_sound=y PROJ_sound__MODULE_STK=y)
echo "$off" | grep -q '^qjs-modules.* -DEXTERNAL_MODULES=$' || fail "a cached list is not dropped"
echo "PASS: stack plan"

[ -n "$1" ] || exit 0
cp "$top/tests/kconfig/qjsm-sound.js" "$tmp/"
out=$(timeout 120 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 \
  wasmer run --volume "$tmp:/w" "$1" -- /w/qjsm-sound.js 2>&1) || fail "wasmer: $out"
[ "$out" = "PASS: stk sndobj labsound" ] || fail "$out"
echo "$out"
