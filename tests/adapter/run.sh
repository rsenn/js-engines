#!/usr/bin/env bash
# Same module binaries, three runtimes, one result: QuickJS (reference), Bun and Deno through qjs-napi.node.
#   make -f qjs-api-wrap/napi.mk loader exotic && tests/adapter/run.sh
cd "$(dirname "$0")"
ref="$(qjsm qjsm.js 2>&1)"
rc=0
echo "qjsm: $ref"
for r in "bun napi.mjs" "deno run -A napi.mjs"; do
    got="$($r 2>&1 | tail -1)"
    if [[ "$got" == "$ref" ]]; then echo "PASS ${r%% *}"; else echo "FAIL ${r%% *}: $got"; rc=1; fi
done
# exotic classes: a module built here, so no installed one is needed
#   make -f qjs-api-wrap/napi.mk exotic
ref="$(qjsm exotic.mjs 2>&1)"
for r in "node --expose-gc" "bun" "deno run -A --v8-flags=--expose-gc"; do
    got="$($r exotic.mjs 2>&1)"
    if [[ "$got" == "$ref" ]]; then echo "PASS ${r%% *} exotic"; else echo "FAIL ${r%% *} exotic:"; diff <(echo "$ref") <(echo "$got"); rc=1; fi
done
exit $rc
