# android-app: the stack as a scriptable Android app (proof of concept)

A NativeActivity (no Java, no Gradle) that runs QuickJS on an EGL/GLES3 surface. The stack's engine and native modules are
packed into the APK as `lib*.so`; scripts are loaded from the APK or pushed to the running app.

```
make androidapp_defconfig        # the menu target "Android app through NDK (APK)": ndk toolchain, quickjs-ng, qjs-nanovg
make all                         # builds the enabled projects, then android-app/build-apk.sh
adb install -r build/android-app/qjs-app.apk
```

`make androidapp_defconfig` overwrites `.config`; to try it without that, generate a scratch one
(`srctree=$PWD BR2_CONFIG=/tmp/x/.config build/kconfig/conf --defconfig=configs/androidapp_defconfig Config.in`) and pass the file:
`make stack STACKFLAGS="--build /tmp/x/.config"`. `make apk` repeats only the packaging step, for the projects enabled in `.config` (`CONFIG=file` for another) and their recorded NDK build directories.

## Files

| File | |
|---|---|
| `app.c` | `android_main`: EGL/GLES3 context and surface, one QuickJS runtime, module loader, touch input, the script socket |
| `AndroidManifest.xml` | NativeActivity, `hasCode=false`, INTERNET, GLES 3.0, debuggable |
| `assets/main.js` | the demo: plain browser Canvas2D code (rotating fan, gradient panel, bouncing ball, a ring under the finger) |
| `assets/canvas2d-android.js` | the Android platform of qjs-nanovg's `canvas2d.js`: stand-ins for the `glfw`, `os` and `dom` modules it imports on the desktop |
| `test/run.sh` | the platform and the demo on the host under `qjsm`, against a mock nanovg and a mock `android` module (no device needed) |
| `build-apk.sh` | compiles `app.c` against the stack's engine, collects the module `.so`, aapt2 + zip + zipalign + apksigner |
| `push.sh` | sends a script to the running app |

## Drawing: the canvas2d shim

The demo does not call NanoVG. It uses `canvas2d.js` of qjs-nanovg (copied into the APK's assets by `build-apk.sh`), a thin
`CanvasRenderingContext2D` emulation on NanoVG, so the drawing code is ordinary browser canvas code:

```js
import './canvas2d-android.js';   // the platform, first
import 'canvas2d.js';             // window, document, requestAnimationFrame, canvas.getContext('2d') as globals
const ctx = document.getElementById('canvas').getContext('2d');
requestAnimationFrame(function draw(t) { ctx.fillRect(10, 10, 100, 100); requestAnimationFrame(draw); });
```

On the desktop `canvas2d.js` opens a GLFW window. It now reads `globalThis.CANVAS2D_PLATFORM = { os, glfw, dom }` first when a host sets it;
`canvas2d-android.js` does. There the host owns window, GL context, clear and swap (`swapBuffers()` and `glfw.poll()` do nothing), timers run
from the per-frame callback, a touch is a mouse (down/move/up of the first finger), the canvas size is the surface size. The shim's own
limits apply (its header lists them: no persistent surface, no `hsl()`, two-stop gradients, one rect for `clip()`, fonts and images are
file paths, and APK assets are not files, so no text in the demo).

## What the script sees

- `main.js`: `<app files dir>/main.js` if it exists, else the APK asset. It runs once the window and the GL context exist.
- `import 'nanovg'` (any bare name): `dlopen("libnanovg.so")` from the APK's library directory, then `js_init_module`. `import './x.js'`: files dir, then assets.
- `import * as android from 'android'` (built in): `log(...)`, `now()`, `size()` -> `{width, height}`, `clearColor(r, g, b, a)`, `files()`.
- `console.log/info/warn/error/debug` go to logcat (tag `qjs-app`).
- `globalThis.frame(t, w, h)` once per frame (`t` in ms), `globalThis.onTouch(action, x, y, id)` per touch event (0 down, 1 up, 2 move, 3 cancel).
  A handler that throws is removed and the error is logged; push a new one.
- NanoVG directly: `CreateGLES3(flags)` (the build's `NANOVG_GL_API`), the drawing calls as on the desktop, the host clears and swaps. `canvas2d-android.js` takes over `frame` and `onTouch`.

## Live scripting

The app listens on `127.0.0.1:8765` of the device (loopback only; nothing on the network can push code). `push.sh FILE.js` runs
`adb forward tcp:8765 tcp:8765` and `nc -N localhost 8765 < FILE.js`; the answer is `ok` or the error with its stack. The source is
evaluated as a new module `push-N.js` in the running context: the NanoVG context and the globals stay, `frame`/`onTouch` are replaced
by assigning them again. `push.sh -d FILE.js` also installs it as `files/main.js` (needs the debuggable build) for the next start.
Only entry modules are re-evaluated: an imported file is cached by name, push a changed one under a new name.

## What is not verified

`test/run.sh` runs the demo, the platform and the real `canvas2d.js` on the host (mocked nanovg and `android`): context creation through `CreateGLES3`,
canvas size from the surface, one BeginFrame/EndFrame per host frame, drawing reaching NanoVG, touch as mouse. Everything else here was built and inspected (`aapt2 dump badging`, `readelf`, `apksigner verify`); no device or emulator was available, so
nothing has run. Open points: the first `eglCreateContext` on a real GPU, surface loss and the pause/resume cycle (the context is kept,
the surface is recreated), `dlopen("lib<name>.so")` by bare name from the app's namespace, touch coordinates (pixels, not dp).

## Limits of the proof of concept

- One ABI (arm64-v8a), API 24, targetSdk 30, a debug key.
- Only qjs-nanovg is in the defconfig. Other projects' modules are packed too when enabled, but those that need system libraries the
  app does not have (ALSA, Pulse, X11, a Termux sysroot) will not load: the script warns about NEEDED entries that are neither
  Android system libraries nor in the APK.
- No audio, camera or window-system access; GLFW does not apply (the surface comes from the activity).
- Downloading native modules at run time is not Play Store compatible; scripts are fine.
