#!/usr/bin/env bash
# Build vanilla JavaScriptCore (JSCOnly port) from the WebKit tree.
#
# JavaScriptCore only builds inside the WebKit tree (Source/cmake provides
# WebKitCommon.cmake); the top-level JavaScriptCore/ directory is not a
# standalone project.  Same layout as WebKit's own
# `Tools/Scripts/build-webkit --jsc-only --release`.
#
# Output: $BUILD/bin/jsc, $BUILD/lib/libJavaScriptCore.so
# STATIC=1 builds libJavaScriptCore.a instead (ENABLE_STATIC_JSC).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WEBKIT_DIR="${SCRIPT_DIR}/WebKit"
BUILD="${BUILD:-${SCRIPT_DIR}/build/jsc}"
JOBS="${JOBS:-$(nproc)}"
STATIC="${STATIC:-0}"
export CC="${CC:-clang}"
export CXX="${CXX:-clang++}"

echo "=== JavaScriptCore (JSCOnly): source ${WEBKIT_DIR}, build ${BUILD}, jobs ${JOBS} ==="

for t in cmake ninja perl python3 ruby gperf; do
    command -v "${t}" >/dev/null || { echo "missing tool: ${t}" >&2; exit 1; }
done

# WebKit is a git submodule pinned in this repository
[[ -e "${WEBKIT_DIR}/.git" ]] || git -C "${SCRIPT_DIR}" submodule update --init WebKit

mkdir -p "${BUILD}"

if [[ ! -f "${BUILD}/CMakeCache.txt" ]]; then
    echo "=== configure ==="
    cmake -S "${WEBKIT_DIR}" -B "${BUILD}" -G Ninja \
        -DPORT=JSCOnly \
        -DCMAKE_BUILD_TYPE=Release \
        -DENABLE_STATIC_JSC="$([[ ${STATIC} = 1 ]] && echo ON || echo OFF)" \
        -DDEVELOPER_MODE=OFF \
        -DENABLE_API_TESTS=OFF
fi

echo "=== build jsc ==="
ninja -C "${BUILD}" -j"${JOBS}" jsc

echo "=== verify ==="
JSC="${BUILD}/bin/jsc"
[[ -x "${JSC}" ]] || { echo "missing ${JSC}" >&2; exit 1; }
echo "ok: ${JSC}"
ls -la "${BUILD}"/lib/libJavaScriptCore.* 2>/dev/null || true
echo 'print("JavaScriptCore ok " + (1+1))' > "${BUILD}/.smoke.js"
LD_LIBRARY_PATH="${BUILD}/lib" "${JSC}" "${BUILD}/.smoke.js"
rm -f "${BUILD}/.smoke.js"
