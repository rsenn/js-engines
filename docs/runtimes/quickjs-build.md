# QuickJS: build and deploy

QuickJS is the reference: the modules are written for it and need no wrapper.

## Requirements

A C compiler, CMake and git. Each qjs-* project adds its own libraries (OpenCV, libwebsockets, ...).

## Configure

In `make menuconfig`, menu "QuickJS source":

| Entry | Meaning |
|---|---|
| engine: vanilla | the [rsenn fork of QuickJS](https://github.com/rsenn/quickjs) |
| `BUILD_QUICKJS` | `AUTO` builds it only when no installation is found, `ON` always, `OFF` never |
| `QUICKJS_GIT_URL` | another repository to clone |
| `QUICKJS_SOURCES_ROOT` | use an existing source directory |

## Build and install

```sh
make menuconfig     # pick the qjs-* projects and the install prefix
make plan           # show every step, run nothing
make install
```

The qjs-* projects find or build QuickJS themselves.

## What is deployed

| File | Where |
|---|---|
| native modules | `lib/<triplet>/quickjs` |
| their JavaScript helpers | `lib/quickjs` |
| `qjs`, `qjsm` | `bin` |

Scripts run with `qjs` or `qjsm`. When the prefix is not the built-in one, name both module directories:

```sh
export QUICKJS_MODULE_PATH=<prefix>/lib/quickjs:<prefix>/lib/<triplet>/quickjs
```

## Other targets

[Raspberry Pi](../pi-stack.md), [Termux](../termux-stack.md) and [Emscripten](../emscripten.md).
