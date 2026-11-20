#!/usr/bin/env bash
# Build vanilla SpiderMonkey (Firefox ESR 153, js shell + libraries) with the
# system clang.  The source is the `spidermonkey` git submodule
# (github.com/mozilla-firefox/firefox, branch esr153, shallow).  The 45.0.2
# release tarball (archive.mozilla.org) is the last one Mozilla published.
#
# Output: $OBJ/dist/bin/js (shell), $OBJ/js/src/build/libjs_static.a
# Build state (virtualenv, toolchains) is kept under ./build, not ~/.mozbuild.
#
# Termux (detected by $PREFIX containing com.termux, force with TERMUX=1/0): builds for Android (bionic), the
# only target Termux's clang has. ESR 153's configure then insists on an NDK, so a stand-in is made under
# $FAKE_NDK (default ./build/fake-ndk): it needs the sysroot of a real NDK, which cannot be installed on the phone,
# so copy it from a workstation once (plain data, about 140 MB; ESR 153 wants exactly NDK r29, with another NDK
# the revision is spoofed):
#   N=/opt/android-ndk-r29; T=toolchains/llvm/prebuilt
#   rsync -a $N/source.properties termux:<repo>/build/fake-ndk/
#   rsync -a $N/$T/linux-x86_64/sysroot/ termux:<repo>/build/fake-ndk/$T/linux-aarch64/sysroot/
# CONFIGURE_ONLY=1 stops after `mach configure`. See NOTES.md, "SpiderMonkey on Termux".

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SM_DIR="${SCRIPT_DIR}/spidermonkey"
OBJ="${OBJ:-${SCRIPT_DIR}/build/spidermonkey-esr153-obj}"
JOBS="${JOBS:-$(nproc)}"

echo "=== SpiderMonkey (ESR 153): source ${SM_DIR}, objdir ${OBJ}, jobs ${JOBS} ==="

[[ -e "${SM_DIR}/.git" ]] || git -C "${SCRIPT_DIR}" submodule update --init --depth 1 spidermonkey

TERMUX="${TERMUX:-}"
if [[ -z "${TERMUX}" ]]; then
    [[ "${PREFIX:-}" == */com.termux/* ]] && TERMUX=1 || TERMUX=0
fi

if [[ "${TERMUX}" == 1 ]]; then
    # the pkg rustc/cargo, not the rustup shims of ~/.cargo/bin (no toolchain behind them: mach would run
    # `rustup which rustc` and fail); ~/.cargo/bin stays last for cbindgen
    _path="${PREFIX}/bin"
    IFS=: read -ra _dirs <<< "${PATH}"
    for _d in "${_dirs[@]}"; do
        [[ "${_d}" == "${HOME}/.cargo/bin" || "${_d}" == "${PREFIX}/bin" ]] || _path="${_path}:${_d}"
    done
    export PATH="${_path}:${HOME}/.cargo/bin"
    export RUSTC="${PREFIX}/bin/rustc" CARGO="${PREFIX}/bin/cargo"

    # the fake NDK: configure only checks its shape, and wants exactly r29 (a spoof: the sysroot is whatever
    # real NDK it was copied from, r27c works at API 24)
    FAKE_NDK="${FAKE_NDK:-${SCRIPT_DIR}/build/fake-ndk}"
    NDK_TC="${FAKE_NDK}/toolchains/llvm/prebuilt/linux-aarch64"
    NDK_LIB="${NDK_TC}/sysroot/usr/lib/aarch64-linux-android"
    if [[ ! -f "${NDK_TC}/sysroot/usr/include/stdio.h" ]]; then
        echo "no NDK sysroot in ${NDK_TC}/sysroot: copy one from a workstation (see the header of this script)" >&2
        exit 1
    fi
    # a real r29 copied with its source.properties is used as it is; otherwise the revision is spoofed
    [[ -f "${FAKE_NDK}/source.properties" && "$(sed -n 's/^Pkg.Revision *= *//p' "${FAKE_NDK}/source.properties")" == 29.* ]] ||
        printf 'Pkg.Desc = Android NDK\nPkg.Revision = 29.0.13113456\n' > "${FAKE_NDK}/source.properties"
    mkdir -p "${NDK_TC}/lib"
    ln -sfn "${PREFIX}/lib/clang" "${NDK_TC}/lib/clang"
    # Termux's clang headers must link against Termux's libc++ and libunwind, not the NDK's
    ln -sf "${PREFIX}/lib/libc++_shared.so" "${NDK_LIB}/libc++_shared.so"
    ln -sf "${PREFIX}/lib/libunwind.a" "${NDK_LIB}/libunwind.a"

    # Python 3.13+ on Android says platform.uname().system == "Android"; mozinfo only knows Linux and crashes in
    # config.status ("got 'unknown'")
    mkdir -p "${SCRIPT_DIR}/build/termux-shim"
    cat > "${SCRIPT_DIR}/build/termux-shim/sitecustomize.py" <<'EOSHIM'
import platform
_uname = platform.uname
def uname():
    u = _uname()
    return u._replace(system="Linux") if u.system == "Android" else u
platform.uname = uname
EOSHIM
    export PYTHONPATH="${SCRIPT_DIR}/build/termux-shim${PYTHONPATH:+:${PYTHONPATH}}"
fi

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
if [[ "${TERMUX}" == 1 ]]; then
    cat >> "${MOZCONFIG}" <<EOC
ac_add_options --target=aarch64-unknown-linux-android24
ac_add_options --with-android-ndk=${FAKE_NDK}
ac_add_options --with-android-toolchain=${NDK_TC}
ac_add_options --with-android-lldb-server=${PREFIX}/bin/true
EOC
fi

cd "${SM_DIR}"
if [[ "${CONFIGURE_ONLY:-0}" == 1 ]]; then
    echo "=== mach configure (CONFIGURE_ONLY) ==="
    ./mach --no-interactive configure
    exit
fi
echo "=== mach build ==="
./mach --no-interactive build

echo "=== verify ==="
for f in dist/bin/js js/src/build/libjs_static.a; do
    [[ -f "${OBJ}/${f}" ]] || { echo "missing ${OBJ}/${f}" >&2; fail=1; continue; }
    echo "ok: ${OBJ}/${f}"
done
[[ -z "${fail:-}" ]] || exit 1
"${OBJ}/dist/bin/js" -e 'print("SpiderMonkey " + (1 + 1))'
