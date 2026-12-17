#!/bin/bash
# phalanx-matrix.sh [RUNNER...]: phalanx's smoke.sh and its runner tests on every runner, one table row per check.
#   RUNNERS default: qjsm qjs-sm qjs-v8 qjs-jsc bun   (bun = matrix/bin/qjs-bun; needs `make -C matrix`)
#   PHALANX=dir   the phalanx checkout (default ~/Sources/phalanx)
# Each runner is linked as `qjsm` first on PATH, as phalanx's own scripts expect, with no QUICKJS_MODULE_PATH,
# LD_LIBRARY_PATH or NODE_PATH. Every run is bounded (4 GB, 120 s). Prints `check<TAB>runner...` cells as ok/FAIL.
here=$(cd "$(dirname "$0")" && pwd)
ph=${PHALANX:-$HOME/Sources/phalanx}
[ $# -gt 0 ] || set -- qjsm qjs-sm qjs-v8 qjs-jsc bun
tests="context-recovery fetch-json-cache openai-stream exploration lag file-refs subagent-dir shish-wasi bounded-task shell-ui shish-portable"
unset QUICKJS_MODULE_PATH LD_LIBRARY_PATH NODE_PATH
bounded() { timeout -s KILL 120 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 "$@" 2>&1 </dev/null; }
declare -A cell
for r in "$@"; do
  d=$(mktemp -d)
  if [ "$r" = bun ]; then ln -s "$here/../../matrix/bin/qjs-bun" "$d/qjsm"; else ln -s "$(command -v "$r")" "$d/qjsm"; fi
  out=$(cd "$ph" && PATH="$d:$PATH" bounded sh smoke.sh); [ $? = 0 ] && cell[smoke,$r]=ok || { cell[smoke,$r]=FAIL; echo "-- $r smoke: $(echo "$out" | head -3 | cut -c1-200)" >&2; }
  for t in $tests; do
    out=$(cd "$ph" && PATH="$d:$PATH" bounded sh tests/run-test.sh tests/test-$t.js); rc=$?
    [ $rc = 0 ] && cell[$t,$r]=ok || { cell[$t,$r]=FAIL; echo "-- $r $t: $(echo "$out" | tail -2 | tr '\n' ' ' | cut -c1-200)" >&2; }
  done
  rm -rf "$d"
done
printf 'check'; for r in "$@"; do printf '\t%s' "$r"; done; echo
for t in smoke $tests; do printf '%s' "$t"; for r in "$@"; do printf '\t%s' "${cell[$t,$r]}"; done; echo; done
