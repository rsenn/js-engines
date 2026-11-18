#!/usr/bin/env bash
# Same module binaries, three runtimes, one result: QuickJS (reference), Bun and Deno through qjs-napi.node.
#   make -f qjs-api-wrap/napi.mk loader && tests/adapter/run.sh
cd "$(dirname "$0")"
ref="$(qjsm qjsm.js 2>&1)"
rc=0
echo "qjsm: $ref"
for r in "bun napi.mjs" "deno run -A napi.mjs"; do
    got="$($r 2>&1 | tail -1)"
    if [[ "$got" == "$ref" ]]; then echo "PASS ${r%% *}"; else echo "FAIL ${r%% *}: $got"; rc=1; fi
done
exit $rc
