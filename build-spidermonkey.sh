#!/usr/bin/env bash
# Build vanilla SpiderMonkey (Firefox ESR 153, js shell + libraries) with the
# system clang.  The source is the `spidermonkey` git submodule
# (github.com/mozilla-firefox/firefox, branch esr153, shallow).  The 45.0.2
# release tarball (archive.mozilla.org) is the last one Mozilla published.
#
# Output: $OBJ/dist/bin/js (shell), $OBJ/js/src/build/libjs_static.a
# Build state (virtualenv, toolchains) is kept under ./build, not ~/.mozbuild.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SM_DIR="${SCRIPT_DIR}/spidermonkey"
OBJ="${OBJ:-${SCRIPT_DIR}/build/spidermonkey-esr153-obj}"
JOBS="${JOBS:-$(nproc)}"

echo "=== SpiderMonkey (ESR 153): source ${SM_DIR}, objdir ${OBJ}, jobs ${JOBS} ==="

[[ -e "${SM_DIR}/.git" ]] || git -C "${SCRIPT_DIR}" submodule update --init --depth 1 spidermonkey

for t in python3 clang clang++ cargo rustc make; do
    command -v "${t}" >/dev/null || { echo "missing tool: ${t}" >&2; exit 1; }
done

mkdir -p "${SCRIPT_DIR}/build"

# cbindgen is required by configure; install it locally when missing
if [[ -z "${CBINDGEN:-}" ]]; then
    if command -v cbindgen >/dev/null; then
        CBINDGEN="$(command -v cbindgen)"
    else
        [[ -x "${SCRIPT_DIR}/build/tools/bin/cbindgen" ]] ||
            cargo install cbindgen --locked --root "${SCRIPT_DIR}/build/tools"
        CBINDGEN="${SCRIPT_DIR}/build/tools/bin/cbindgen"
    fi
fi
export CBINDGEN
export MOZBUILD_STATE_PATH="${SCRIPT_DIR}/build/mozbuild-state"
export MOZCONFIG="${SCRIPT_DIR}/build/spidermonkey.mozconfig"
cat > "${MOZCONFIG}" <<EOC
CC=clang
CXX=clang++
ac_add_options --enable-project=js
ac_add_options --enable-optimize
ac_add_options --disable-debug
ac_add_options --disable-tests
mk_add_options MOZ_OBJDIR=${OBJ}
mk_add_options MOZ_MAKE_FLAGS=-j${JOBS}
EOC

cd "${SM_DIR}"
echo "=== mach build ==="
./mach --no-interactive build

echo "=== verify ==="
for f in dist/bin/js js/src/build/libjs_static.a; do
    [[ -f "${OBJ}/${f}" ]] || { echo "missing ${OBJ}/${f}" >&2; fail=1; continue; }
    echo "ok: ${OBJ}/${f}"
done
[[ -z "${fail:-}" ]] || exit 1
"${OBJ}/dist/bin/js" -e 'print("SpiderMonkey " + (1 + 1))'
