#!/bin/bash
# stack.sh [-n] [--engines] [--build] [--install] [--only LIST] [CONFIG] - run the plan of .config.
#
# Reads the plan of config2cmake.sh (the .config of the menu, or CONFIG) and runs its steps in menu order:
#
#   engine-<e>   cd <repo> && env <VAR=val> bash build-<e>.sh        only with --engines (tens of minutes to hours)
#   wrap-<e>     cd <repo> && make -f qjs-api-wrap/<e>.mk <args>      the QuickJS API wrapper against that engine
#   install-<e>  bash tools/kconfig/install-engine.sh <e> <prefix> <NAME=.. STRIP=1>   only with --install (copies into the prefix)
#   qjs-<p>      cd <QJS_SRC>/qjs-<p> && <helper> <global -D> <project -D>
#
# For a project, <helper> is the `driver configure=` of the plan: a cfg-* function of remote-targets
# (cfg-musl, cfg-mingw64, cfg-termux, ...), or plain `cfg` for the host. The helpers configure into
# build/<host> of the project and print `builddir=...`, which --build and --install use. The target
# applies to the projects only: engines and wrappers are host builds. `driver jobs=N` becomes JOBS.
#
#   -n, --dry-run   print what would run, change nothing
#   --engines       also run the engine build scripts (without it they are listed as skipped)
#   --build         cmake --build each configured project
#   --install       --build, then cmake --install (into the helper's prefix, may need rights)
#   --stage DIR     --install with DESTDIR=DIR (no rights needed): everything lands under DIR/<prefix>, like a package build
#   --clean         remove what earlier runs left for these projects (the build directory each one recorded in build/stack/<name>.builddir,
#                   and an in-source CMakeCache.txt/CMakeFiles/Makefile/... that git does not track), then stop; with -n only list it
#   driver package=apk   (the Android app target) after the projects, with --build: android-app/build-apk.sh packs them into build/android-app/qjs-app.apk
#   --only a,b      only these steps: names without the prefix (v8 is the engine and its wrapper, lws a project)
#
# builddir (of the environment) collects the build directories: each project is configured into $builddir/qjs-<name>
# QJS_SRC  (default ~/Sources) holds the qjs-<name> directories; PROJ_<p>__SOURCE_DIR of the menu names one of them
# CFG_SH   colon separated files that define the helpers (default: c-utils/cfg.sh, then
#          shish/cfg-cmake.sh); the first one that defines the helper is used. The helper runs in a child bash.
#
# A cross build (a helper or a toolchain) is refused when its recorded build directory still has a cache whose C compiler is the host's
# gcc/cc: a reconfigure would keep that compiler and ignore the toolchain (make stack-clean, or remove the directory).
#
# Limits: the -D arguments and VAR=val pairs are split at spaces, so a value with a space (a path) does not
# work. The order is the menu order (engines, wrappers, then modules before the projects that select it); a
# project's own dependencies on an installed copy of another project are not checked. Stops at the first failure.

set -u -o pipefail
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
src=${QJS_SRC:-$HOME/Sources}
cfgfiles=${CFG_SH:-$HOME/Sources/c-utils/cfg.sh:$HOME/Sources/shish/cfg-cmake.sh}
# the helpers keep a builddir, build or host they find set: a builddir of the caller is the parent of the projects' build
# directories, the others are dropped (build is also a variable of this script, exported if the caller exported it)
base=${builddir:-}
unset builddir build host relsrcdir
dry=0; build=0; install=0; stage=; engines=0; only=; clean=0; conf=$top/.config

die() { echo "stack.sh: $*" >&2; exit 1; }
usage() { sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
  case $1 in
    -n|--dry-run) dry=1 ;;
    --engines) engines=1 ;;
    --clean) clean=1 ;;
    --build) build=1 ;;
    --install) build=1; install=1 ;;
    --stage) [ $# -ge 2 ] || usage 2; build=1; install=1; stage=$(realpath -m "$2"); shift ;;   # DESTDIR must be absolute
    --only) [ $# -ge 2 ] || usage 2; only=$2; shift ;;
    -h|--help) usage 0 ;;
    -*) usage 2 ;;
    *) conf=$1 ;;
  esac
  shift
done

[ -f "$conf" ] || die "no $conf: run make menuconfig (or make <name>_defconfig) first"
plan=$(sh "$here/config2cmake.sh" "$conf") || die "cannot read $conf"

configure=; jobs=; toolchain=; package=; find_root=; inst_prefix=
for kv in $(printf '%s\n' "$plan" | sed -n 's/^driver //p'); do
  case $kv in configure=*) configure=${kv#configure=} ;; jobs=*) jobs=${kv#jobs=} ;; package=*) package=${kv#package=} ;; toolchain=*) toolchain=${kv#toolchain=} ;; find_root=*) find_root=${kv#find_root=} ;; install_prefix=*) inst_prefix=${kv#install_prefix=} ;; esac
done
helper=${configure:-cfg}
# extra find roots for the cross helpers (the cfg-* helpers append CROSS_FIND_ROOT to CMAKE_FIND_ROOT_PATH)
[ -n "$find_root" ] && export CROSS_FIND_ROOT=$find_root
# a detected toolchain replaces the target helper: plain cfg with TOOLCHAIN (and builddir, PKG_CONFIG) of toolchains.sh
# cfg-termux and cfg-android already drive the NDK and set up the Termux/Android sysroot (pkg-config wrapper, -idirafter, prefix,
# rpath); a generic ndk toolchain file would drop all of that (png/exiv2 then resolve to the host's), so the helper wins
case $configure:$toolchain in
  cfg-termux:ndk-*|cfg-android:ndk-*) echo "stack: toolchain $toolchain ignored, $configure sets up the NDK itself" >&2; toolchain= ;;
esac
if [ -n "$toolchain" ]; then
  helper=cfg
  if [ "$dry" = 1 ]; then echo "stack: toolchain=$toolchain (toolchains.sh env $toolchain)"
  else
    tcenv=$(bash "$here/toolchains.sh" env "$toolchain") || die "toolchain $toolchain: see make toolchains"
    while IFS== read -r k v; do [ -n "$k" ] && export "$k=$v"; done <<<"$tcenv"
    echo "stack: toolchain=$toolchain ($TOOLCHAIN)"
  fi
fi
# a toolchain for another architecture: the engine steps build for that target too (only SpiderMonkey can so far)
cross=; crossarch=
if [ -n "${ENGINE_TARGET:-}" ] && [ "${ENGINE_TARGET%%-*}" != "$(uname -m)" ]; then cross=1; crossarch=${ENGINE_TARGET%%-*}; fi
# cross_args NAME: the extra arguments of an engine, wrapper or install step of that target; returns 1 when there is no cross build of it
cross_args() {
  case $1 in
    engine-spidermonkey) echo "SYSROOT=$ENGINE_SYSROOT TARGET=$ENGINE_TARGET" ;;
    wrap-spidermonkey) echo "SMOBJ=$top/build/spidermonkey-esr153-$crossarch-obj OUT=$top/build/qjs-api-wrap-$crossarch CC=$ENGINE_CC CXX=$ENGINE_CXX" ;;
    install-spidermonkey) echo "OUT=$top/build/qjs-api-wrap-$crossarch STRIPBIN=llvm-strip" ;;
    *) return 1 ;;
  esac
}
global=$(printf '%s\n' "$plan" | sed -n 's/^global *//p')
# a -D value like QUICKJS_SOURCES_ROOT=~/Sources/quickjs reaches cmake with the ~ unexpanded (no tilde expansion after `set --`): it
# names no directory, and the qjs-* build falls back to a clone under third_party/
global=${global//=\~\//=$HOME/}
steps=$(printf '%s\n' "$plan" | grep -E '^(engine|wrap|install|qjs)-' || true)
[ -n "$steps" ] || die "nothing is enabled in $conf"

wanted() {  # wanted NAME: in --only (without the engine-/wrap-/qjs- prefix), or no --only given
  [ -z "$only" ] && return 0
  local n=${1#engine-}; n=${n#wrap-}; n=${n#install-}; n=${n#qjs-}
  case ",$only," in *",$n,"*) return 0 ;; esac
  return 1
}

# the cfg helper is only needed for project steps
needhelper=0
while IFS= read -r line; do
  name=${line%% *}
  wanted "$name" && case $name in qjs-*) needhelper=1 ;; esac
done <<<"$steps"

found=
if [ "$needhelper" = 1 ]; then
  # pick the first file that defines the helper (they define the same names differently)
  IFS=: read -ra files <<<"$cfgfiles"
  for f in "${files[@]}"; do
    [ -f "$f" ] && grep -Eq "^$helper[[:space:]]*\(\)" "$f" && { found=$f; break; }
  done
  [ -n "$found" ] || die "helper $helper is not defined in: $cfgfiles"
  echo "stack: helper=$helper ($found), source=$src, config=$conf"
  [ -n "$global" ] && echo "stack: global $global"
else
  echo "stack: config=$conf"
fi

summary=; failed=0; builtdirs=
while IFS= read -r line; do
  name=${line%% *}
  [ "$name" = "$line" ] && args= || args=${line#* }
  wanted "$name" || continue
  echo "=== $name"
  if [ -n "$cross" ]; then
    case $name in engine-*|wrap-*|install-*)
      if x=$(cross_args "$name"); then args="${args:+$args }$x"
      else echo "skipped: no $crossarch build of this engine yet (TODO.md 10.8), the host one would not run on the target"; summary="$summary$name: skipped (no $crossarch build)"$'\n'; continue; fi ;;
    esac
  fi

  case $name in
    engine-*)
      e=${name#engine-}; script=$top/build-$e.sh
      if [ ! -f "$script" ]; then echo "$name: $script is missing" >&2; summary="$summary$name: MISSING"$'\n'; failed=1; break; fi
      cmd="cd $top && env ${jobs:+JOBS=$jobs }$args bash build-$e.sh"
      if [ "$dry" = 1 ]; then
        echo "($cmd)"; [ "$engines" = 1 ] || echo "(skipped without --engines)"
        summary="$summary$name: dry run"$'\n'; continue
      fi
      if [ "$engines" = 0 ]; then
        echo "skipped: an engine build takes tens of minutes to hours, pass --engines to run it"
        summary="$summary$name: skipped (no --engines)"$'\n'; continue
      fi
      set -f; set -- $args; set +f
      (cd "$top" && env ${jobs:+JOBS=$jobs} "$@" bash "$script"); rc=$?
      if [ "$rc" != 0 ]; then summary="$summary$name: FAILED ($rc)"$'\n'; failed=1; break; fi
      summary="$summary$name: built"$'\n'
      ;;

    wrap-*)
      e=${name#wrap-}; mk=qjs-api-wrap/$e.mk
      if [ ! -f "$top/$mk" ]; then echo "$name: $top/$mk is missing" >&2; summary="$summary$name: MISSING"$'\n'; failed=1; break; fi
      if [ "$dry" = 1 ]; then
        echo "(cd $top && ${MAKE:-make} -f $mk $args)"; summary="$summary$name: dry run"$'\n'; continue
      fi
      set -f; set -- $args; set +f
      (cd "$top" && "${MAKE:-make}" -f "$mk" "$@"); rc=$?
      if [ "$rc" != 0 ]; then summary="$summary$name: FAILED ($rc)"$'\n'; failed=1; break; fi
      case " $args " in *" check "*) summary="$summary$name: checked"$'\n' ;; *) summary="$summary$name: built"$'\n' ;; esac
      ;;

    install-*)
      e=${name#install-}
      ip=${inst_prefix:-$HOME/.local}; ip=${ip/#\~/$HOME}; [ -n "$stage" ] && ip=$stage$ip   # --stage: a staging copy, never the real prefix
      cmd="bash $here/install-engine.sh $e $ip $args"
      if [ "$dry" = 1 ]; then echo "($cmd)"; [ "$install" = 1 ] || echo "(skipped without --install)"; summary="$summary$name: dry run"$'\n'; continue; fi
      if [ "$install" = 0 ]; then echo "skipped: pass --install to copy the runner into the prefix"; summary="$summary$name: skipped (no --install)"$'\n'; continue; fi
      set -f; set -- $args; set +f
      bash "$here/install-engine.sh" "$e" "$ip" "$@"; rc=$?
      case $rc in
        0) summary="$summary$name: installed"$'\n' ;;
        3) summary="$summary$name: skipped (no runner yet)"$'\n' ;;
        *) summary="$summary$name: FAILED ($rc)"$'\n'; failed=1; break ;;
      esac
      ;;

    qjs-*)
      dir=$src/$name
      # an existing source directory chosen in the menu (a `source` line of the plan) wins
      own=$(printf '%s\n' "$plan" | sed -n "s|^source $name ||p")
      [ -z "$own" ] || { dir=${own/#\~/$HOME}; case $dir in /*) ;; *) dir=$top/$dir ;; esac; }
      if [ ! -f "$dir/CMakeLists.txt" ]; then echo "$name: $dir has no CMakeLists.txt" >&2; summary="$summary$name: MISSING"$'\n'; failed=1; break; fi
      state=$top/build/stack/$name.builddir
      if [ "$clean" = 1 ]; then
        old=$(cat "$state" 2>/dev/null)
        if [ -n "$old" ] && [ -d "$old" ] && case $old in "$dir"/build/*|"$top"/build/*/"$name") true ;; *) false ;; esac; then
          echo "$name: remove $old"; [ "$dry" = 1 ] || rm -rf "$old"
        fi
        [ "$dry" = 1 ] || rm -f "$state"
        for f in CMakeCache.txt CMakeFiles Makefile cmake_install.cmake CTestTestfile.cmake; do
          [ -e "$dir/$f" ] || continue
          if git -C "$dir" ls-files --error-unmatch "$f" >/dev/null 2>&1; then continue; fi   # tracked: a real file of the project
          echo "$name: remove in-source $f"; [ "$dry" = 1 ] || rm -rf "$dir/$f"
        done
        summary="$summary$name: cleaned"$'\n'; continue
      fi
      if [ "$dry" = 1 ]; then
        echo "(cd $dir && $helper $global $args)"
        [ "$build" = 1 ] && echo "(cmake --build <builddir printed by the helper>)"
        [ "$install" = 1 ] && echo "(${stage:+DESTDIR=$stage }cmake --install <builddir>)"
        summary="$summary$name: dry run"$'\n'; continue
      fi
      # a cross build must not reconfigure a directory whose cache holds the host compiler
      if [ -n "$configure$toolchain" ] && [ -f "$state" ]; then
        oldbd=$(cat "$state")
        if [ -f "$oldbd/CMakeCache.txt" ] && grep -Eq '^CMAKE_C_COMPILER:[A-Z]+=/usr/bin/(gcc|cc)$' "$oldbd/CMakeCache.txt"; then
          echo "$name: $oldbd was configured with the host compiler: a cross reconfigure would keep it (make stack-clean)" >&2
          summary="$summary$name: stale host-compiler cache"$'\n'; failed=1; break
        fi
      fi
      # an in-source CMakeCache.txt makes cmake configure the source directory and ignore the build directory
      if [ -f "$dir/CMakeCache.txt" ]; then
        echo "$name: $dir/CMakeCache.txt exists (an in-source configure): cmake would use the source directory, not the build directory." >&2
        echo "$name: remove CMakeCache.txt, CMakeFiles and the generated Makefile there, then run again" >&2
        summary="$summary$name: in-source CMakeCache.txt"$'\n'; failed=1; break
      fi
      # @qjs-<p>@ in an argument: the build directory that project got
      while [[ $args =~ @(qjs-[a-z0-9]+)@ ]]; do
        dep=${BASH_REMATCH[1]}
        depdir=$(cat "$top/build/stack/$dep.builddir" 2>/dev/null) || die "$name needs the build directory of $dep: run it too"
        args=${args//@$dep@/$depdir}
      done
      log=$(mktemp)
      [ -z "$base" ] || export builddir=$base/$name
      set -f; set -- $global $args; set +f
      # a child bash: the helpers use plain variable names (build, host, prefix, ...) and read unset ones, so they
      # must not share a shell with this script
      (cd "$dir" && bash -c 'set -o pipefail; _stk_f=$1; _stk_h=$2; shift 2; . "$_stk_f"; "$_stk_h" "$@"' stack "$found" "$helper" "$@") 2>&1 | tee "$log"
      rc=${PIPESTATUS[0]}
      bd=$(sed -n 's/^builddir=//p' "$log" | tail -1)
      # not every helper prints builddir= (cfg-wasi of shish/cfg-cmake.sh): cmake names the directory itself
      [ -n "$bd" ] || bd=$(sed -n 's/^-- Build files have been written to: //p' "$log" | tail -1)
      rm -f "$log"
      if [ "$rc" != 0 ]; then summary="$summary$name: configure FAILED ($rc)"$'\n'; failed=1; break; fi
      case $bd in /*) bdir=$bd ;; *) bdir=$dir/$bd ;; esac
      mkdir -p "$top/build/stack" && printf '%s\n' "$bdir" >"$top/build/stack/$name.builddir"
      st="configured ($bd)"
      if [ "$build" = 1 ]; then
        if [ -z "$bd" ] || [ ! -f "$bdir/CMakeCache.txt" ]; then st="configured, but no build directory found"; failed=1
        elif ! cmake --build "$bdir" -j"${jobs:-$(nproc)}"; then st="build FAILED"; failed=1
        elif [ "$install" = 1 ] && ! env ${stage:+DESTDIR="$stage"} cmake --install "$bdir"; then st="install FAILED"; failed=1
        else st="built ($bd)"; [ "$install" = 1 ] && st="built, installed ($bd)"; builtdirs="$builtdirs $bdir"; fi
      fi
      summary="$summary$name: $st"$'\n'
      [ "$failed" = 0 ] || break
      ;;
  esac
done <<<"$steps"

# modules installed from a sysroot build (toolchain clang-*): bundle the libraries the host loader lacks next to them
# (tools/kconfig/bundle-libs.sh; the modules of an installed qjs-* project are the .so files its install_manifest.txt lists under quickjs/)
if [ "$install" = 1 ] && [ "$failed" = 0 ] && [ "$clean" = 0 ] && [ -n "$builtdirs" ]; then
  case $toolchain in
    clang-*)
      echo "=== bundle-libs"
      mods=$(for d in $builtdirs; do grep -h '/quickjs/[^/]*\.so$' "$d/install_manifest.txt" 2>/dev/null; done | sort -u)
      if [ "$dry" = 1 ]; then echo "(bash $here/bundle-libs.sh <$(printf '%s\n' "$mods" | grep -c .) installed modules>)"; summary="${summary}bundle-libs: dry run"$'\n'
      elif [ -z "$mods" ]; then echo "no installed modules found in the install manifests"; summary="${summary}bundle-libs: no modules"$'\n'
      elif bash "$here/bundle-libs.sh" $mods; then summary="${summary}bundle-libs: done"$'\n'
      else summary="${summary}bundle-libs: FAILED"$'\n'; failed=1; fi ;;
  esac
fi

# a packaging step after the projects (driver package=apk, the Android app target)
if [ -n "$package" ] && [ "$failed" = 0 ] && [ "$clean" = 0 ] && [ -z "$only" ]; then
  case $package in
    apk)
      echo "=== package-apk"
      if [ "$dry" = 1 ]; then echo "(bash $top/android-app/build-apk.sh)"; summary="${summary}package-apk: dry run"$'\n'
      elif [ "$build" = 0 ]; then echo "skipped: pass --build (the APK packs the built libraries)"; summary="${summary}package-apk: skipped (no --build)"$'\n'
      elif QJS_SRC=$src bash "$top/android-app/build-apk.sh" $builtdirs; then summary="${summary}package-apk: built ($top/build/android-app/qjs-app.apk)"$'\n'
      else summary="${summary}package-apk: FAILED"$'\n'; failed=1; fi ;;
    *) echo "stack: unknown driver package=$package" >&2; failed=1 ;;
  esac
fi

echo "--- stack"
printf '%s' "$summary"
exit "$failed"
