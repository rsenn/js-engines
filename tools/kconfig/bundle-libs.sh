#!/bin/bash
# bundle-libs.sh [-n] [--sysroot DIR] MODULE.so... - make installed native modules independent of the build sysroot.
#
# A module built against an old Debian sysroot (clang-debian-bullseye) NEEDs libraries that only the sysroot has
# (libssl.so.1.1, libffi.so.7) and carries the sysroot's lib directory as RUNPATH. Run on a newer host that RUNPATH makes
# the loader take the sysroot's libdl.so.2/libpthread.so.0 (GLIBC_PRIVATE symbol errors) instead of the host's, and the
# missing libraries are not found. This copies every NEEDED library the host loader cannot supply (ldconfig -p) from the
# sysroot next to the module (recursively), never the glibc family, and sets RUNPATH of the copies to $ORIGIN and
# that of the module to $ORIGIN plus its RUNPATH entries outside the sysroot (an OpenCV stage stays reachable). Modules of another architecture than the host are left alone. Safe to run again.
#   -n               list what would be copied and patched
#   --sysroot DIR    where the libraries come from (default: $SYSROOT, else every ${DEBIAN_SYSROOT_DIR:-/opt}/debian-*)
set -u
dry=0; sysroot=${SYSROOT:-}
while [ $# -gt 0 ]; do
  case $1 in -n) dry=1 ;; --sysroot) sysroot=${2:?--sysroot DIR}; shift ;; *) break ;; esac
  shift
done
[ $# -gt 0 ] || { echo "usage: bundle-libs.sh [-n] [--sysroot DIR] MODULE.so..." >&2; exit 2; }
command -v patchelf >/dev/null || { echo "bundle-libs: patchelf is needed" >&2; exit 1; }

hostm=$(uname -m)
host=$( { /sbin/ldconfig -p 2>/dev/null || ldconfig -p 2>/dev/null; } | awk '/x86-64|AArch64/ { print $1 }' | sort -u)
needed()  { readelf -d "$1" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'; }
runpath() { readelf -d "$1" 2>/dev/null | sed -n 's/.*(R\(UN\)\{0,1\}PATH).*\[\(.*\)\]/\2/p'; }
samearch() {
  local m; m=$(readelf -h "$1" 2>/dev/null | sed -n 's/.*Machine: *//p')
  case $hostm:$m in x86_64:*X86-64*|aarch64:*AArch64*) return 0 ;; esac; return 1
}
glibc() { case $1 in libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|librt.so.*|libutil.so.*|libresolv.so.*|libnsl.so.*|libgcc_s.so.*|libstdc++.so.*|ld-linux*|libquickjs.so*) return 0 ;; esac; return 1; }

copied=0; patched=0
sysroots=(${DEBIAN_SYSROOT_DIR:-/opt}/debian-*)
for m in "$@"; do
  [ -f "$m" ] || { echo "bundle-libs: $m: no such file" >&2; continue; }
  samearch "$m" || { echo "bundle-libs: $m: not a $hostm module, skipped"; continue; }
  dir=$(dirname "$m"); rp=$(runpath "$m")
  # the sysroots to take libraries from, and the RUNPATH entries that are not one of them (kept)
  srs=(); [ -n "$sysroot" ] && srs=("$sysroot") || srs=("${sysroots[@]}")
  keep=(); inroot=0
  for p in ${rp//:/ }; do
    isroot=0; for r in "${srs[@]}"; do case $p in "$r"/*) isroot=1 ;; esac; done
    [ "$isroot" = 1 ] && inroot=1 || keep+=("$p")
  done
  mk_rpath=$inroot
  queue=("$m")
  while [ ${#queue[@]} -gt 0 ]; do
    f=${queue[0]}; queue=("${queue[@]:1}")
    for l in $(needed "$f"); do
      glibc "$l" && continue
      [ -e "$dir/$l" ] && continue
      printf '%s\n' "$host" | grep -qx -- "$l" && continue
      found=0; for p in "${keep[@]}"; do [ -e "$p/$l" ] && { found=1; break; }; done
      [ "$found" = 1 ] && continue
      src=
      for r in "${srs[@]}"; do
        for d in "$r/usr/lib/$(gcc -dumpmachine 2>/dev/null)" "$r/usr/lib" "$r/lib"; do [ -e "$d/$l" ] && { src=$d/$l; break 2; }; done
      done
      [ -n "$src" ] || { echo "bundle-libs: $(basename "$m"): $l not found (not on the host, not in the sysroot)" >&2; continue; }
      echo "bundle-libs: $l -> $dir (for $(basename "$m"))"
      if [ "$dry" = 0 ]; then cp -L "$src" "$dir/$l" && chmod 755 "$dir/$l" && patchelf --set-rpath '$ORIGIN' "$dir/$l"; fi
      copied=$((copied+1)); mk_rpath=1
      [ "$dry" = 1 ] || queue+=("$dir/$l")
    done
  done
  if [ "$mk_rpath" = 1 ]; then
    new=$(IFS=:; echo "\$ORIGIN${keep[*]:+:${keep[*]}}")
    echo "bundle-libs: $(basename "$m"): RUNPATH $new (was: ${rp:-none})"
    [ "$dry" = 1 ] || patchelf --set-rpath "$new" "$m"
    patched=$((patched+1))
  fi
done
echo "bundle-libs: $copied libraries copied, $patched modules patched$([ "$dry" = 1 ] && echo ' (dry run)')"
