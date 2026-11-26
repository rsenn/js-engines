#!/bin/bash
# make-bundle.sh NAME ADAPTER_DIR OUT_DIR [--module FILE.so]... [--libs DIR]... [--examples DIR]
#
# Packs SpiderMonkey + the QuickJS adapter + qjs-sm + native QuickJS modules + examples into
# OUT_DIR/NAME/ and OUT_DIR/NAME.tar.gz:
#
#   bin/qjs-sm          the interpreter (plain), bin/run: launcher that sets LD_LIBRARY_PATH and QUICKJS_MODULE_PATH
#   lib/$ADAPTER_SONAME   the adapter (SpiderMonkey inside), named like the library the modules were linked against
#   lib/quickjs/*.so    the native modules
#   lib/ext/            shared libraries the modules need that the target does not have (OpenCV)
#   share/examples/     scripts
#
# ADAPTER_DIR holds libqjs-sm.so (built with SONAME=libquickjs.so.1.4) and qjs-sm, see qjs-api-wrap/spidermonkey.mk.
# STRIP (default llvm-strip) shrinks the adapter, which carries the whole engine.
# ADAPTER_SONAME (default libquickjs.so.1.4) is the file name the adapter gets in lib/: the name qjs-sm lists as NEEDED.
# ADAPTER_ALIAS (default none) is a symlink to it: the name the modules list as NEEDED (`readelf -d MODULE.so`); modules built by
# `make stack` (QuickJS's own library) ask for libquickjs.so while the adapter keeps its SONAME libquickjs.so.1.4.
set -eu
name=$1 adapter=$2 out=$3; shift 3
strip=${STRIP:-llvm-strip}
soname=${ADAPTER_SONAME:-libquickjs.so.1.4}
modules=() libs=() examples=
while [ $# -gt 0 ]; do
  case $1 in
    --module) modules+=("$2"); shift 2 ;;
    --libs) libs+=("$2"); shift 2 ;;
    --examples) examples=$2; shift 2 ;;
    *) echo "make-bundle.sh: unknown $1" >&2; exit 1 ;;
  esac
done
d=$out/$name
rm -rf "$d"; mkdir -p "$d/bin" "$d/lib/quickjs" "$d/lib/ext" "$d/share/examples"
cp "$adapter/qjs-sm" "$d/bin/qjs-sm"
cp "$adapter/libqjs-sm.so" "$d/lib/$soname"
$strip --strip-unneeded "$d/lib/$soname" "$d/bin/qjs-sm"
[ -z "${ADAPTER_ALIAS:-}" ] || ln -s "$soname" "$d/lib/$ADAPTER_ALIAS"
for m in "${modules[@]}"; do cp "$m" "$d/lib/quickjs/"; $strip --strip-unneeded "$d/lib/quickjs/$(basename "$m")"; done
for l in "${libs[@]}"; do
  # the files the dynamic linker asks for by soname (libX.so.N), symlinks followed
  # Android names have no version (libX.so): then those files are the ones
  set -- "$l"/*.so.*; [ -e "$1" ] || set -- "$l"/*.so
  for f in "$@"; do
    case $(basename "$f") in *.so.*.*) continue ;; esac
    cp -L "$f" "$d/lib/ext/$(basename "$f")"
    $strip --strip-unneeded "$d/lib/ext/$(basename "$f")" 2>/dev/null || true
  done
done
[ -z "$examples" ] || cp "$examples"/*.js "$d/share/examples/"
cat > "$d/bin/run" <<'EOR'
#!/bin/sh
# run SCRIPT [ARGS]: qjs-sm with the bundle's libraries and modules
here=$(cd "$(dirname "$0")/.." && pwd)
LD_LIBRARY_PATH=$here/lib:$here/lib/ext${PREFIX:+:$PREFIX/lib}${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}   # PREFIX: Termux
QUICKJS_MODULE_PATH=$here/lib/quickjs${QUICKJS_MODULE_PATH:+:$QUICKJS_MODULE_PATH}
export LD_LIBRARY_PATH QUICKJS_MODULE_PATH
exec "$here/bin/qjs-sm" "$@"
EOR
chmod +x "$d/bin/run"
tar -C "$out" -czf "$out/$name.tar.gz" "$name"
du -sh "$d" "$out/$name.tar.gz"
