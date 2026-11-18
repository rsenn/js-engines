#!/usr/bin/env bash
# Which functions of libquickjs does a prebuilt binding module need, and which of them does an adapter (a shim built
# as qjs-napi.node, or any .so/.node) not export?  Exact (from the binaries): a module's undefined symbols that
# libquickjs defines are precisely what the adapter has to provide.  Inline functions of quickjs.h do not show up.
#   tools/qjs-symbol-audit.sh [-d MODDIR] [-l LIBQUICKJS] [-s ADAPTER] [mod...]
# default modules: stk sndobj portmidi opencv labsound lws
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MODDIR=/usr/local/lib/x86_64-linux-gnu/quickjs
LIBQJS=/usr/local/lib/x86_64-linux-gnu/libquickjs.so.1.4
ADAPTER="$HERE/build/qjs-api-wrap/qjs-napi.node"
while getopts d:l:s: o; do case $o in d) MODDIR=$OPTARG;; l) LIBQJS=$OPTARG;; s) ADAPTER=$OPTARG;; *) exit 2;; esac; done
shift $((OPTIND - 1))
MODS=("$@"); [[ ${#MODS[@]} -gt 0 ]] || MODS=(stk sndobj portmidi opencv labsound lws)
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

nm -D --defined-only "$LIBQJS" | awk '$2 ~ /[TWBDR]/ {print $3}' | sed 's/@.*//' | sort -u > "$T/qjs"
nm -D --defined-only "$ADAPTER" | awk '$2 ~ /[TWBDR]/ {print $3}' | sed 's/@.*//' | sort -u > "$T/impl"

: > "$T/all"
printf '%-10s %6s %8s\n' module needs missing
for m in "${MODS[@]}"; do
    nm -D --undefined-only "$MODDIR/$m.so" | awk '{print $NF}' | sed 's/@.*//' | sort -u | comm -12 - "$T/qjs" > "$T/$m"
    printf '%-10s %6d %8d   %s\n' "$m" "$(wc -l < "$T/$m")" "$(comm -23 "$T/$m" "$T/impl" | wc -l)" "$(comm -23 "$T/$m" "$T/impl" | tr '\n' ' ')"
    cat "$T/$m" >> "$T/all"
done
echo
echo "union: $(sort -u "$T/all" | wc -l) libquickjs functions needed, $(sort -u "$T/all" | comm -23 - "$T/impl" | wc -l) missing in $(basename "$ADAPTER")"
