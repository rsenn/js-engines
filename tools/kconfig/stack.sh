#!/bin/bash
# stack.sh [-n] [--build] [--install] [--only LIST] [CONFIG] - configure the projects of .config.
#
# Reads the plan of config2cmake.sh (the .config of the menu, or CONFIG) and, for each enabled
# qjs-* project in menu order, runs from the project's source directory
#
#     <helper> <global -D args> <project -D args>
#
# where <helper> is the `driver configure=` of the plan: a cfg-* function of remote-targets
# (cfg-musl, cfg-mingw64, cfg-termux, ...), or plain `cfg` for the host. The helpers configure into
# build/<host> of the project and print `builddir=...`, which is how --build and --install find it.
#
#   -n, --dry-run   print what would run, change nothing
#   --build         cmake --build each configured project
#   --install       --build, then cmake --install (into the helper's prefix, may need rights)
#   --only a,b      only these projects (names without qjs-)
#
# QJS_SRC  (default ~/Sources/quickjs) holds the qjs-<name> directories
# CFG_SH   colon separated files that define the helpers (default: c-utils/cfg.sh, then
#          shish/cfg-cmake.sh); the first one that defines the helper is used, nothing else. The helper runs in a child bash.
#
# Limits: the -D arguments are split at spaces, so a value with a space (a path) does not work.
# The order is the menu order (modules before the projects that select it); a project's own
# dependencies on an installed copy of another project are not checked. Stops at the first failure.

set -u -o pipefail
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
src=${QJS_SRC:-$HOME/Sources/quickjs}
cfgfiles=${CFG_SH:-$HOME/Sources/c-utils/cfg.sh:$HOME/Sources/shish/cfg-cmake.sh}
dry=0; build=0; install=0; only=; conf=$top/.config

die() { echo "stack.sh: $*" >&2; exit 1; }
usage() { sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
  case $1 in
    -n|--dry-run) dry=1 ;;
    --build) build=1 ;;
    --install) build=1; install=1 ;;
    --only) [ $# -ge 2 ] || usage 2; only=$2; shift ;;
    -h|--help) usage 0 ;;
    -*) usage 2 ;;
    *) conf=$1 ;;
  esac
  shift
done

[ -f "$conf" ] || die "no $conf: run make menuconfig (or make <name>_defconfig) first"
plan=$(sh "$here/config2cmake.sh" "$conf") || die "cannot read $conf"

configure=
for kv in $(printf '%s\n' "$plan" | sed -n 's/^driver //p'); do
  case $kv in configure=*) configure=${kv#configure=} ;; esac
done
helper=${configure:-cfg}
global=$(printf '%s\n' "$plan" | sed -n 's/^global *//p')
projects=$(printf '%s\n' "$plan" | grep '^qjs-' || true)
[ -n "$projects" ] || die "no project is enabled in $conf"

# pick the first file that defines the helper (they define the same names differently)
found=
IFS=: read -ra files <<<"$cfgfiles"
for f in "${files[@]}"; do
  [ -f "$f" ] && grep -Eq "^$helper[[:space:]]*\(\)" "$f" && { found=$f; break; }
done
[ -n "$found" ] || die "helper $helper is not defined in: $cfgfiles"
echo "stack: helper=$helper ($found), source=$src, config=$conf"
[ -n "$global" ] && echo "stack: global $global"

wanted() {  # wanted NAME: in --only, or no --only given
  [ -z "$only" ] && return 0
  case ",$only," in *",${1#qjs-},"*) return 0 ;; esac
  return 1
}

summary=; failed=0
while IFS= read -r line; do
  name=${line%% *}
  [ "$name" = "$line" ] && args= || args=${line#* }
  wanted "$name" || continue
  dir=$src/$name
  echo "=== $name"
  if [ ! -d "$dir" ]; then echo "$name: $dir is missing" >&2; summary="$summary$name: MISSING"$'\n'; failed=1; break; fi
  if [ "$dry" = 1 ]; then
    echo "(cd $dir && $helper $global $args)"
    [ "$build" = 1 ] && echo "(cmake --build <builddir printed by the helper>)"
    [ "$install" = 1 ] && echo "(cmake --install <builddir>)"
    summary="$summary$name: dry run"$'\n'; continue
  fi
  log=$(mktemp)
  set -f; set -- $global $args; set +f
  # a child bash: the helpers use plain variable names (build, host, prefix, ...) and read unset ones, so they
  # must not share a shell with this script
  (cd "$dir" && bash -c 'set -o pipefail; _stk_f=$1; _stk_h=$2; shift 2; . "$_stk_f"; "$_stk_h" "$@"' stack "$found" "$helper" "$@") 2>&1 | tee "$log"
  rc=${PIPESTATUS[0]}
  bd=$(sed -n 's/^builddir=//p' "$log" | tail -1); rm -f "$log"
  if [ "$rc" != 0 ]; then summary="$summary$name: configure FAILED ($rc)"$'\n'; failed=1; break; fi
  st="configured ($bd)"
  if [ "$build" = 1 ]; then
    if [ -z "$bd" ] || [ ! -f "$dir/$bd/CMakeCache.txt" ]; then st="configured, but no build directory found"; failed=1
    elif ! cmake --build "$dir/$bd" -j"$(nproc)"; then st="build FAILED"; failed=1
    elif [ "$install" = 1 ] && ! cmake --install "$dir/$bd"; then st="install FAILED"; failed=1
    else st="built ($bd)"; [ "$install" = 1 ] && st="built, installed ($bd)"; fi
  fi
  summary="$summary$name: $st"$'\n'
  [ "$failed" = 0 ] || break
done <<<"$projects"

echo "--- stack"
printf '%s' "$summary"
exit "$failed"
