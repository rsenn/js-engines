#!/usr/bin/env bash
# run test scripts of a qjs-* project on qjsm (reference) and on every runtime; a runtime PASSes when its exit code equals qjsm's
#   matrix/tests/run-tests.sh <project-tests-dir> test_a.js test_b.js ...      runtimes: $RUNTIMES (default: all found)
# Tests run with the directory as cwd, under xvfb-run, with a timeout (TMO seconds, default 40).
set -uo pipefail
M="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
dir="${1:?usage: run-tests.sh <dir> test.js ...}"; shift
rts="${RUNTIMES:-}"; if [[ -z "$rts" ]]; then for r in bun node deno; do command -v "$r" >/dev/null && rts+="$r "; done; fi
TMO="${TMO:-40}"
cd "$dir" || exit 2
printf '%-34s %-6s' test qjsm; for r in $rts; do printf ' %-6s' "$r"; done; echo
bad=0
for t in "$@"; do
    timeout "$TMO" xvfb-run -a qjsm "$t" >/dev/null 2>&1; ref=$?
    printf '%-34s %-6s' "$t" "$ref"
    for r in $rts; do
        timeout "$TMO" xvfb-run -a "$M/bin/qjs-run" "$r" "$M/run-script.mjs" "$t" >/dev/null 2>&1; c=$?
        if [[ $c -eq $ref ]]; then printf ' %-6s' "=$c"; else printf ' %-6s' "$c!"; bad=$((bad+1)); fi
    done
    echo
done
echo "differences from qjsm: $bad"
[[ $bad -eq 0 ]]
