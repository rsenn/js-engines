# tools/ index (read this first; paths relative to tools/)

The configuration menu and stack build (kconfig/, a vendored copy of Buildroot's kconfig plus our scripts),
sysroots for cross builds and the module bundle. The vendored C sources are not edited and not indexed.

Task -> files:
- a menu option does not reach cmake: kconfig/config2cmake.sh, then kconfig/check-options.sh (`make check-config`)
- a `make stack` step fails: kconfig/stack.sh
- cross compiler or toolchain file: kconfig/toolchains.sh, sysroot/
- binary tarball or bundle: kconfig/package.sh, bundle/
- how the menu works, naming of symbols: kconfig/README.md

Key files:
- kconfig/config2cmake.sh 79 - .config -> one plan line per step
- kconfig/stack.sh 301 - runs the plan: engines, wrappers, runner installs, qjs-* projects, apk
- kconfig/install-engine.sh 100 - installs the runner of one engine
- kconfig/toolchains.sh 246 - finds cross compilers and sysroots, writes cmake toolchain files
- kconfig/bundle-libs.sh 72 - makes installed modules independent of the build sysroot
- kconfig/expand-config.sh 21 - defconfig or file name -> path of a full .config
- kconfig/package.sh 47 - staged build into a tarball
- kconfig/check-options.sh 168 - menu against what the qjs-* cmake files accept
- kconfig/help.txt 55 - text of `make help`
- bundle/make-bundle.sh 60 - SpiderMonkey, adapter, qjs-sm and modules in one directory
- bundle/build-termux-modules.sh 72 - the modules of that bundle for Termux
- sysroot/sysroot.sh 94 - local copy of a target's headers and libraries
- sysroot/debian-sysroot.sh 45 - old Debian sysroot for portable binaries
- sysroot/relink.sh 21 - absolute symlinks of a sysroot -> relative
- matrix-sheet.mjs 207 - writes ../docs/runtime-module-matrix.fods
- qjs-symbol-audit.sh 28 - `JS_*` symbols a module needs that an adapter does not export
- pi/90-wifi-off-on-ethernet 0 - NetworkManager hook for the Raspberry Pi
