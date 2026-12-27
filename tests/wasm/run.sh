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
# the wasi-tty build (wasi_tty imports) through shish's own JS host with scripted keys (tests/wasm/tty.mjs)
tty_check() {
  [ -f "$shish/build/wasi-tty/shish-web.wasm" ] && [ -f "$shish/web/wasi-host.js" ] || { echo "skip $1 wasi-tty: no build"; return; }
  if [ "$1" = bun ]; then cmd=$here/../../matrix/bin/qjs-bun; else cmd=$1; fi
  got=$(bounded "$cmd" "$here/tty.mjs" </dev/null | tail -1)
  case $got in 'rc 0 '*'hi\r\nhi'*) echo "ok   $1 wasi-tty/shish-web.wasm (wasi-host.js)" ;; *) echo "FAIL $1 wasi-tty/shish-web.wasm: $got"; fails=$((fails + 1)) ;; esac
}
# the same build with its VFS kept in an SQLite file (shish-tty.mjs --db): written by one run, read by the next; needs
# the dbi and sqlite modules of qjs-modules, so QuickJS runners only
db_check() {
  [ -f "$shish/build/wasi-tty/shish-web.wasm" ] || return
  d=$(mktemp -d)
  bounded "$1" "$here/shish-tty.mjs" --db="$d/fs.db" -c 'echo one >keep; echo two >gone' </dev/null
  bounded "$1" "$here/shish-tty.mjs" --db="$d/fs.db" -c 'rm gone' </dev/null
  got=$(bounded "$1" "$here/shish-tty.mjs" --db="$d/fs.db" -c 'while read l; do echo "$l"; done <keep; [ -e gone ] || echo removed' </dev/null | tr -d '\r' | tr '\n' ' ')
  rm -rf "$d"
  if [ "$got" = 'one removed ' ]; then echo "ok   $1 wasi-tty/shish-web.wasm (VFS in SQLite)"; else echo "FAIL $1 wasi-tty/shish-web.wasm (VFS in SQLite): $got"; fails=$((fails + 1)); fi
}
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
    tty_check bun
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
  tty_check "$r"
  db_check "$r"
done
[ "$fails" -eq 0 ] && echo "wasm: all ok" || { echo "wasm: $fails failed"; exit 1; }
