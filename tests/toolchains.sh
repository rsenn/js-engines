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
host=$(gcc -dumpmachine)
if [ -x "/usr/bin/$host-gcc" ]; then
  [ -s "$tmp/$host.cmake" ] || { echo "FAIL: native $host not listed" >&2; exit 1; }
  ! grep -q CMAKE_SYSTEM_NAME "$tmp/$host.cmake" || { echo "FAIL: native file cross compiles" >&2; exit 1; }
  mkdir "$tmp/p"; printf 'cmake_minimum_required(VERSION 3.16)\nproject(p C CXX)\n' >"$tmp/p/CMakeLists.txt"
  cmake -S "$tmp/p" -B "$tmp/p/b" -DCMAKE_TOOLCHAIN_FILE="$tmp/$host.cmake" >/dev/null || { echo "FAIL: native configure" >&2; exit 1; }
fi
if [ -d /usr/lib/i386-linux-gnu ] && ids_has=$(echo "$ids" | grep -x i686-linux-gnu) && ls /usr/bin/i686-linux-gnu-g++* >/dev/null 2>&1; then
  mkdir "$tmp/m"; printf 'cmake_minimum_required(VERSION 3.16)\nproject(m C CXX)\nadd_executable(m m.c x.cpp)\n' >"$tmp/m/CMakeLists.txt"
  echo 'int main(void) { return sizeof(void*) != 4; }' >"$tmp/m/m.c"
  printf '#include <string>\nstd::string x("x");\n' >"$tmp/m/x.cpp"
  { cmake -S "$tmp/m" -B "$tmp/m/b" -DCMAKE_TOOLCHAIN_FILE="$tmp/$ids_has.cmake" && cmake --build "$tmp/m/b" && "$tmp/m/b/m"; } >/dev/null ||
    { echo "FAIL: i686 build" >&2; exit 1; }
fi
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
