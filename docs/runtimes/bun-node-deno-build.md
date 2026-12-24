# Bun, Node, Deno: build and deploy

No engine is built: the runtimes are the installed ones. What is built is the adapter and one ESM shim per
module.

## Requirements

- At least one of `bun`, `node`, `deno`.
- clang and clang++, `node_api.h` (Node's headers, `NAPI_INC=<dir>` to point elsewhere).
- A QuickJS checkout: `QJS=<dir>`, default `~/Sources/quickjs`.
- The native modules already built and installed for QuickJS.

## Build

```sh
make -C matrix                    # build the adapter, probe every module, write the shims
make -C matrix check              # import every module on every runtime found
matrix/bin/qjs-run node           # REPL with the modules importable (also bun, deno)
```

| Variable | Default | Meaning |
|---|---|---|
| `RUNTIMES` | all of `bun node deno` found | runtimes to probe and check |
| `MODULES` | every module in `MODDIR` | modules to wrap |
| `SKIP` | `imgui ffi` | modules never wrapped |
| `MODDIR` | `/usr/local/lib/x86_64-linux-gnu/quickjs` | where the built modules are |
| `OUT` | `build/matrix` | generated files |

Results: `build/qjs-api-wrap/qjs-napi.node` and `build/matrix/esm/`.

## Install and deploy: qjs-bun

`qjs-bun` runs `qjsm` scripts on Bun without environment variables.

```sh
make menuconfig             # enable WRAP_bun and INST_bun
make install ONLY=bun
qjs-bun script.js
```

| File in `<prefix>/lib/js-engines/bun/` | What |
|---|---|
| `qjs-napi.node` | the adapter, about 200 KB stripped |
| `esm/` | one shim per module |
| `hooks/bun-plugin.js`, `run-script.mjs` | import rewriting and script entry |
| `bin/qjs-bun` | the entry point, linked from `<prefix>/bin/qjs-bun` |

It needs `bun` on `PATH` and the modules in the directory the shims were written for. A bare `std` is the
QuickJS one. A bare `os` is Node's, so the QuickJS module is imported as `quickjs:os`.

Node and Deno have no installed runner; use `matrix/bin/qjs-run` from the checkout.

## State

All 51 prebuilt modules imported on Bun (2026-12-17). Node and Deno were last counted at 31 of 34.

## Troubleshooting

A skipped module and its reason are listed in `build/matrix/esm/skipped.txt`. `undefined symbol` there means the
module uses a `JS_*` function the adapter lacks.
