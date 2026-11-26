#!/bin/bash
# package.sh [--no-build] [--name NAME] [--root SUBDIR] [CONFIG] - build the stack into a staging directory and make a binary tarball.
#
#   1. stack.sh --stage build/package/NAME [CONFIG]   (configure, build, DESTDIR=build/package/NAME cmake --install, so files sit under NAME/<prefix>; skipped with --no-build)
#   2. report the newest GLIBC_x.y and GLIBCXX_/CXXABI_ symbol versions the staged ELF files need
#   3. build/package/NAME.tar.gz (the contents of the staging directory, relative paths) and its sha256
# --root SUBDIR: tar this directory of the staging tree instead of all of it (Termux: data/data/com.termux/files/usr, so the tarball
#   unpacks to bin/ lib/ share/ ... and can go anywhere on the phone). The glibc report only reads ELF files this host's objdump knows.
# NAME defaults to js-engines-<DRIVER_TOOLCHAIN or host triple>-<date>. The glibc a tarball runs on is the highest
# GLIBC_ version of step 2: build against an old sysroot (a bullseye toolchain entry, see TODO 16.x) to keep it low.
# MAX_GLIBC=2.31 makes the script fail when a file needs a newer one.
set -u
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
build=1; name=; conf=; root=.
while [ $# -gt 0 ]; do
  case $1 in
    --no-build) build=0 ;;
    --name) name=$2; shift ;;
    --root) root=$2; shift ;;
    -h|--help) sed -n '2,/^set/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 0 ;;
    *) conf=$1 ;;
  esac
  shift
done
cf=${conf:-$top/.config}
tc=$(sed -n 's/^DRIVER_TOOLCHAIN="\(.*\)"/\1/p' "$cf" 2>/dev/null)
[ -n "$name" ] || name=js-engines-${tc:-$(gcc -dumpmachine)}-$(date +%Y%m%d)
stage=$top/build/package/$name
if [ "$build" = 1 ]; then
  rm -rf "$stage"; mkdir -p "$stage"
  bash "$here/stack.sh" --stage "$stage" ${conf:+"$conf"} || { echo "package: the stack failed, no tarball" >&2; exit 1; }
fi
[ -d "$stage" ] || { echo "package: $stage does not exist (run without --no-build)" >&2; exit 1; }

echo "--- symbol versions needed by $stage"
maxg=$(find "$stage" -type f \( -name '*.so*' -o -perm -u+x \) -print0 | xargs -0 -r objdump -T 2>/dev/null |
  grep -o 'GLIBC_[0-9.]*' | sort -u -V | tail -1)
maxx=$(find "$stage" -type f -name '*.so*' -print0 | xargs -0 -r objdump -T 2>/dev/null |
  grep -o 'GLIBCXX_[0-9.]*' | sort -u -V | tail -1)
echo "newest ${maxg:-none}, ${maxx:-no libstdc++ symbols}"
if [ -n "${MAX_GLIBC:-}" ] && [ -n "$maxg" ] && [ "$(printf '%s\nGLIBC_%s\n' "$maxg" "$MAX_GLIBC" | sort -V | tail -1)" != "GLIBC_$MAX_GLIBC" ]; then
  echo "package: needs $maxg, more than MAX_GLIBC=$MAX_GLIBC" >&2; exit 1
fi
[ -d "$stage/$root" ] || { echo "package: no $root in $stage" >&2; exit 1; }
tar -C "$stage/$root" -czf "$stage.tar.gz" . && (cd "$(dirname "$stage")" && sha256sum "$name.tar.gz" | tee "$name.tar.gz.sha256")
ls -l "$stage.tar.gz"
