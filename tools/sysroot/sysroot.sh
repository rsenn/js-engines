#!/bin/bash
# sysroot.sh [-n] [--list] TARGET - keep a local copy of a target's headers and libraries.
#
# Cross compiling against a sshfs mount is slow (every header and library lookup is a network round trip), so the
# parts a compiler and linker need are copied once and refreshed with rsync:
#
#   pi       <- ~/mnt/pi-root/usr     (Raspberry Pi OS, aarch64 glibc)   -> $SYSROOT_DIR/pi/usr   + lib -> usr/lib
#   termux   <- ~/mnt/termux/usr      (Termux, aarch64 bionic)           -> $SYSROOT_DIR/termux/usr
#
# Copied: usr/include and usr/lib (libraries, pkg-config files, CMake packages), usr/share/pkgconfig. Left out: what
# no build needs (python, perl, ruby, rust and LLVM/clang libraries, firmware, kernel modules, locales). The Pi copy keeps
# usr/lib/gcc and usr/include/c++ (gcc 10: crt files, libgcc, libstdc++ headers), which clang --sysroot needs.
#
#   -n, --dry-run   show what would be copied and the size, change nothing
#   --list          print the source and the destination, then exit
#   NO_STATIC=1     also leave out *.a (a shared-only cross build)
#
# SYSROOT_DIR  (default ~/sysroots) holds one directory per target; MNT (default ~/mnt) holds the mounts.
# After the copy the symlinks with an absolute target are rewritten to relative ones inside the copy, because
# otherwise they resolve into THIS machine's root (the usual way a cross build links host libraries). Links to files
# that are not copied (/etc/alternatives/...) stay dangling and are counted.
#
# Use the result with: --sysroot=$SYSROOT_DIR/pi, PKG_CONFIG_SYSROOT_DIR=$SYSROOT_DIR/pi,
# PKG_CONFIG_LIBDIR=<sysroot>/usr/lib/aarch64-linux-gnu/pkgconfig:<sysroot>/usr/lib/pkgconfig:<sysroot>/usr/share/pkgconfig

set -u -o pipefail
dry=0; list=0; target=
usage() { sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }
while [ $# -gt 0 ]; do
  case $1 in
    -n|--dry-run) dry=1 ;;
    --list) list=1 ;;
    -h|--help) usage 0 ;;
    -*) usage 2 ;;
    *) target=$1 ;;
  esac
  shift
done
[ -n "$target" ] || usage 2

mnt=${MNT:-$HOME/mnt}
dest=${SYSROOT_DIR:-$HOME/sysroots}/$target
case $target in
  pi)     src=$mnt/pi-root/usr; abs_prefix=; libs=lib/aarch64-linux-gnu ;;
  termux) src=$mnt/termux/usr;  abs_prefix=/data/data/com.termux/files/usr; libs=lib ;;
  *) echo "sysroot.sh: unknown target '$target' (pi, termux)" >&2; exit 2 ;;
esac
echo "sysroot: $src -> $dest/usr"
[ "$list" = 1 ] && exit 0

[ -d "$src/include" ] && [ -d "$src/lib" ] || { echo "sysroot.sh: $src is not mounted (sshfs)" >&2; exit 1; }

excl=(--exclude='/lib/python*' --exclude='/lib/perl*' --exclude='/lib/ruby' --exclude='/lib/firmware'
      --exclude='/lib/modules' --exclude='/lib/locale' --exclude='/lib/node_modules' --exclude='/lib/jvm' --exclude='/lib/llvm-*'
      --exclude='/lib/systemd' --exclude='/lib/udev' --exclude='/lib/git-core' --exclude='/lib/dri' --exclude='/lib/tcl*'
      --exclude='/lib/libreoffice' --exclude='/lib/rustlib' --exclude='/lib/clang' --exclude='/lib/libLLVM*'
      --exclude='/lib/librustc_driver*' --exclude='/lib/libclang-cpp*' --exclude='/lib/*/libLLVM*' --exclude='/lib/*/dri' --exclude='/lib/*/openblas*' --exclude='/lib/*/librustc_driver*' --exclude='/lib/*/libclang-cpp*' --exclude='/lib/x86_64-linux-gnu' --exclude='/lib/cmake/Qt*' --exclude='*.pyc' --exclude='__pycache__'
      --exclude='/include/python*' --exclude='/include/perl*')
# Termux builds with the NDK, which brings its own C++ headers and runtime
[ "$target" = termux ] && excl+=(--exclude='/lib/gcc' --exclude='/include/c++')
[ "${NO_STATIC:-0}" = 1 ] && excl+=(--exclude='*.a')

# usr/share keeps pkgconfig only
rsync_args=(-aH --delete --delete-excluded --info=stats2,progress2 "${excl[@]}"
            --include='/include/***' --include='/lib/***' --include='/share/' --include='/share/pkgconfig/***' --exclude='*')
[ "$dry" = 1 ] && rsync_args+=(-n)

mkdir -p "$dest/usr"
rsync "${rsync_args[@]}" "$src/" "$dest/usr/"; rc=$?
# 24: files vanished, i.e. dangling symlinks of the source that sshfs cannot follow: not an error here
[ "$rc" = 0 ] || [ "$rc" = 24 ] || { echo "sysroot.sh: rsync failed ($rc)" >&2; exit 1; }
[ "$dry" = 1 ] && { echo "sysroot: dry run, nothing changed"; exit 0; }

# the merged-usr links of a Debian root, so absolute /lib/... paths of linker scripts resolve inside the sysroot
if [ "$target" = pi ]; then
  for l in lib bin sbin; do [ -e "$dest/$l" ] || [ -L "$dest/$l" ] || ln -s usr/$l "$dest/$l"; done
fi

# absolute symlinks -> relative, pointing inside the copy
fixed=0; dangling=0
while IFS= read -r -d '' l; do
  t=$(readlink "$l")
  case $t in /*) ;; *) continue ;; esac
  if [ -n "$abs_prefix" ]; then case $t in "$abs_prefix"*) t=/usr${t#"$abs_prefix"} ;; esac; fi
  if [ -e "$dest$t" ] || [ -L "$dest$t" ]; then
    rel=$(realpath -m --no-symlinks --relative-to="$(dirname "$l")" "$dest$t")
    ln -sfn "$rel" "$l"; fixed=$((fixed + 1))
  else
    dangling=$((dangling + 1))
  fi
done < <(find "$dest/usr" -type l -print0)

echo "sysroot: $target done: $(du -sh "$dest" | cut -f1), $fixed absolute links made relative, $dangling left dangling (not copied)"
echo "sysroot: use --sysroot=$dest (see the header of $0)"
