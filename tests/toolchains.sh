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

# `show` swaps the last two columns and, on a terminal, never prints a line wider than it
show="bash '$top/tools/kconfig/toolchains.sh' show"
[ "$(sh -c "$show" | wc -l)" = "$(echo "$ids" | wc -l)" ] || { echo "FAIL: show rows" >&2; exit 1; }
for w in 300 100 40; do
  script -qec "stty cols $w; $show" /dev/null | tr -d '\r' >"$tmp/show"
  awk -v w="$w" 'length > w { exit 1 }' "$tmp/show" || { echo "FAIL: wider than $w" >&2; exit 1; }
  case $w in
    300) grep -q '/bin/' "$tmp/show" || { echo "FAIL: no compiler at $w" >&2; exit 1; } ;;
    100) ! grep -q '/bin/' "$tmp/show" || { echo "FAIL: compiler shown at $w" >&2; exit 1; } ;;
  esac
done
echo "ok: toolchain table"
