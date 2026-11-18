#!/usr/bin/env bash
# Which QuickJS C API functions do built binding modules import, and how many of
# them do the compat shims already export?  Exact (from the binaries), not a grep.
#   tools/qjs-symbol-audit.sh [-d MODDIR] [-q QUICKJS_SRC] [mod...]   (default modules: the six below)
# Inline functions of quickjs.h (JS_NewInt32, JS_ToCString, ...) do not show up:
# only what the linker must resolve is listed.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MODDIR=/usr/local/lib/x86_64-linux-gnu/quickjs
QJS="$HOME/Sources/quickjs"
while getopts d:q: o; do case $o in d) MODDIR=$OPTARG;; q) QJS=$OPTARG;; *) exit 2;; esac; done
shift $((OPTIND - 1))
MODS=("$@"); [[ ${#MODS[@]} -gt 0 ]] || MODS=(labsound stk lws opencv sndobj portmidi)
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

sym='^(JS_|js_|__JS_)'
# exported by the shims: the SpiderMonkey PoC library and the N-API addon (build with make first)
for f in "$HERE/build/poc/libqjs-sm.so" "$HERE/build/qjs-api-wrap/point.node"; do
    [[ -f $f ]] && nm -D --defined-only "$f" | awk '$2 ~ /[TW]/ {print $3}'
done | grep -E "$sym" | sort -u > "$T/impl"
grep -ohE '\b(JS_|js_|__JS_)[A-Za-z0-9_]+' "$QJS/quickjs.h" "$QJS/cutils.h" 2>/dev/null | sort -u > "$T/public"

: > "$T/all"
printf '%-10s %5s %8s\n' module uses missing
for m in "${MODS[@]}"; do
    nm -D --undefined-only "$MODDIR/$m.so" | awk '{print $NF}' | sed 's/@.*//' | grep -E "$sym" | sort -u > "$T/$m"
    grep -xFf "$T/public" "$T/$m" > "$T/$m.pub" || true
    printf '%-10s %5d %8d\n' "$m" "$(wc -l < "$T/$m.pub")" "$(comm -23 "$T/$m.pub" "$T/impl" | wc -l)"
    cat "$T/$m.pub" >> "$T/all"
done
echo
echo "union: $(sort -u "$T/all" | wc -l) public functions, $(sort -u "$T/all" | comm -23 - "$T/impl" | wc -l) not exported by the shims"
echo "not in quickjs.h/cutils.h (other libs): $(for m in "${MODS[@]}"; do grep -vxFf "$T/public" "$T/$m" || true; done | sort -u | tr '\n' ' ')"
echo
echo "missing, by number of modules using them:"
sort "$T/all" | uniq -c | sort -rn | awk '{print $2" "$1}' | while read -r s n; do
    grep -qxF "$s" "$T/impl" || echo "$n $s"
done | awk '{a[$1]=a[$1]" "$2} END{for(n in a) print n": "a[n]}' | sort -rn
