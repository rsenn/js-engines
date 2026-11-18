# Experiment: napi-qjs-wrap.cpp = the QuickJS C API on Node-API; an unmodified QuickJS C module becomes a .node addon
#   make -f napi.mk            build $(OUT)/point.node from examples/point.c
#   make -f napi.mk test       run QuickJS's test_point.js on Bun and on Deno
#   make -f napi.mk check      syntax-only compile of the shim
# Needs node_api.h only (headers, not a Node runtime): NAPI_INC=<dir> or `npm i node-api-headers`.
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
OUT    := $(ROOT)/build/qjs-api-wrap
QJS    ?= $(HOME)/Sources/quickjs
NAPI_INC ?= $(shell d=$$(command -v node) && dirname $$(dirname $$(readlink -f $$d)))/include/node
MOD    ?= point
CXX    := clang++
CC     := clang
FLAGS  := -O1 -g -fPIC -I$(QJS)

all: $(OUT)/$(MOD).node
check:
	$(CXX) -std=c++17 $(FLAGS) -I$(NAPI_INC) -DQJS_MODULE_NAME='"$(MOD)"' -fsyntax-only $(HERE)napi-qjs-wrap.cpp
# the module is compiled against the real quickjs.h; napi_* stay undefined, the host (Bun/Deno) provides them
$(OUT)/$(MOD).node: $(HERE)napi-qjs-wrap.cpp $(QJS)/examples/$(MOD).c
	@mkdir -p $(OUT)
	$(CC) $(FLAGS) -c $(QJS)/examples/$(MOD).c -o $(OUT)/$(MOD).o
	$(CXX) -std=c++17 $(FLAGS) -I$(NAPI_INC) -DQJS_MODULE_NAME='"$(MOD)"' -c $(HERE)napi-qjs-wrap.cpp -o $(OUT)/napi-qjs-wrap.o
	$(CXX) -shared $(OUT)/$(MOD).o $(OUT)/napi-qjs-wrap.o -lm -o $@

# test_point.js with its ES import replaced by a require of the addon (works on Bun and Deno)
$(OUT)/test_point_napi.mjs: $(QJS)/examples/test_point.js
	@mkdir -p $(OUT)
	sed 's|^import .*|import { createRequire } from "node:module"; const { Point } = createRequire(import.meta.url)("./point.node");|' $< > $@
	echo 'console.log("PASS norm=" + new Point(3, 4).norm());' >> $@

test: $(OUT)/point.node $(OUT)/test_point_napi.mjs
	bun $(OUT)/test_point_napi.mjs
	deno run -A $(OUT)/test_point_napi.mjs
clean:
	rm -f $(OUT)/point.node $(OUT)/point.o $(OUT)/napi-qjs-wrap.o $(OUT)/test_point_napi.mjs
.PHONY: all check test clean
