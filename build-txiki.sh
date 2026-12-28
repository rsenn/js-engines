#!/usr/bin/env bash
# Build txiki.js, unpatched.
#
# SRC is cloned at REF when it holds no CMakeLists.txt; an existing tree is built as it is.
# Output: $BUILD/tjs

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="${SRC:-${SCRIPT_DIR}/txiki.js}"
BUILD="${BUILD:-${SCRIPT_DIR}/build/txiki}"
JOBS="${JOBS:-$(nproc)}"
# values from the menu arrive with a literal ~
SRC="${SRC/#\~\//$HOME/}"
BUILD="${BUILD/#\~\//$HOME/}"
# the qjs-txiki shim depends on a private struct of this revision's tjs:ffi
REF="${REF:-84ab142f1b6a8233daa00cd3a2846191c27dc65d}"

echo "=== txiki.js: source ${SRC}, build ${BUILD}, jobs ${JOBS} ==="

for t in git cmake make cc pkg-config; do
    command -v "${t}" >/dev/null || { echo "missing tool: ${t}" >&2; exit 1; }
done

if [[ ! -f "${SRC}/CMakeLists.txt" ]]; then
    git init -q "${SRC}"
    git -C "${SRC}" fetch --depth 1 https://github.com/saghul/txiki.js "${REF}"
    git -C "${SRC}" checkout -q FETCH_HEAD
    git -C "${SRC}" submodule update --init --recursive --depth 1
fi

# cmake refuses a build directory configured from another source tree (SRC changed): start that cache over
if [[ -f "${BUILD}/CMakeCache.txt" ]]; then
    old="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "${BUILD}/CMakeCache.txt")"
    if [[ "$(realpath -m "${old}")" != "$(realpath -m "${SRC}")" ]]; then
        echo "${BUILD} was configured from ${old}: configuring it again"
        rm -rf "${BUILD}/CMakeCache.txt" "${BUILD}/CMakeFiles"
    fi
fi

# txiki.mk reads the engine's compile flags from the Makefile generator's flags.make
cmake -S "${SRC}" -B "${BUILD}" -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD}" -j "${JOBS}"
