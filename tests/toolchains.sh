#!/bin/sh
# every detected toolchain gets its file from `toolchains.sh gen-all`, listed once
set -eu
top=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
ids=$(bash "$top/tools/kconfig/toolchains.sh" list | cut -f1)
[ -z "$(echo "$ids" | sort | uniq -d)" ] || { echo "FAIL: duplicate ids" >&2; exit 1; }
TOOLCHAIN_DIR=$tmp bash "$top/tools/kconfig/toolchains.sh" gen-all >/dev/null
for id in $ids; do
  [ -s "$tmp/$id.cmake" ] || { echo "FAIL: no $id.cmake" >&2; exit 1; }
done
echo "ok: toolchain files"
