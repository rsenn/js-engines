#!/bin/bash
# run.sh - run the scripts of tests/runners on the installed runners (RUNNERS="qjs-sm qjs-v8 qjs-jsc")
set -u
here=$(cd "$(dirname "$0")" && pwd)
rc=0
for r in ${RUNNERS:-qjs-sm qjs-v8 qjs-jsc}; do
  for t in "$here"/*.mjs; do
    out=$(timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 "$r" "$t" 2>&1); st=$?
    if [ $st = 0 ] && [ "$out" = ok ]; then echo "PASS $r $(basename "$t")"; else echo "FAIL $r $(basename "$t"): $out"; rc=1; fi
  done
done
exit $rc
