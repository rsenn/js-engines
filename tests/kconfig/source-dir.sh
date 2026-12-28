#!/bin/sh
# where `make stack` takes the qjs-* sources from: ~/Sources, or PROJ_<p>__SOURCE_DIR (dry runs only)
top=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/home/Sources/qjs-modules" "$tmp/home/own"
touch "$tmp/home/Sources/qjs-modules/CMakeLists.txt" "$tmp/home/own/CMakeLists.txt"
fail=0

check() {  # check NAME EXPECTED-DIR CONFIG-LINE...
  name=$1 want=$2; shift 2
  printf '%s\n' PROJ_modules=y "$@" >"$tmp/config"
  out=$(env -u QJS_SRC HOME="$tmp/home" bash "$top/tools/kconfig/stack.sh" -n "$tmp/config" 2>&1)
  case $out in
    *"(cd $want && "*) echo "ok $name" ;;
    *) echo "FAIL $name: expected $want"; echo "$out"; fail=1 ;;
  esac
  case $out in *-DSOURCE_DIR*) echo "FAIL $name: SOURCE_DIR reached cmake"; fail=1 ;; esac
}

# the helper is looked up even in a dry run
printf 'cfg() { :; }\n' >"$tmp/cfg.sh"
export CFG_SH="$tmp/cfg.sh"
check default "$tmp/home/Sources/qjs-modules" 'PROJ_modules__SOURCE_DIR=""'
check source-dir "$tmp/home/own" 'PROJ_modules__SOURCE_DIR="~/own"'
exit $fail
