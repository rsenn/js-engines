#!/bin/bash
# toolchains.sh list | show | gen ID [OUTFILE] | gen-all | env ID - find the cross compilers and sysroots on this machine and
# write a cmake toolchain file for one of them.
#
#   list           one line per toolchain found: ID, KIND, TRIPLE, COMPILER, SYSROOT (tab separated, - for none)
#   show           list as an aligned table: ID, KIND, TRIPLE, SYSROOT, COMPILER; on a terminal no line wraps: COMPILER
#                  is left out when the table is too wide, and what is still too long is cut
#   gen ID [FILE]  write the cmake toolchain file of ID (default build/toolchains/ID.cmake), print its path
#   gen-all        write the files of every detected toolchain (with the clang compiler and pkg-config wrappers)
#   env ID         print shell assignments (TOOLCHAIN=, PKG_CONFIG=, prefix=, builddir=) for `make stack`
#
# Kinds and what is searched:
#   gcc    <triple>-gcc in PATH; without <triple>-gcc the newest <triple>-gcc-N is taken; the native ones (the host's, and i686 on x86_64 with
#          /usr/lib/i386-linux-gnu) have no sysroot and no find root; else sysroot = first of /usr/T/sysroot /opt/T/sysroot /usr/T /opt/T with include/ or usr/lib, used as CMAKE_FIND_ROOT_PATH (aarch64-linux-gnu, i686-linux-gnu, mingw-w64, diet, musl)
#   clang  a sysroot directory (SYSROOTS, default ~/sysroots/*, and /opt/debian-* (or $DEBIAN_SYSROOT_DIR/debian-*) from tools/sysroot/debian-sysroot.sh) with usr/lib, built with the host clang --target and lld;
#          the triple comes from usr/lib/<triple>/ (the Pi copy of tools/sysroot/sysroot.sh)
#   ndk    Android NDKs with build/cmake/android.toolchain.cmake (r18+; NDK_DIRS, default /opt/*ndk*, SDK ndk/*, $ANDROID_NDK_HOME); older ones (r6b, r10e, r11c here) have no cmake toolchain and are skipped: one entry per ABI at API ANDROID_API (24)
#   emscripten  $EMSDK, /opt/emsdk: Emscripten.cmake
#   wasi   WASI_SDK (default /opt/wasi-sdk): wasi-sdk-p1.cmake (preview 1, the default) and the others
#   musl   musl-gcc in PATH (host architecture, static)
# The host's clang is not listed on its own.
#
# Not detected (no way to tell): a Termux sysroot is bionic and needs an NDK compiler; use the `ndk` entries with
# CMAKE_FIND_ROOT_PATH of that sysroot (see the remote-targets skill, cfg-termux). CROSS_FIND_ROOT (DRIVER_FIND_ROOT in the menu) is appended to the
# find roots of the gcc and clang toolchain files.

set -u
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
outdir=${TOOLCHAIN_DIR:-$top/build/toolchains}
host=$(gcc -dumpmachine 2>/dev/null || echo x86_64-linux-gnu)
api=${ANDROID_API:-24}
sysroots=${SYSROOTS:-$HOME/sysroots}

# built and run on this machine: the host itself, and 32 bit x86 when its multiarch libraries are there
native() { [ "$1" = "$host" ] || { [ "$1" = i686-linux-gnu ] && [ "${host%%-*}" = x86_64 ] && [ -d /usr/lib/i386-linux-gnu ]; }; }

# the unversioned gcc of every triple, else its newest versioned one
gccs() {
  { ls /usr/bin/*-gcc /usr/local/bin/*-gcc 2>/dev/null
    ls /usr/bin/*-linux-gnu*-gcc-[0-9]* /usr/local/bin/*-linux-gnu*-gcc-[0-9]* 2>/dev/null | sort -rV
  } | awk '{ t = $0; sub(/.*\//, "", t); sub(/-gcc(-[0-9.]+)?$/, "", t) } !seen[t]++'
}

row() { printf '%s\t%s\t%s\t%s\t%s\n' "$@"; }

list() {
  # gcc cross compilers
  for c in $(gccs); do
    [ -x "$c" ] || continue
    t=$(basename "$c"); t=${t%-gcc*}
    case $t in *-posix|*-win32|"") continue ;; esac
    case $t in *-*) ;; *) continue ;; esac
    sr=-
    for d in /usr/$t/sysroot /opt/$t/sysroot /usr/$t /opt/$t; do [ -d "$d/include" ] || [ -d "$d/usr/include" ] || [ -d "$d/usr/lib" ] && { sr=$d; break; }; done
    ! native "$t" || sr=-
    row "$t" gcc "$t" "$c" "$sr"
  done | sort -u
  # clang against a sysroot copy
  if type clang >/dev/null 2>&1 && type ld.lld >/dev/null 2>&1; then
    for s in "$sysroots"/*/ /opt/debian-*/ "${DEBIAN_SYSROOT_DIR:-/opt}"/debian-*/; do
      s=${s%/}; [ -d "$s/usr/lib" ] || continue
      t=$(ls "$s/usr/lib" 2>/dev/null | grep -E -- '-linux-gnu(eabihf)?$' | head -1)
      [ -n "$t" ] || continue
      row "clang-$(basename "$s")" clang "$t" "$(command -v clang)" "$s"
    done | awk '!seen[$0]++'
  fi
  # android NDKs
  for n in ${ANDROID_NDK_HOME:-} ${NDK_DIRS:-/opt/*ndk* /opt/*/ndk/* /opt/*/Sdk/ndk/* ${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/ndk/*} $HOME/Android/Sdk/ndk/*}; do
    [ -f "$n/build/cmake/android.toolchain.cmake" ] || continue
    v=$(basename "$n"); v=${v#android-ndk-}
    for abi in arm64-v8a armeabi-v7a x86_64 x86; do
      row "ndk-$v-$abi" ndk "$abi" "$n/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" "$n"
    done
  done
  # emscripten
  for e in ${EMSDK:-} /opt/emsdk; do
    f=$e/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake
    [ -f "$f" ] && { row emscripten emscripten wasm32-emscripten "$e/upstream/emscripten/emcc" "$e"; break; }
  done
  # wasi-sdk
  w=${WASI_SDK:-/opt/wasi-sdk}
  if [ -f "$w/share/cmake/wasi-sdk-p1.cmake" ]; then
    row wasi wasi wasm32-wasip1 "$w/bin/clang" "$w"
  fi
  # musl
  type musl-gcc >/dev/null 2>&1 && row musl-gcc musl "$(uname -m)-linux-musl" "$(command -v musl-gcc)" -
  return 0
}

field() { list | awk -F'\t' -v id="$1" -v n="$2" '$1 == id { print $n; exit }'; }

gen() {
  id=$1; kind=$(field "$id" 2); triple=$(field "$id" 3); cc=$(field "$id" 4); sr=$(field "$id" 5)
  [ -n "$kind" ] || { echo "toolchains.sh: unknown toolchain '$id' (toolchains.sh list)" >&2; return 1; }
  out=${2:-$outdir/$id.cmake}
  mkdir -p "$(dirname "$out")" || return 1
  case $kind in
    gcc)
      arch=${triple%%-*}; os=Linux
      case $triple in *mingw*) os=Windows ;; esac
      # g++ with the same prefix and version suffix as gcc
      cxx=${cc%-gcc*}-g++${cc##*-gcc}
      if [ ! -x "$cxx" ]; then
        # only g++-N installed: N is the version the gcc link points to
        real=$(readlink -f "$cc")
        [ -x "${cc%-gcc*}-g++${real##*-gcc}" ] && cxx=${cc%-gcc*}-g++${real##*-gcc}
      fi
      if native "$triple"; then
        { if [ "$triple" != "$host" ]; then
            echo "set(CMAKE_SYSTEM_NAME Linux)"
            echo "set(CMAKE_SYSTEM_PROCESSOR $arch)"
            echo "set(CMAKE_LIBRARY_ARCHITECTURE i386-linux-gnu)"
          fi
          echo "set(CMAKE_C_COMPILER $cc)"
          # named even when missing: cmake must not fall back to the g++ of another architecture
          echo "set(CMAKE_CXX_COMPILER $cxx)"
          # a 32 bit gcc links with the 64 bit ld, which cannot load the compiler's 32 bit LTO plugin
          if [ "$triple" != "$host" ] && [ "$(od -An -j4 -N1 -tu1 "$(readlink -f "$cc")" | tr -d ' ')" = 1 ]; then
            for k in EXE SHARED MODULE; do echo "set(CMAKE_${k}_LINKER_FLAGS_INIT \"-fno-use-linker-plugin\")"; done
          fi
          [ -z "${CROSS_FIND_ROOT:-}" ] || echo "list(APPEND CMAKE_PREFIX_PATH $CROSS_FIND_ROOT)"
        } >"$out"
        echo "$out"; return
      fi
      { echo "set(CMAKE_SYSTEM_NAME $os)"
        echo "set(CMAKE_SYSTEM_PROCESSOR $arch)"
        echo "set(CMAKE_C_COMPILER $cc)"
        [ -x "$cxx" ] && echo "set(CMAKE_CXX_COMPILER $cxx)"
        [ "$os" = Windows ] && [ -x "${cc%-gcc}-windres" ] && echo "set(CMAKE_RC_COMPILER ${cc%-gcc}-windres)"
        [ "$sr" != - ] && echo "set(CMAKE_FIND_ROOT_PATH $sr${CROSS_FIND_ROOT:+;$CROSS_FIND_ROOT})"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)"
      } >"$out" ;;
    clang)
      arch=${triple%%-*}
      { echo "set(CMAKE_SYSTEM_NAME Linux)"
        echo "set(CMAKE_SYSTEM_PROCESSOR $arch)"
        echo "set(CMAKE_SYSROOT $sr)"
        # nested builds (autoconf, a sub-cmake) take only the compiler path: wrappers carry target, sysroot, gcc install and lld
        gi=$(ls -d "$sr"/usr/lib/gcc/*/[0-9]* 2>/dev/null | sort -V | tail -1)
        wd=$(dirname "$out")
        for pair in "clang:$id-cc" "clang++:$id-c++"; do
          { echo '#!/bin/sh'
            echo "exec ${pair%%:*} --target=$triple --sysroot=$sr${gi:+ --gcc-install-dir=$gi} -fuse-ld=lld -Wno-unused-command-line-argument \"\$@\""
          } >"$wd/${pair#*:}"
          chmod +x "$wd/${pair#*:}"
        done
        echo "set(CMAKE_C_COMPILER $wd/$id-cc)"
        echo "set(CMAKE_CXX_COMPILER $wd/$id-c++)"
        echo "set(CMAKE_C_COMPILER_TARGET $triple)"
        echo "set(CMAKE_CXX_COMPILER_TARGET $triple)"
        # the sysroot'"'"'s own libstdc++ headers and crt files, not the host gcc'"'"'s
        if [ -n "$gi" ]; then
          echo "set(CMAKE_C_FLAGS_INIT \"--gcc-install-dir=$gi\")"
          echo "set(CMAKE_CXX_FLAGS_INIT \"--gcc-install-dir=$gi\")"
        fi
        for k in EXE SHARED MODULE; do echo "set(CMAKE_${k}_LINKER_FLAGS_INIT \"-fuse-ld=lld\")"; done
        echo "set(CMAKE_FIND_ROOT_PATH $sr${CROSS_FIND_ROOT:+;$CROSS_FIND_ROOT})"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)"
        echo "set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)"
      } >"$out" ;;
    ndk)
      { echo "set(ANDROID_ABI $triple)"
        echo "set(ANDROID_PLATFORM android-$api)"
        echo "set(ANDROID_STL c++_shared)"
        echo "include($sr/build/cmake/android.toolchain.cmake)"
      } >"$out" ;;
    emscripten)
      echo "include($sr/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake)" >"$out" ;;
    wasi)
      echo "include($sr/share/cmake/wasi-sdk-p1.cmake)" >"$out" ;;
    musl)
      { echo "set(CMAKE_SYSTEM_NAME Linux)"
        echo "set(CMAKE_C_COMPILER $cc)"
        echo "set(CMAKE_EXE_LINKER_FLAGS_INIT \"-static\")"
      } >"$out" ;;
  esac
  echo "$out"
}

# shell assignments for stack.sh: the toolchain file, a pkg-config that looks into the sysroot, the build directory,
# and for clang: ENGINE_SYSROOT, ENGINE_TARGET, ENGINE_CC, ENGINE_CXX (the engine builds of a cross target)
envs() {
  id=$1; kind=$(field "$id" 2); triple=$(field "$id" 3); sr=$(field "$id" 5)
  [ -n "$kind" ] || { echo "toolchains.sh: unknown toolchain '$id'" >&2; return 1; }
  f=$(gen "$id") || return 1
  echo "TOOLCHAIN=$f"
  echo "builddir=build/$id"
  case $kind in
    clang)
      pc=$(dirname "$f")/$id-pkg-config
      { echo '#!/bin/sh'
        echo "PKG_CONFIG_SYSROOT_DIR=$sr"
        echo "PKG_CONFIG_LIBDIR=$sr/usr/lib/$triple/pkgconfig:$sr/usr/lib/pkgconfig:$sr/usr/share/pkgconfig"
        echo 'unset PKG_CONFIG_PATH'
        echo 'export PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR'
        echo 'exec pkg-config "$@"'
      } >"$pc"; chmod +x "$pc"
      echo "PKG_CONFIG=$pc"
      # what the engine steps of `make stack` need when the target is not this machine: sysroot, triple, the wrapper compilers
      echo "ENGINE_SYSROOT=$sr"
      echo "ENGINE_TARGET=$triple"
      echo "ENGINE_CC=$(dirname "$f")/$id-cc"
      echo "ENGINE_CXX=$(dirname "$f")/$id-c++" ;;
    gcc)
      p=${f%/*}; c=$(field "$id" 4)
      if [ -x "${c%-gcc}-pkg-config" ]; then echo "PKG_CONFIG=${c%-gcc}-pkg-config"; fi ;;
  esac
}

# everything under build/ may be deleted at any time: this puts all toolchain files back
genall() {
  list | cut -f1 | while read -r id; do
    envs "$id" >/dev/null || exit 1
    echo "$outdir/$id.cmake"
  done
}

# the table for people; `list` stays the tab separated form that scripts read
show() {
  tab=$(printf '\t')
  rows=$(list | awk -F'\t' -v OFS='\t' '{ print $1, $2, $3, $5, $4 }')
  table=$(printf '%s\n' "$rows" | column -t -s "$tab")
  if [ ! -t 1 ]; then printf '%s\n' "$table"; return; fi
  exec 3>&1 # inside $( ) fd 1 is a pipe, fd 3 stays the terminal
  cols=$(stty size <&3 2>/dev/null | cut -d' ' -f2)
  [ "${cols:-0}" -gt 0 ] || cols=80
  if printf '%s\n' "$table" | awk -v w="$cols" 'length > w { wide = 1 } END { exit !wide }'; then
    table=$(printf '%s\n' "$rows" | cut -f1-4 | column -t -s "$tab")
  fi
  printf '%s\n' "$table" | cut -c "1-$cols"
}

case ${1:-} in
  list) list ;;
  show) show ;;
  gen-all) genall ;;
  gen) [ $# -ge 2 ] || { echo "usage: $0 gen ID [FILE]" >&2; exit 2; }; shift; gen "$@" ;;
  env) [ $# -ge 2 ] || { echo "usage: $0 env ID" >&2; exit 2; }; envs "$2" ;;
  *) sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
