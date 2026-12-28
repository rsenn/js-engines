#!/bin/sh
# check-options.sh [--strict] [-v] - compare the menu with what the qjs-* projects' cmake accepts.
#
# The menu (Config.in, Config.qjs-projects.in) is a hand-kept copy; the truth is each project's
# CMakeLists.txt and cmake/*.cmake. For every project in the menu this lists
#   STALE      a menu option that no cmake file of that project defines (renamed, removed, invented)
#   unmodelled a switch of the project (option(), cmake_dependent_option(), set(.. CACHE BOOL ..))
#              that the menu offers neither per project nor as a global symbol
#   dynamic    a name built at configure time (MODULE_${_mod}), which this check cannot match
# for the global symbols of Config.in
#   STALE      a symbol that no listed project and no canonical cmake file defines
#   pending    defined only in the canonical cmake copy, i.e. not synced into any project yet
# and for the engines and wrappers of Config.engines.in
#   STALE      a build-<e>.sh or qjs-api-wrap/<e>.mk that is missing, an environment variable the script does
#              not read, a make variable the wrapper does not assign (or a missing check target)
# -v also lists unmodelled settings (CACHE STRING/PATH/FILEPATH: paths, URLs, flags).
# Projects that `depends on MENU_BLACKLISTED` in the menu are skipped. A missing project directory is STALE. Exit status 1 when anything is STALE; --strict also
# fails on unmodelled switches. Variables defined by an include() of a file outside
# CMakeLists.txt and cmake/ are not seen.
#
# QJS_SRC    (default ~/Sources) holds the qjs-<name> directories
# QJS_CANON  (default ~/Sources/rsenn/skills/quickjs-native-bindings/cmake) canonical cmake files
# tools/kconfig/check-options.ignore: lines "<qjs-name|*> NAME  # reason" silence a finding.

set -u
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
src=${QJS_SRC:-$HOME/Sources}
canon=${QJS_CANON:-$HOME/Sources/rsenn/skills/quickjs-native-bindings/cmake}
menu=$top/Config.qjs-projects.in
glob=$top/Config.in
ign=$here/check-options.ignore
strict=0; verbose=0
for a in "$@"; do
  case $a in --strict) strict=1;; -v) verbose=1;; *) echo "usage: $0 [--strict] [-v]" >&2; exit 2;; esac
done

# "NAME KIND" per variable the cmake files of the given directories define, KIND = switch|setting|dynamic
cmake_vars() {
  _files=
  for d in "$@"; do for f in "$d/CMakeLists.txt" "$d"/cmake/*.cmake "$d"/*.cmake; do [ -f "$f" ] && _files="$_files $f"; done; done
  # one awk run over all files; the statement state is reset at the start of each file, so an unbalanced
  # construct in one file cannot swallow the definitions in the next
  awk '
    function emit(n, k) {
      if (n ~ /^[A-Za-z_][A-Za-z0-9_]*$/) print n, k
      else if (n ~ /\$\{/) print n, "dynamic"
    }
    FNR == 1 { buf = ""; depth = 0 }
    { l = $0; sub(/#.*/, "", l); gsub(/"[^"]*"/, "\"\"", l)
      buf = buf " " l
      o = l; c = l; depth += gsub(/\(/, "", o) - gsub(/\)/, "", c)
      if (depth > 0) next
      depth = 0
      if (match(buf, /^[ \t]*(option|cmake_dependent_option)[ \t]*\([ \t]*[^ \t)]+/)) {
        s = substr(buf, RSTART, RLENGTH); sub(/.*\([ \t]*/, "", s); emit(s, "switch")
      } else if (buf ~ /^[ \t]*set[ \t]*\(/ && buf ~ /CACHE/) {
        s = buf; sub(/^[ \t]*set[ \t]*\([ \t]*/, "", s); sub(/[ \t].*/, "", s)
        t = buf; sub(/.*CACHE[ \t]+/, "", t); sub(/[ \t].*/, "", t)
        emit(s, t == "BOOL" ? "switch" : "setting")
      }
      buf = "" }' $_files | sort -u
}

ignored() {  # ignored PROJECT NAME
  [ -f "$ign" ] || return 1
  awk -v p="$1" -v n="$2" '{ sub(/#.*/, "") } ($1 == p || $1 == "*") && $2 == n { f = 1 } END { exit !f }' "$ign"
}

menu_items=$(awk '
  /^config PROJ_[a-z0-9]+$/ { sub(/^config PROJ_/, ""); print $0 }
  /^config PROJ_[a-z0-9]+__/ { s = $2; sub(/^PROJ_/, "", s); split(s, a, "__"); if (a[2] != "SOURCE_DIR") print a[1], a[2] }' "$menu")
# projects that depend on MENU_BLACKLISTED are switched off for now: not checked
blacklisted=$(awk '/^config / { cur = $2 } /depends on MENU_BLACKLISTED/ && cur ~ /^PROJ_[a-z0-9]+$/ { print substr(cur, 6) }' "$menu")
menu_items=$(printf '%s\n' "$menu_items" | awk -v bl="$blacklisted" 'BEGIN { n = split(bl, a, "\n"); for (i = 1; i <= n; i++) skip[a[i]] = 1 } !($1 in skip)')
projects=$(printf '%s\n' "$menu_items" | awk 'NF == 1')
globals=$(awk '/^config / { n = $2; if (n ~ /^(PROJ_|NEED_|MENU_|DRIVER_)/) next; sub(/__.*/, "", n); print n }' "$glob" | sort -u)

bad=0; unm=0; pend=0; allvars=
for p in $projects; do
  dir=$src/qjs-$p
  echo "qjs-$p"
  if [ ! -d "$dir" ]; then echo "  STALE      project directory $dir is missing"; bad=$((bad + 1)); continue; fi
  vars=$(cmake_vars "$dir"); allvars="$allvars
$vars"
  names=$(printf '%s\n' "$vars" | awk '{ print $1 }')
  mine=$(printf '%s\n' "$menu_items" | awk -v p="$p" 'NF == 2 && $1 == p { print $2 }' | sort -u)
  for v in $mine; do
    ignored "qjs-$p" "$v" && continue
    printf '%s\n' "$names" | grep -qx "$v" && continue
    # a name made at configure time (MODULE_${_u}) covers every menu name that starts with its fixed part
    printf '%s\n' "$vars" | awk -v v="$v" '$2 == "dynamic" { n = $1; sub(/\$\{.*/, "", n); if (n != "" && index(v, n) == 1) f = 1 } END { exit !f }' && continue
    { echo "  STALE      $v: in the menu, not defined by the project's cmake"; bad=$((bad + 1)); }
  done
  printf '%s\n' "$vars" | while read -r v k; do
    [ -n "$v" ] || continue
    ignored "qjs-$p" "$v" && continue
    printf '%s\n%s\n' "$mine" "$globals" | grep -qx "$v" && continue
    case $k in
      switch)  echo "  unmodelled $v" ;;
      dynamic) echo "  dynamic    $v" ;;
      *)       [ "$verbose" = 1 ] && echo "  setting    $v" ;;
    esac
  done > "${TMPDIR:-/tmp}/check-options.$$"
  cat "${TMPDIR:-/tmp}/check-options.$$"
  unm=$((unm + $(grep -c '^  unmodelled' "${TMPDIR:-/tmp}/check-options.$$")))
  rm -f "${TMPDIR:-/tmp}/check-options.$$"
done

echo "global (Config.in)"
allnames=$(printf '%s\n' "$allvars" | awk 'NF { print $1 }' | sort -u)
canonnames=$(cmake_vars "$canon" | awk '{ print $1 }')
for v in $globals; do
  ignored '*' "$v" && continue
  if printf '%s\n' "$allnames" | grep -qx "$v"; then continue
  elif printf '%s\n' "$canonnames" | grep -qx "$v"; then echo "  pending    $v: only in the canonical cmake copy, not in any project yet"; pend=$((pend + 1))
  else echo "  STALE      $v: no listed project and no canonical cmake file defines it"; bad=$((bad + 1)); fi
done

echo "engines (build-*.sh) and wrappers (qjs-api-wrap/*.mk)"
engmenu=$top/Config.engines.in
reads() {  # reads FILE VAR: the script uses $VAR or ${VAR...}
  grep -Eq "[$][{]?$2([^A-Za-z0-9_]|\$)" "$1"
}
sets() {  # sets FILE VAR: the makefile assigns VAR
  grep -Eq "^$2[[:space:]]*[:?+]?=" "$1"
}
eng_items=$(awk '/^config ENG_[a-z0-9]+(__[A-Z0-9_]+)?$/ { s = $2; sub(/^ENG_/, "", s); n = split(s, a, "__"); if (n == 1) print a[1]; else print a[1], a[2] }' "$engmenu")
for e in $(printf '%s\n' "$eng_items" | awk 'NF == 1'); do
  s=$top/build-$e.sh
  if [ ! -f "$s" ]; then echo "  STALE      engine $e: $s is missing"; bad=$((bad + 1)); continue; fi
  reads "$s" JOBS || { echo "  STALE      engine $e: build-$e.sh does not read JOBS (DRIVER_JOBS)"; bad=$((bad + 1)); }
  for v in $(printf '%s\n' "$eng_items" | awk -v e="$e" 'NF == 2 && $1 == e { print $2 }'); do
    ignored "engine-$e" "$v" && continue
    reads "$s" "$v" || { echo "  STALE      engine $e: $v is in the menu, build-$e.sh does not read it"; bad=$((bad + 1)); }
  done
done
wrap_items=$(awk '/^config WRAP_[a-z0-9]+(__[A-Z0-9_]+)?$/ { s = $2; sub(/^WRAP_/, "", s); n = split(s, a, "__"); if (n == 1) print a[1]; else print a[1], a[2] }' "$engmenu")
for e in $(printf '%s\n' "$wrap_items" | awk 'NF == 1'); do
  m=$top/qjs-api-wrap/$e.mk
  if [ ! -f "$m" ]; then echo "  STALE      wrapper $e: $m is missing"; bad=$((bad + 1)); continue; fi
  for v in $(printf '%s\n' "$wrap_items" | awk -v e="$e" 'NF == 2 && $1 == e { print $2 }'); do
    ignored "wrap-$e" "$v" && continue
    if [ "$v" = CHECK ]; then grep -q '^check:' "$m" || { echo "  STALE      wrapper $e: $m has no check target"; bad=$((bad + 1)); }
    else sets "$m" "$v" || { echo "  STALE      wrapper $e: $v is in the menu, $e.mk does not assign it"; bad=$((bad + 1)); }; fi
  done
  # the engine directory knob the wrapper receives (config2cmake.sh: BUILD -> JSC, OUT -> V8OUT, OBJ -> SMOBJ)
  case $e in jsc) ev=BUILD; mv=JSC ;; v8) ev=OUT; mv=V8OUT ;; spidermonkey) ev=OBJ; mv=SMOBJ ;; txiki) ev=BUILD; mv=TXBUILD ;; *) ev=; mv= ;; esac
  if [ -n "$mv" ]; then
    sets "$m" "$mv" || { echo "  STALE      wrapper $e: $e.mk does not assign $mv, where the engine's $ev goes"; bad=$((bad + 1)); }
    reads "$top/build-$e.sh" "$ev" || { echo "  STALE      engine $e: build-$e.sh does not read $ev"; bad=$((bad + 1)); }
  fi
done

# the installable runners (INST_<e>): install-engine.sh must know the engine and the variables
inst=$top/tools/kconfig/install-engine.sh
for e in $(awk '/^config INST_[a-z0-9]+$/ { sub(/^INST_/, "", $2); print $2 }' "$engmenu"); do
  grep -Eq "^[[:space:]]*(spidermonkey|v8[|]jsc|$e)[)|]" "$inst" || { echo "  STALE      install $e: install-engine.sh has no case for it"; bad=$((bad + 1)); }
done
for v in NAME STRIP; do
  reads "$inst" "$v" || grep -q "$v=" "$inst" || { echo "  STALE      install: install-engine.sh does not handle $v"; bad=$((bad + 1)); }
done

echo "---"
echo "$bad stale, $pend pending, $unm unmodelled switches"
[ "$bad" -gt 0 ] && exit 1
[ "$strict" = 1 ] && [ "$unm" -gt 0 ] && exit 1
exit 0
