#!/usr/bin/env bash
# Build vanilla V8 (GN + Ninja) with the system GCC.
#
# V8 is not buildable from a bare git clone: build/, buildtools/ and
# third_party/{abseil-cpp,zlib,icu,...} come from `gclient sync`.  The
# gclient root is this directory (./.gclient, solution "v8"), so the
# dependencies land next to ./v8/.  Hooks are skipped: they only download
# a bundled clang/sysroot/rust that are replaced by the system toolchain.
#
# Output: $OUT/d8, $OUT/obj/libv8_monolith.a

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
V8_DIR="${SCRIPT_DIR}/v8"
OUT="${OUT:-${V8_DIR}/out/x64.release}"
JOBS="${JOBS:-$(nproc)}"

export PATH="/opt/depot_tools:${PATH}"
export DEPOT_TOOLS_UPDATE=0

echo "=== V8: source ${V8_DIR}, out ${OUT}, jobs ${JOBS} ==="

for t in gclient python3 git; do
    command -v "${t}" >/dev/null || { echo "missing tool: ${t}" >&2; exit 1; }
done

# v8 is a git submodule pinned in this repository
[[ -e "${V8_DIR}/.git" ]] || git -C "${SCRIPT_DIR}" submodule update --init v8

if [[ ! -f "${SCRIPT_DIR}/.gclient" ]]; then
    cat > "${SCRIPT_DIR}/.gclient" <<'EOF'
solutions = [
  { "name"        : "v8",
    "url"         : "https://chromium.googlesource.com/v8/v8.git",
    "deps_file"   : "DEPS",
    "managed"     : False,
    "custom_deps" : {},
    "custom_vars" : {},
  },
]
EOF
fi

# a hand-made symlink into the system googletest makes gclient refuse the
# checkout ("goes through a symlink"); gclient fetches the pinned copy
for l in "${V8_DIR}"/third_party/*/src; do
    [[ -L "${l}" ]] && { echo "removing symlink ${l} -> $(readlink "${l}")"; rm "${l}"; }
done

# local edits in dependency checkouts block gclient's rebase: stash them
# (recoverable with `git stash list` in that directory)
for g in "${V8_DIR}"/third_party/*/.git; do
    d="$(dirname "${g}")"
    if [[ -n "$(git -C "${d}" status --porcelain)" ]]; then
        echo "stashing local changes in ${d}"
        git -C "${d}" stash push -u -m "build-v8.sh $(date +%F)" >/dev/null
    fi
done

if [[ ! -f "${V8_DIR}/build/config/BUILDCONFIG.gn" || \
      ! -x "${V8_DIR}/buildtools/linux64/gn/gn" && ! -x "${V8_DIR}/buildtools/linux64/gn" ]]; then
    echo "=== gclient sync (dependencies, no hooks) ==="
    (cd "${SCRIPT_DIR}" && gclient sync --nohooks --no-history -j"${JOBS}")
fi

# the hook that writes build/util/LASTCHANGE is replaced by
# use_dummy_lastchange below

GN="${V8_DIR}/buildtools/linux64/gn/gn"
[[ -x "${GN}" ]] || GN="${V8_DIR}/buildtools/linux64/gn"
[[ -x "${GN}" ]] || GN="$(command -v gn)"

# v8_monolithic_for_shared_library defines V8_TLS_USED_IN_LIBRARY: TLS goes
# through a call instead of local-exec, so libv8_monolith.a can be linked into
# a .so (the compat library).  Embedders must pass the same define.
#
# Chromium's patched-clang flags (-fno-lifetime-dse, ...) are rejected by
# stock clang, so V8 is built with GCC (a supported V8 configuration).
mkdir -p "${OUT}"
cat > "${OUT}/args.gn" <<'EOF'
is_debug = false
target_cpu = "x64"
is_component_build = false
is_clang = false
use_sysroot = false
use_custom_libcxx = false
use_siso = false
enable_rust = false
treat_warnings_as_errors = false
use_dummy_lastchange = true
symbol_level = 0
v8_enable_sandbox = false
v8_enable_temporal_support = false
v8_enable_ecma402_icu4x = false
v8_enable_partition_alloc = false
cppgc_enable_object_section_gcinfo = false
v8_monolithic = true
v8_monolithic_for_shared_library = true
v8_use_external_startup_data = false
EOF

echo "=== gn gen ==="
(cd "${V8_DIR}" && "${GN}" gen "${OUT}" --script-executable=python3)

echo "=== ninja d8 v8_monolith ==="
ninja -C "${OUT}" -j"${JOBS}" d8 v8_monolith

echo "=== verify ==="
for f in d8 obj/libv8_monolith.a; do
    [[ -f "${OUT}/${f}" ]] || { echo "missing ${OUT}/${f}" >&2; exit 1; }
    echo "ok: ${OUT}/${f}"
done
echo 'print("V8 " + version())' > "${OUT}/.smoke.js"
"${OUT}/d8" "${OUT}/.smoke.js"
rm -f "${OUT}/.smoke.js"
