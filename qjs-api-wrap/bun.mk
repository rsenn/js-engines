# Bun is a runner without an engine to build: its engine is the installed `bun`, and what the wrapper step makes is the
# N-API adapter (build/qjs-api-wrap/qjs-napi.node) and the generated ESM shims of the prebuilt QuickJS modules
# (build/matrix/esm), which matrix/bin/qjs-bun and its plugin use. `make -f qjs-api-wrap/bun.mk` (WRAP_bun of Config.engines.in).
#   make -f qjs-api-wrap/bun.mk            adapter + shims
#   MODDIR=dir    the directory of the prebuilt modules (default: matrix/Makefile's)
HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT := $(abspath $(HERE)..)

all:
	$(MAKE) -C $(ROOT)/matrix esm RUNTIMES=bun $(if $(MODDIR),MODDIR=$(MODDIR))

.PHONY: all
