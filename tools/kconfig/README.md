# tools/kconfig - menuconfig for js-engines

Buildroot's copy of the kernel's kconfig (kernel 4.17-rc2 kconfig with Buildroot patches, the
quilt `patches/` dir left out), vendored unchanged. GPL-2.0, `COPYING.GPL-2.0` is next to it.
It gives `conf` (batch), `mconf` (menuconfig, bundled lxdialog), `nconf`, `qconf` and `gconf`.
There is no kdialog involved. The top-level `Makefile` runs it; nothing here is edited.

```
make menuconfig            # menu over Config.in, writes ./.config
make defconfig DEFCONFIG=my.defconfig ; make cmake-args
make plan                 # the steps of the stack, nothing runs (make configure | all | install | package | clean, CONFIG=<file|name> ONLY= ENGINES=1 DESTDIR=; see make help)
make savedefconfig         # minimal ./defconfig
make help
```

The tools are built on first use into `build/kconfig` (host compiler, needs `libncurses-dev` for
mconf/nconf, Qt/GTK dev packages for qconf/gconf). bison/flex are not needed (`zconf.*_shipped`).

## Files

| Path | What |
|---|---|
| `../../Config.in`, `../../Config.qjs-projects.in` | the menu: engine, target, dependency policy, qjs-* projects with their options |
| `../../Makefile` | menuconfig, nconfig, xconfig, gconfig, config, oldconfig, olddefconfig, defconfig, `<name>_defconfig`, savedefconfig, all*config, randconfig, cmake-args |
| `check-options.sh` | `make check-config [CHECKFLAGS="--strict -v"]`: compares the menu with the options each qjs-* project's cmake defines (STALE / unmodelled / dynamic / pending, see its header); `check-options.ignore` silences a finding (`<qjs-name|*> NAME  # reason`) |
| `stack.sh` | `make stack [STACKFLAGS="-n --engines --build --install --only lws,v8"]`: the driver. Steps in menu order: engines (`build-<e>.sh`, only with `--engines`), wrappers (`make -f qjs-api-wrap/<e>.mk`), then for each enabled qjs-* project it runs `<helper> <global -D> <project -D>` from the project directory (`driver configure=` of the plan: a `cfg-*` function, or `cfg` for the host), then optionally builds and installs it. |
| `../../android-app/` | the Android app target (`MENU_TARGET__ANDROIDAPP`, `configs/androidapp_defconfig`): `driver package=apk` makes `stack.sh --build` run `android-app/build-apk.sh` after the projects; see `android-app/README.md` |
| `config2cmake.sh` | `.config` -> cmake `-D` arguments, one line per project (`make cmake-args`) |
| `Makefile.br`, `*.c`, `lxdialog/` ... | the vendored kconfig; update by copying `~/Sources/buildroot/support/kconfig/` again (its `README.buildroot` has the procedure) |

## Symbol naming

| Symbol | Meaning |
|---|---|
| `NAME` | a cmake variable: a bool is `-DNAME=ON`, a string keeps its value (empty = left out) |
| `NAME__VALUE` (in a choice) | `-DNAME=VALUE`, e.g. `BUILD_QUICKJS__AUTO` -> `-DBUILD_QUICKJS=AUTO` |
| `PROJ_<p>` / `PROJ_<p>__<VAR>` | project qjs-`<p>` on / `-D<VAR>` for that project only |
| `MENU_*` | menu-internal, never passed on; other symbols derive defaults from it (`MENU_STATIC`, `MENU_TARGET__*`) |
| `ENG_<e>` / `ENG_<e>__<VAR>` | engine `<e>` (spidermonkey, v8, jsc) is built with `build-<e>.sh`; the environment variable `VAR` of that script (bool: `VAR=1`, string: `VAR=value`, empty: left out) |
| `WRAP_<e>` / `WRAP_<e>__<VAR>` | `qjs-api-wrap/<e>.mk` is built; `VAR` is a make variable of it, `CHECK` is the `check` target (syntax-only compile). A wrapper also gets its engine's directory: `BUILD`->`JSC`, `OUT`->`V8OUT`, `OBJ`->`SMOBJ` |
| `INST_<e>` / `INST_<e>__<VAR>` | `make stack --install` runs `install-engine.sh <e> <prefix> VAR=..` (`NAME`: command name, `STRIP`); `DRIVER_INSTALL_PREFIX` is the prefix (empty: `~/.local`). Runners: `qjs-sm`, `qjs-v8`, `qjs-jsc`; an engine without one exits 3 and is listed as skipped |
| `DRIVER_*` | not a cmake variable but an input for whatever runs the configure; `make cmake-args` prints `driver key=value` |
| `DRIVER_FIND_ROOT` | extra cmake find roots (semicolon list); `stack.sh` exports it as `CROSS_FIND_ROOT`, which `cfg-termux` and `cfg-aarch64` append to `CMAKE_FIND_ROOT_PATH`; see `docs/termux-stack.md` |

There is no `CONFIG_` prefix (the kconfig build sets `-DCONFIG_=""`).

How the selectors map to what the projects accept (checked with `make check-config`):

- **QuickJS source:** there is no engine switch. `BUILD_QUICKJS` (ON/AUTO/OFF), `QUICKJS_GIT_URL` and
  `QUICKJS_SOURCES_ROOT` are the real variables (cmake/BuildQuickJS.cmake); another QuickJS flavour means another
  URL or source directory. The cmake of the projects has no quickjs-ng switch.
- **Target:** a cross build is not a `-D` option but a configure helper, so `MENU_TARGET__*` sets `DRIVER_CONFIGURE`
  to the `helper:` of `remote-targets/targets.yaml` (cfg-musl, cfg-diet, cfg-mingw64, cfg-termux, cfg-android,
  cfg-aarch64, cfg-emscripten, cfg-wasi; host: none). The helpers are defined in `~/Sources/shish/cfg-cmake.sh`
  and `~/Sources/c-utils/cfg.sh`.
- **Static:** `MENU_STATIC` (on for musl and dietlibc) defaults each project's own switch: `LINK_STATIC`
  (qjs-modules), `BUILD_STATIC` (qjs-lws). qjs-opencv's `BUILD_SHARED_LIBS` is not mapped yet.

## The driver (`make stack`)

Plan -> commands: `make cmake-args` is the plan, `stack.sh` executes it in menu order and stops at the first

qjs-sound inside `qjsm.wasm`: with `PROJ_modules__QJSM_SOUND` (WASI only) the plan builds qjs-sound before qjs-modules and passes `-DEXTERNAL_MODULES=@qjs-sound@/quickjs-<m>.module.cmake;...`; `stack.sh` replaces `@qjs-<p>@` by the build directory of that project. Test: `tests/kconfig/qjsm-sound.sh [qjsm.wasm]`.
failure. `QJS_SRC` (default `~/Sources`) holds the `qjs-<name>` directories, each project's "existing source directory" option (`PROJ_<p>__SOURCE_DIR`) overrides it, `CFG_SH` the files that define
the helpers (default `~/Sources/c-utils/cfg.sh`, then `~/Sources/shish/cfg-cmake.sh`; the first one that defines the
helper is used). The helper configures into `build/<host>` of the project and prints `builddir=...`, which `--build`
and `--install` use. Limits: a -D value with a space does not work (arguments are split at spaces); a project that
needs an installed copy of another project is not checked, only the order is. With `builddir=DIR make stack`
each project is configured into `DIR/qjs-<name>` instead.

Engines and wrappers: the engine build scripts (V8, JSC, SpiderMonkey, txiki.js) and the wrapper makefiles take environment variables and make variables, not `-D` options, so the menu models them with `ENG_*` and `WRAP_*` (`Config.engines.in`). The runtime adapters (Bun, `qjs-txiki`) are in the "Adapters" menu. Selecting an engine does not build it: `make stack` lists it as skipped unless `--engines` is given, because a build takes tens of minutes to hours. The target (`DRIVER_CONFIGURE`) applies to the qjs-* projects only; engines and wrappers are host builds. `make check-config` checks every `ENG_`/`WRAP_` knob against the script or makefile that is supposed to read it.

Blacklisting: a project that `depends on MENU_BLACKLISTED` in `Config.qjs-projects.in` is not offered and not checked
(qjs-imgui and qjs-rgfw, 2026-11-20). Delete that line to bring it back.

## Gotchas (verified 2026-11-20)

- The cfg-* helpers use plain variable names (`build`, `host`, `prefix`, `builddir`, ...) and read unset ones. Sourced into
  the driver's own shell they collided with its variables (`--build` made every build dir `build/1`) and failed under
  `set -u`; so the helper runs in a child bash.

- The Buildroot copy reads the config file name from `BR2_CONFIG`, not `KCONFIG_CONFIG` (without it
  conf/mconf write `./.config` wherever they run). `source "x"` lines resolve against the env var `srctree`.
  The Makefile sets both.
- Build each tool in its own make call (`make -f Makefile.br mconf`, then `conf`). One call with two goals
  fails with `#include expects "FILENAME"` / `unknown type name WINDOW`; GNU make 4.2 (MPLAB X) and 4.3 both work.
- `CONFIG_SHELL=/bin/sh` is needed outside Buildroot, and the object dir needs a `lxdialog/` subdir.
- `Config.qjs-projects.in` is a first cut read from each project's `option()` lines on 2026-11-20,
  not checked against real builds.
