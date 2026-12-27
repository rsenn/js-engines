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
# the loader: the shim with no module linked in; SONAME libquickjs.so.1.4 makes glibc reuse it for the
# DT_NEEDED of prebuilt modules (see the comment in napi-qjs-wrap.cpp)
LOADER_SONAME ?= libquickjs.so.1.4
$(OUT)/qjs-napi.node: $(HERE)napi-qjs-wrap.cpp
	@mkdir -p $(OUT)
	# cutils.c, libregexp.c, libunicode.c (QuickJS's own, MIT) supply dbuf_*, unicode_*, lre_* that libquickjs normally exports to modules
	$(CC) $(FLAGS) -c $(QJS)/cutils.c -o $(OUT)/cutils.o
	$(CC) $(FLAGS) -DCONFIG_VERSION='"adapter"' -c $(QJS)/libregexp.c -o $(OUT)/libregexp.o
	$(CC) $(FLAGS) -c $(QJS)/libunicode.c -o $(OUT)/libunicode.o
	$(CXX) -std=c++17 $(FLAGS) -I$(NAPI_INC) -DQJS_LOADER -shared -Wl,-soname,$(LOADER_SONAME) $< $(OUT)/cutils.o $(OUT)/libregexp.o $(OUT)/libunicode.o -ldl -lm -o $@
loader: $(OUT)/qjs-napi.node
# the module of tests/adapter/exotic.mjs; NEEDED libquickjs.so.1.4, like a prebuilt module
$(OUT)/exotic.so: $(ROOT)/tests/adapter/exotic.c $(OUT)/qjs-napi.node
	$(CC) $(FLAGS) -DJS_SHARED_LIBRARY -shared $< $(OUT)/qjs-napi.node -o $@
exotic: $(OUT)/exotic.so
clean:
	rm -f $(OUT)/qjs-napi.node $(OUT)/point.node $(OUT)/point.o $(OUT)/napi-qjs-wrap.o $(OUT)/test_point_napi.mjs $(OUT)/exotic.so
.PHONY: all check test clean loader exotic
