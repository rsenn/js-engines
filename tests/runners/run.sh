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
  # the shell's own prompt: a let binding lives on, an error does not end the session, a caught rejection is silent,
  # a running interval does not block the next line
  out=$(printf 'let x = 6\nnope\nx*7\nPromise.reject(1).catch(() => 0); 0\nsetInterval(() => {}, 1000); 0\n"after" + 1\nquit()\n' |
    timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0 "$r" -i 2>&1); st=$?
  if [ $st = 0 ] && [[ $out == *nope* && $out == *42* && $out == *after1* && $out != *unhandled* ]]; then
    echo "PASS $r repl"; else echo "FAIL $r repl: $out"; rc=1; fi
done
exit $rc
