#!/bin/sh
# run.sh [RUNNER...]: shish built for WebAssembly, run on qjs-sm, qjs-v8 and qjs-jsc (default: those three).
#   SHISH=dir      the shish checkout (default ~/Sources/shish)
# The Emscripten builds run through tests/wasm/emsh.mjs on the engine's own WebAssembly; the WASI builds
# (build/wasi/shish.wasm, build/wasm32-unknown-wasi/shish.wasm) through phalanx's tests/test-shish-wasi.js (wasm.so of
# qjs-modules) when ~/Sources/phalanx is there. Bun runs the WASI builds on node:wasi (tests/wasm/wasi.mjs) and, through the
# N-API adapter (matrix/bin/qjs-run), on wasm.so with phalanx's lib/wasm-bridge.js. Every run is bounded (4 GB, 60 s). A missing build is skipped.
here=$(cd "$(dirname "$0")" && pwd)
shish=${SHISH:-$HOME/Sources/shish}
[ $# -gt 0 ] || set -- qjs-sm qjs-v8 qjs-jsc bun
fails=0
bounded() { timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 "$@" 2>/dev/null; }
for r in "$@"; do
  for b in emscripten emscripten-all emscripten-shutil; do
    [ -f "$shish/build/$b/shish.wasm" ] || { echo "skip $r $b: no build"; continue; }
    got=$(bounded "$r" "$here/emsh.mjs" "$shish/build/$b" shish -c 'echo hello; echo bye' </dev/null)
    want=$(printf 'hello\nbye')
    if [ "$got" = "$want" ]; then echo "ok   $r $b/shish.wasm"; else echo "FAIL $r $b/shish.wasm: $got"; fails=$((fails + 1)); fi
  done
  ph=$HOME/Sources/phalanx
  if [ "$r" = bun ]; then
    for b in wasi wasm32-unknown-wasi; do
      [ -f "$shish/build/$b/shish.wasm" ] || continue
      got=$(bounded bun "$here/wasi.mjs" "$shish/build/$b/shish.wasm" -c 'echo hello; echo bye' </dev/null | tail -2)   # Bun 1.4.2 prints a buf/bufLen dump of its own before the output
      if [ "$got" = "$(printf 'hello\nbye')" ]; then echo "ok   bun $b/shish.wasm (node:wasi)"; else echo "FAIL bun $b/shish.wasm (node:wasi): $got"; fails=$((fails + 1)); fi
      if [ -f "$ph/lib/wasm-bridge.js" ] && [ -x "$here/../../matrix/bin/qjs-run" ]; then
        got=$(bounded "$here/../../matrix/bin/qjs-run" bun "$here/wasm-so.mjs" "$ph/lib/wasm-bridge.js" "$shish/build/$b/shish.wasm" </dev/null)
        if [ "$got" = '["hello\n",0]' ]; then echo "ok   bun $b/shish.wasm (wasm.so)"; else echo "FAIL bun $b/shish.wasm (wasm.so): $got"; fails=$((fails + 1)); fi
      fi
    done
    continue
  fi
  if [ -f "$ph/tests/test-shish-wasi.js" ]; then
    for b in wasi wasm32-unknown-wasi; do
      [ -f "$shish/build/$b/shish.wasm" ] || { echo "skip $r $b: no build"; continue; }
      d=$(mktemp -d); ln -s "$(command -v "$r")" "$d/qjsm"
      got=$(cd "$ph" && PATH="$d:$PATH" PHALANX_SHISH_WASM="$shish/build/$b/shish.wasm" bounded sh tests/run-test.sh tests/test-shish-wasi.js </dev/null | tail -1)
      rm -rf "$d"
      if [ "$got" = ok ]; then echo "ok   $r $b/shish.wasm (WASI)"; else echo "FAIL $r $b/shish.wasm (WASI): $got"; fails=$((fails + 1)); fi
    done
  fi
done
[ "$fails" -eq 0 ] && echo "wasm: all ok" || { echo "wasm: $fails failed"; exit 1; }
