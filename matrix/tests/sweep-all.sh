#!/usr/bin/env bash
# every registered suite over qjsm and every runtime; results go to build/matrix/results.tsv (see sweep.sh)
#   matrix/tests/sweep-all.sh        RUNTIMES="bun deno node" TMO=60 QJS=~/Sources/quickjs
set -uo pipefail
M="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
Q="${QJS:-$HOME/Sources/quickjs}"
mods=(test-archive test-arraybuffer-sink test-list test-location test-magic test-mysql test-pgsql test-pointer test-predicate test-queue
      test-repeater test-serial test-sockets test-sqlite test-tree-walker test-virtual test-wasm test-yaml test-lexer test-lexer-bnf
      test-lexer-comments test-lexer-cpp test-lexer-ecmascript test-lexer-reader test-lexer-shell test-lex)
"$M/tests/sweep.sh" qjs-modules "$Q/qjs-modules/tests/unittests" "${mods[@]/%/.js}"
"$M/tests/sweep.sh" qjs-sound "$Q/qjs-sound/tests/bindings" stk-tostringtag-order.js portaudio-pastream-buffer-format.js \
    portaudio-pastream-getters.js portaudio-pastream-reopen-after-close.js
"$M/tests/sweep.sh" qjs-nanovg "$Q/qjs-nanovg/test" render.js
"$M/tests/sweep.sh" qjs-opencv "$Q/qjs-opencv/tests" test_morphology_3.js test_rotated_rect.js test_barcode.js
