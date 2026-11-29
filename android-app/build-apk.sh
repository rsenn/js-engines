#!/bin/bash
# build-apk.sh - pack the engine and the native modules the stack built into a signed APK.
#
# The Android app target of the menu (configs/androidapp_defconfig, `make all`) builds the enabled qjs-*
# projects with the NDK toolchain and then runs this. It needs no Gradle and no Java code:
#
#   libqjsapp.so   app.c + the NDK's native_app_glue, compiled here against the engine the stack built
#   libqjs.so      the engine (libquickjs.so for vanilla)
#   lib<name>.so   every module .so found in the build directories of the enabled projects, renamed so that
#                  `import '<name>'` finds it (Android only extracts files called lib*.so)
#   assets/        android-app/assets (main.js)
#
# Result: build/android-app/qjs-app.apk (signed with a debug key, debuggable).
#
#   NDK=/opt/android-ndk-r27c   ANDROID_API=24   ANDROID_SDK_ROOT=/opt/Android/Sdk   JAVA_HOME=...   QJS_SRC=~/Sources/quickjs
#   TARGET_SDK=30               the targetSdkVersion of the manifest
#   CONFIG=file                 the menu config whose enabled projects are packed (default .config)
#   build-apk.sh BUILD_DIR...   use these build directories instead

set -eu -o pipefail
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/.." && pwd)
NDK=${NDK:-/opt/android-ndk-r27c}
API=${ANDROID_API:-24}
SDK=${ANDROID_SDK_ROOT:-/opt/Android/Sdk}
export JAVA_HOME=${JAVA_HOME:-/usr/lib/jvm/java-21-openjdk-amd64}
export PATH=$JAVA_HOME/bin:$PATH   # apksigner runs the java of the PATH
TARGET_SDK=${TARGET_SDK:-30}
triple=aarch64-linux-android
abi=arm64-v8a
out=$top/build/android-app

die() { echo "build-apk.sh: $*" >&2; exit 1; }

llvm=$NDK/toolchains/llvm/prebuilt/linux-x86_64
cc=$llvm/bin/$triple$API-clang
[ -x "$cc" ] || die "no NDK clang at $cc (NDK=...)"
bt=$(ls -d "$SDK"/build-tools/* 2>/dev/null | sort -V | tail -1); [ -n "$bt" ] || die "no build-tools in $SDK"
jar=$SDK/platforms/android-$TARGET_SDK/android.jar
[ -f "$jar" ] || jar=$(ls "$SDK"/platforms/android-*/android.jar | sort -V | tail -1)
[ -f "$jar" ] || die "no android.jar under $SDK/platforms"
for t in aapt2 zipalign apksigner; do [ -x "$bt/$t" ] || die "$bt/$t is missing"; done
command -v zip >/dev/null || die "zip is not installed"

# the build directories of the projects of this stack: the ones given, else those recorded for the projects enabled in
# CONFIG (default .config), which are NDK builds
if [ $# -gt 0 ]; then dirs=("$@"); else
  dirs=()
  for name in $(sh "$top/tools/kconfig/config2cmake.sh" "${CONFIG:-$top/.config}" | sed -n 's/^\(qjs-[a-z0-9_-]*\).*/\1/p'); do
    f=$top/build/stack/$name.builddir
    [ -f "$f" ] && case $(cat "$f") in */build/ndk-*) dirs+=("$(cat "$f")") ;; esac
  done
fi
[ ${#dirs[@]} -gt 0 ] || die "no build directories: run the stack first (make all) or pass them"

# engine, headers and the compat header from the CMake cache of the first project
cache() { sed -n "s/^$2:[A-Z]*=//p" "$1/CMakeCache.txt" | head -1; }
bd=${dirs[0]}; proj=${bd%/build/*}
[ -f "$bd/CMakeCache.txt" ] || die "$bd has no CMakeCache.txt"
engine=$(cache "$bd" QUICKJS_ENGINE); engine=${engine:-vanilla}
libqjs=$(cache "$bd" QUICKJS_SHARED_LIBRARY)
root=$(cache "$bd" QUICKJS_SOURCES_ROOT)
[ -f "$libqjs" ] || die "no engine library in $bd (QUICKJS_SHARED_LIBRARY='$libqjs')"
[ -f "$root/quickjs.h" ] || root=$(cache "$bd" QUICKJS_INCLUDE_DIR)
[ -f "$root/quickjs.h" ] || die "no quickjs.h (QUICKJS_SOURCES_ROOT='$root')"
compat=$proj/cmake; [ -f "$compat/quickjs-compat.h" ] || die "no quickjs-compat.h in $compat"
echo "build-apk: engine $engine, $libqjs"

rm -rf "$out/stage"; mkdir -p "$out/stage/lib/$abi"
lib=$out/stage/lib/$abi
glue=$NDK/sources/android/native_app_glue

# the app shell
$cc -shared -fPIC -O2 -Wall -Wno-unused-parameter -Wl,-z,defs -u ANativeActivity_onCreate \
  -I"$root" -I"$compat" -I"$glue" -I"$(dirname "$libqjs")" \
  "$here/app.c" "$glue/android_native_app_glue.c" \
  "$libqjs" -landroid -llog -lEGL -lGLESv3 -ldl -lm -o "$lib/libqjsapp.so"

# the engine and the modules, stripped
strip=$llvm/bin/llvm-strip
readelf=$llvm/bin/llvm-readelf
cp "$libqjs" "$lib/$(basename "$libqjs")"
for d in "${dirs[@]}"; do
  for so in "$d"/*.so; do
    [ -f "$so" ] || continue
    n=$(basename "$so" .so); case $n in lib*) continue ;; esac
    cp "$so" "$lib/lib$n.so"; echo "build-apk: module $n ($d)"
  done
done

# runtime libraries a module links but the build does not install next to it: ONNX Runtime
for d in "${dirs[@]}"; do
  ort=$(cache "$d" ORT_LIBRARY)
  if [ -f "$ort" ] && [ ! -f "$lib/libonnxruntime.so" ]; then cp "$ort" "$lib/libonnxruntime.so"; echo "build-apk: library libonnxruntime.so ($ort)"; fi
done

# the loader finds a dependency by the NEEDED name, and Android extracts only lib*.so: a module packed as libX.so but
# linked with NEEDED X.so (SONAME X.so) gets both renamed to libX.so; every project's own copy of the engine
# (libqjs.so, libquickjs.so) is the one packed engine, so that all modules share one runtime and its class ids
patchelf=$(command -v patchelf || true)
[ -n "$patchelf" ] || die "patchelf is not installed (renames the NEEDED entries of the modules)"
engine_so=$(basename "$libqjs")
for f in "$lib"/*.so; do
  b=$(basename "$f"); soname=$("$readelf" -d "$f" | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p')
  [ -n "$soname" ] && [ "$soname" != "$b" ] && "$patchelf" --set-soname "$b" "$f"
  for need in $("$readelf" -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
    case $need in
      libqjs.so|libquickjs.so|libquickjs-ng.so|libqjs-ng.so) [ "$need" != "$engine_so" ] && "$patchelf" --replace-needed "$need" "$engine_so" "$f" ;;
      lib*) ;;
      *) [ -f "$lib/lib$need" ] && "$patchelf" --replace-needed "$need" "lib$need" "$f" ;;
    esac
  done
done

for f in "$lib"/*.so; do "$strip" --strip-unneeded "$f"; done

# every NEEDED entry must be a system library or in the APK
system=" libc.so libm.so libdl.so liblog.so libandroid.so libEGL.so libGLESv1_CM.so libGLESv2.so libGLESv3.so libz.so libOpenSLES.so libaaudio.so libvulkan.so libnativewindow.so libjnigraphics.so libcamera2ndk.so libmediandk.so "
missing=0
for f in "$lib"/*.so; do
  for need in $("$readelf" -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
    [ -f "$lib/$need" ] && continue
    case $system in *" $need "*) continue ;; esac
    if [ "$need" = libc++_shared.so ]; then cp "$llvm/sysroot/usr/lib/$triple/libc++_shared.so" "$lib/"; continue; fi
    echo "build-apk: WARNING $(basename "$f") needs $need, which is neither a system library nor in the APK" >&2; missing=1
  done
done

# the assets: android-app/assets plus the canvas2d.js shim of the nanovg project (the demo draws through it)
rm -rf "$out/assets"; mkdir -p "$out/assets"; cp "$here"/assets/* "$out/assets/"
for d in "${dirs[@]}"; do [ -f "${d%/build/*}/lib/canvas2d.js" ] && cp "${d%/build/*}/lib/canvas2d.js" "$out/assets/" && echo "build-apk: asset canvas2d.js (${d%/build/*})"; done

# manifest + assets, then the libraries, aligned and signed
"$bt/aapt2" link -o "$out/base.apk" --manifest "$here/AndroidManifest.xml" -I "$jar" -A "$out/assets" \
  --min-sdk-version "$API" --target-sdk-version "$TARGET_SDK" --version-code 1 --version-name 0.1
(cd "$out/stage" && zip -q -0 -r -X "$out/base.apk" lib)
rm -f "$out/aligned.apk"; "$bt/zipalign" -f -p 4 "$out/base.apk" "$out/aligned.apk"

ks=$out/debug.keystore
[ -f "$ks" ] || "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$ks" -storepass android -keypass android -alias debug \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=qjs-app debug" >/dev/null 2>&1
"$bt/apksigner" sign --ks "$ks" --ks-pass pass:android --key-pass pass:android --out "$out/qjs-app.apk" "$out/aligned.apk"
"$bt/apksigner" verify "$out/qjs-app.apk"
rm -f "$out/base.apk" "$out/aligned.apk" "$out/qjs-app.apk.idsig"

echo "build-apk: $out/qjs-app.apk ($(du -h "$out/qjs-app.apk" | cut -f1))"
"$bt/aapt2" dump badging "$out/qjs-app.apk" | sed -n "1,3p;/native-code/p;/launchable/p"
unzip -l "$out/qjs-app.apk" | sed -n '/lib\//p;/assets/p'
[ "$missing" = 0 ] || echo "build-apk: some NEEDED libraries are unresolved (see WARNING)" >&2
