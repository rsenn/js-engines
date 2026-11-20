#!/bin/sh
# check-options.sh [--strict] [-v] - compare the menu with what the qjs-* projects' cmake accepts.
#
# The menu (Config.in, Config.qjs-projects.in) is a hand-kept copy; the truth is each project's
# CMakeLists.txt and cmake/*.cmake. For every project in the menu this lists
#   STALE      a menu option that no cmake file of that project defines (renamed, removed, invented)
#   unmodelled a switch of the project (option(), cmake_dependent_option(), set(.. CACHE BOOL ..))
#              that the menu offers neither per project nor as a global symbol
#   dynamic    a name built at configure time (MODULE_${_mod}), which this check cannot match
# and for the global symbols of Config.in
#   STALE      a symbol that no listed project and no canonical cmake file defines
#   pending    defined only in the canonical cmake copy, i.e. not synced into any project yet
# -v also lists unmodelled settings (CACHE STRING/PATH/FILEPATH: paths, URLs, flags).
# Projects that `depends on MENU_BLACKLISTED` in the menu are skipped. A missing project directory is STALE. Exit status 1 when anything is STALE; --strict also
# fails on unmodelled switches. Variables defined by an include() of a file outside
# CMakeLists.txt and cmake/ are not seen.
#
# QJS_SRC    (default ~/Sources/quickjs) holds the qjs-<name> directories
# QJS_CANON  (default ~/Sources/rsenn/skills/quickjs-native-bindings/cmake) canonical cmake files
# tools/kconfig/check-options.ignore: lines "<qjs-name|*> NAME  # reason" silence a finding.

set -u
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
src=${QJS_SRC:-$HOME/Sources/quickjs}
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
  for d in "$@"; do for f in "$d/CMakeLists.txt" "$d"/cmake/*.cmake "$d"/*.cmake; do [ -f "$f" ] && cat "$f"; done; done | awk '
    function emit(n, k) {
      if (n ~ /^[A-Za-z_][A-Za-z0-9_]*$/) print n, k
      else if (n ~ /\$\{/) print n, "dynamic"
    }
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
      buf = "" }' | sort -u
}

ignored() {  # ignored PROJECT NAME
  [ -f "$ign" ] || return 1
  awk -v p="$1" -v n="$2" '{ sub(/#.*/, "") } ($1 == p || $1 == "*") && $2 == n { f = 1 } END { exit !f }' "$ign"
}

menu_items=$(awk '
  /^config PROJ_[a-z0-9]+$/ { sub(/^config PROJ_/, ""); print $0 }
  /^config PROJ_[a-z0-9]+__/ { s = $2; sub(/^PROJ_/, "", s); split(s, a, "__"); print a[1], a[2] }' "$menu")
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
    printf '%s\n' "$names" | grep -qx "$v" || { echo "  STALE      $v: in the menu, not defined by the project's cmake"; bad=$((bad + 1)); }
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

echo "---"
echo "$bad stale, $pend pending, $unm unmodelled switches"
[ "$bad" -gt 0 ] && exit 1
[ "$strict" = 1 ] && [ "$unm" -gt 0 ] && exit 1
exit 0
