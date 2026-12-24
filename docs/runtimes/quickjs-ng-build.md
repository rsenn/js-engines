# quickjs-ng: build and deploy

[quickjs-ng](https://github.com/quickjs-ng/quickjs) is a second target for the same module sources. Modules are
rebuilt for it, see [the compat header](quickjs-ng-wrapper.md).

## Requirements

A C compiler, CMake, git, and the quickjs-ng source tree.

## Configure

In `make menuconfig`, menu "QuickJS source", choose engine "ng". To use a clone you already have, set
`QUICKJS_SOURCES_ROOT` to it. For a single project the same is:

```sh
cmake -B build/ng -DBUILD_QUICKJS=ON -DQUICKJS_ENGINE=ng
cmake --build build/ng
```

## Why the source tree is needed

An installed quickjs-ng ships `quickjs.h`, `libqjs`, `qjs`, `qjsc` and its cmake package, but not
`quickjs-libc.h`, `cutils.h` or `libqjs-libc.a`. Modules that use `js_std_*` or `DynBuf` are built against the
source or build tree.

`libqjs` does not export `js_std_*` or `js_os_*`. A module that calls them has to link `libqjs-libc.a`, or it
fails at import with `undefined symbol`.

## What is deployed

The modules, built against `libqjs`. A module binary built for QuickJS does not load, and the other way round.

## State

Ported modules are rebuilt from the same source. There is no debugger. The plain `qjs` of quickjs-ng does not
search `QUICKJS_MODULE_PATH`; `qjsm` brings its own search. qjs-opencv and qjs-rgfw had not been ported as of
2026-11-28.
