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

# Termux's clang targets Android API 24 whatever the device runs, which hides aligned_alloc() (API 28,
# used by bmalloc's SystemHeap.cpp); raise the target API to 28 (the device has it: Android 9+)
ANDROID_FLAGS=()
if [[ $(uname -o) = Android ]]; then
    triple=$(clang -dumpmachine | sed 's/android[0-9]*$/android28/')
    ANDROID_FLAGS=("-DCMAKE_C_FLAGS=--target=${triple}" "-DCMAKE_CXX_FLAGS=--target=${triple}")
fi

# CMake names the system "Android" there, so WTF's JSCOnly port skips some Linux sources and -llog
# (patches/PatchWebKitAndroid.cmake, idempotent, no upstream fix)
if [[ $(uname -o) = Android ]]; then
    cmake -DSOURCE_DIR="${WEBKIT_DIR}" -P "${SCRIPT_DIR}/patches/PatchWebKitAndroid.cmake"
fi

if [[ ! -f "${BUILD}/CMakeCache.txt" ]] || { [[ ${#ANDROID_FLAGS[@]} -gt 0 ]] && ! grep -q 'CMAKE_CXX_FLAGS:STRING=--target=.*android28' "${BUILD}/CMakeCache.txt"; }; then
    echo "=== configure ==="
    cmake -S "${WEBKIT_DIR}" -B "${BUILD}" -G Ninja "${ANDROID_FLAGS[@]}" \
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
# Android's linker does not search Termux's $PREFIX/lib (libicu*.so live there)
LD_LIBRARY_PATH="${BUILD}/lib${PREFIX:+:${PREFIX}/lib}" "${JSC}" "${BUILD}/.smoke.js"
rm -f "${BUILD}/.smoke.js"
