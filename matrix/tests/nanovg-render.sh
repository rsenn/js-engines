#!/usr/bin/env bash
# glfw + nanovg conformance: qjs-nanovg/test/render.js --dump on every runtime, JSON compared with the qjsm reference
#   matrix/tests/nanovg-render.sh [runtime...]      default: every runtime found
# Needs xvfb-run and `make -C matrix`.
set -uo pipefail
M="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRIPT="${NANOVG_RENDER:-$HOME/Sources/qjs-nanovg/test/render.js}"
rts=("$@"); [[ ${#rts[@]} -gt 0 ]] || for r in bun node deno; do command -v "$r" >/dev/null && rts+=("$r"); done
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
fail=0

# only the JSON line counts: the native module also prints a "Dumping ... cached paths" line on exit
if command -v qjsm >/dev/null; then
    timeout 90 xvfb-run -a qjsm "$SCRIPT" --dump 2>/dev/null | grep -a '^{' > "$tmp/ref.json"
    echo "reference: qjsm ($(wc -c < "$tmp/ref.json") bytes)"
else
    echo "no qjsm: first runtime is the reference"
fi

for rt in "${rts[@]}"; do
    timeout 90 xvfb-run -a "$M/bin/qjs-run" "$rt" "$M/run-script.mjs" "$SCRIPT" --dump 2>"$tmp/$rt.err" | grep -a '^{' > "$tmp/$rt.json"
    [[ -s "$tmp/ref.json" ]] || cp "$tmp/$rt.json" "$tmp/ref.json"
    if [[ -s "$tmp/$rt.json" ]] && cmp -s "$tmp/ref.json" "$tmp/$rt.json"; then
        echo "  $rt: PASS"
    else
        echo "  $rt: FAIL"; fail=1
    fi
done
exit $fail
