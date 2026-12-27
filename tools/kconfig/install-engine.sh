#!/bin/bash
# install-engine.sh ENGINE PREFIX [NAME=cmd] [STRIP=1] - install the script runner of a JS engine.
#
# A runner is the engine behind the QuickJS C API (libqjs-<x>.so) plus its shell (std, os, the
# module loader for `.so` modules): qjs-sm for SpiderMonkey, qjs-v8 for V8 (with icudtl.dat, which
# V8's ICU reads from the directory of the library), qjs-jsc for JavaScriptCore (with its own
# libJavaScriptCore.so.1, the system ICU stays a dependency). It goes to PREFIX/lib/js-engines/ENGINE/
# (the runner finds its library through RUNPATH $ORIGIN) and is linked as PREFIX/bin/NAME. The wrapper library is installed
# as libquickjs.so.1.4, the name the QuickJS modules link against (libqjs-<x>.so and libquickjs.so are links to it).
# OUT=dir takes the runner and the wrapper from there (default build/qjs-api-wrap, a cross build has its own), STRIPBIN=cmd
# strips with that tool (llvm-strip for another architecture).
# bun is no engine: it installs matrix/bin/qjs-bun with its plugin, run-script.mjs, the adapter and the generated ESM shims to
# PREFIX/lib/js-engines/bun/ (the shims find the adapter next to themselves) and links PREFIX/bin/qjs-bun; needs `bun` at run time.
# txiki is a runtime of its own: it installs what qjs-api-wrap/txiki.mk made (tjs, shim, launcher, modules) to
# PREFIX/lib/js-engines/txiki/ and links PREFIX/bin/qjs-txiki.
# Exit 0: installed, 3: that engine has no runner yet, anything else: failed.
# Called by `make stack STACKFLAGS=--install` for the INST_<engine> symbols of Config.engines.in.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
e=${1:?engine}; prefix=${2:?prefix}; shift 2
name=; strip=0; out=; stripbin=strip
for kv in "$@"; do case $kv in NAME=*) name=${kv#NAME=} ;; STRIP=*) strip=${kv#STRIP=} ;; OUT=*) out=${kv#OUT=} ;; STRIPBIN=*) stripbin=${kv#STRIPBIN=} ;; esac; done
prefix=${prefix/#\~/$HOME}
out=${out:-$top/build/qjs-api-wrap}

if [ "$e" = bun ]; then
  for f in build/qjs-api-wrap/qjs-napi.node build/matrix/esm/modules.txt matrix/bin/qjs-bun matrix/hooks/bun-plugin.js matrix/run-script.mjs; do
    [ -f "$top/$f" ] || { echo "install-engine: $top/$f is missing: build it first (make stack with WRAP_bun, or make -f qjs-api-wrap/bun.mk)" >&2; exit 1; }
  done
  dest=$prefix/lib/js-engines/bun
  rm -rf "$dest"; mkdir -p "$dest/bin" "$dest/hooks" "$dest/esm" "$prefix/bin"
  install -m 755 "$top/build/qjs-api-wrap/qjs-napi.node" "$dest/qjs-napi.node"
  [ "$strip" = 1 ] && "$stripbin" --strip-unneeded "$dest/qjs-napi.node"
  install -m 755 "$top/matrix/bin/qjs-bun" "$dest/bin/qjs-bun"
  install -m 644 "$top/matrix/hooks/bun-plugin.js" "$dest/hooks/bun-plugin.js"
  install -m 644 "$top/matrix/run-script.mjs" "$dest/run-script.mjs"
  # the shims name the adapter by its build path: point them at the copy next to them, so the tree can be moved
  for f in "$top"/build/matrix/esm/*.mjs; do
    sed -E "s|'[^']*/qjs-napi\\.node'|new URL('../qjs-napi.node', import.meta.url).pathname|" "$f" > "$dest/esm/$(basename "$f")"
  done
  : "${name:=qjs-bun}"
  ln -sf "$(realpath -m --relative-to="$prefix/bin" "$dest/bin/qjs-bun")" "$prefix/bin/$name"
  echo "install-engine: bun -> $dest, command $prefix/bin/$name"
  exit 0
fi

if [ "$e" = txiki ]; then
  src=$out/txiki
  for f in tjs qjsx.so load.js preload.js bin/qjs-txiki; do
    [ -f "$src/$f" ] || { echo "install-engine: $src/$f is missing: build it first (make stack with WRAP_txiki, or make -f qjs-api-wrap/txiki.mk)" >&2; exit 1; }
  done
  # no rm -rf: modules/ may hold modules that were put there by hand
  dest=$prefix/lib/js-engines/txiki
  mkdir -p "$dest/bin" "$dest/modules" "$prefix/bin"
  install -m 755 "$src/tjs" "$src/qjsx.so" "$dest/"
  install -m 755 "$src/bin/qjs-txiki" "$dest/bin/"
  install -m 644 "$src/load.js" "$src/preload.js" "$dest/"
  bins="$dest/tjs $dest/qjsx.so"
  for f in "$src"/modules/*.so; do
    [ -f "$f" ] || continue
    install -m 755 "$f" "$dest/modules/"; bins="$bins $dest/modules/$(basename "$f")"
  done
  [ "$strip" = 1 ] && "$stripbin" --strip-unneeded $bins
  : "${name:=qjs-txiki}"
  ln -sf "$(realpath -m --relative-to="$prefix/bin" "$dest/bin/qjs-txiki")" "$prefix/bin/$name"
  echo "install-engine: txiki -> $dest, command $prefix/bin/$name"
  exit 0
fi

case $e in
  spidermonkey) runner=qjs-sm; libs="libqjs-sm.so" ;;
  v8) runner=qjs-v8; libs="libqjs-v8.so icudtl.dat" ;;
  jsc) runner=qjs-jsc; libs="libqjs-jsc.so" ;;
  *) echo "install-engine: unknown engine $e" >&2; exit 2 ;;
esac
: "${name:=$runner}"
for f in $runner $libs; do [ -f "$out/$f" ] || { echo "install-engine: $out/$f is missing: build it first (make stack with WRAP_$e, or make -f qjs-api-wrap/$e.mk)" >&2; exit 1; }; done

dest=$prefix/lib/js-engines/$e
mkdir -p "$dest" "$prefix/bin"
for f in $runner $libs; do
  install -m 755 "$out/$f" "$dest/$f"
  case $f in *.dat) ;; *) [ "$strip" = 1 ] && "$stripbin" --strip-unneeded "$dest/$f" ;; esac
done
if [ "$e" = jsc ]; then
  # the engine library comes along, and the wrapper finds it next to itself instead of in build/jsc
  jl=$(cd "$top/build/jsc/lib" && readlink -f libJavaScriptCore.so.1)
  install -m 755 "$jl" "$dest/libJavaScriptCore.so.1"
  [ "$strip" = 1 ] && "$stripbin" --strip-unneeded "$dest/libJavaScriptCore.so.1"
  patchelf --set-rpath '$ORIGIN' "$dest/libqjs-jsc.so"
fi
# the QuickJS modules NEED libquickjs.so.1.4: the wrapper library takes that name (and soname), the runner is pointed
# at it, the old names stay as links. One directory per engine, so the three never see each other's library.
wl=${libs%% *}; alias=libquickjs.so.1.4
mv "$dest/$wl" "$dest/$alias"
patchelf --set-soname "$alias" "$dest/$alias"
patchelf --replace-needed "$wl" "$alias" "$dest/$runner"
ln -sf "$alias" "$dest/$wl"; ln -sf "$alias" "$dest/libquickjs.so"
ln -sf "$(realpath -m --relative-to="$prefix/bin" "$dest/$runner")" "$prefix/bin/$name"   # relative: a staged tree can be moved
echo "install-engine: $e -> $dest, command $prefix/bin/$name"
