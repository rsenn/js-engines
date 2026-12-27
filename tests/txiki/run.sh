#!/usr/bin/env bash
# qjs-ffi's C function test, unchanged, under qjs-txiki. Takes the command from QJS_TXIKI (default: the built
# tree of qjs-api-wrap/txiki.mk) and the test from FFI (default: ~/Sources/qjs-ffi).
set -euo pipefail
top=$(cd "$(dirname "$0")/../.." && pwd)
run=${QJS_TXIKI:-$top/build/qjs-api-wrap/txiki/bin/qjs-txiki}
timeout 60 "$run" "${FFI:-$HOME/Sources/qjs-ffi}/tests/test-c-function.js"
