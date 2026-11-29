#!/bin/bash
# relink.sh [-n] SYSROOT - make the absolute symlinks of a sysroot relative.
#
# lld (unlike GNU ld) follows an absolute symlink such as usr/lib/x86_64-linux-gnu/libpthread.so ->
# /lib/x86_64-linux-gnu/libpthread.so.0 on the HOST, so a link against an old Debian sysroot picks the host's
# glibc libraries (pthread_create undefined, wrong versions). Only links whose target exists inside the sysroot are
# rewritten (dev/ -> /proc stays). Needs write access to the tree (debian-sysroot.sh chowns it first).
#   -n   list what would change
set -eu
dry=0; [ "${1:-}" = -n ] && { dry=1; shift; }
sr=${1:?usage: relink.sh [-n] SYSROOT}
sr=$(cd "$sr" && pwd)
n=0
while IFS= read -r -d '' l; do
  t=$(readlink "$l")
  [ -e "$sr$t" ] || [ -L "$sr$t" ] || continue
  rel=$(realpath -m --no-symlinks --relative-to="$(dirname "$l")" "$sr$t")
  n=$((n+1))
  if [ "$dry" = 1 ]; then echo "$l -> $rel"; else ln -sfn "$rel" "$l"; fi
done < <(find "$sr" -xdev -type l -lname '/*' -print0)
echo "relink: $n links ${dry:+would be }rewritten in $sr"
