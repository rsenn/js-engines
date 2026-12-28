#!/bin/sh
# the WASI target drops engines, wrappers and runner installs from the configuration
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
fail=0

for t in HOST WASI; do
  printf '%s\n' MENU_TARGET__$t=y ENG_v8=y WRAP_v8=y INST_v8=y >"$tmp/in"
  make -s -C "$top" defconfig DEFCONFIG="$tmp/in" CONFIG_ENV="srctree=$top BR2_CONFIG=$tmp/$t" >/dev/null 2>&1
  n=$(grep -cE '^(ENG|WRAP|INST)_v8=y' "$tmp/$t")
  case $t:$n in
    HOST:3|WASI:0) echo "ok $t" ;;
    *) echo "FAIL $t: $n of the v8 entries set"; fail=1 ;;
  esac
done
exit $fail
