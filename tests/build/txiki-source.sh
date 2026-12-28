#!/bin/sh
# build-txiki.sh reuses a build directory after SRC changed (stand-in sources, nothing of txiki.js is built)
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

for s in a b; do
  mkdir "$tmp/$s"
  printf 'cmake_minimum_required(VERSION 3.10)\nproject(t NONE)\n' >"$tmp/$s/CMakeLists.txt"
done
for s in a b; do
  if ! out=$(SRC="$tmp/$s" BUILD="$tmp/out" timeout 60 bash "$top/build-txiki.sh" 2>&1); then
    echo "FAIL source $s"; echo "$out"; exit 1
  fi
  echo "ok source $s"
done
