#!/usr/bin/env bash
# Sweep test scripts over qjsm (reference) and every runtime; counts tinytest-style lines ("Test: <name> OK|FAILED") per run
# and appends one TSV row per (suite, test file, runtime): suite file runtime ok failed exit seconds
#   matrix/tests/sweep.sh <suite> <tests-dir> test-a.js test-b.js ...
#   RUNTIMES="bun deno node" TMO=60 RESULTS=build/matrix/results.tsv
# Tests run with the tests dir as cwd under xvfb-run. A file that prints no "Test:" lines counts by exit code (ok=1 or failed=1).
set -uo pipefail
M="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
suite="${1:?usage: sweep.sh <suite> <dir> test.js ...}"; dir="${2:?}"; shift 2
rts="${RUNTIMES:-}"; if [[ -z "$rts" ]]; then for r in bun deno node; do command -v "$r" >/dev/null && rts+="$r "; done; fi
TMO="${TMO:-60}"
RESULTS="${RESULTS:-$M/../build/matrix/results.tsv}"
mkdir -p "$(dirname "$RESULTS")"; cd "$dir" || exit 2
tmp="$(mktemp)"; trap 'rm -f "$tmp"' EXIT

run() { # runtime file
    local t0=$SECONDS rc
    if [[ $1 == qjsm ]]; then timeout "$TMO" xvfb-run -a qjsm "$2" >"$tmp" 2>&1; rc=$?
    else timeout "$TMO" xvfb-run -a "$M/bin/qjs-run" "$1" "$M/run-script.mjs" "$2" >"$tmp" 2>&1; rc=$?; fi
    local ok fail
    ok=$(grep -ac '^Test: .* OK$' "$tmp"); fail=$(grep -ac '^Test: .* FAILED' "$tmp")
    if [[ $((ok + fail)) -eq 0 ]]; then if [[ $rc -eq 0 ]]; then ok=1; else fail=1; fi; fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$suite" "$2" "$1" "$ok" "$fail" "$rc" "$((SECONDS - t0))" >>"$RESULTS"
    printf ' %s %s/%s' "$1" "$ok" "$((ok + fail))"
}

for t in "$@"; do
    printf '%-34s' "$t"
    for r in qjsm $rts; do run "$r" "$t"; done
    echo
done
