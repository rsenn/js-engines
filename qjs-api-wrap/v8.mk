# v8-qjs-wrap.cpp = the QuickJS C API on V8 (built by ../build-v8.sh, GCC, monolith)
#   make -f v8.mk check    syntax-only compile
#   make -f v8.mk          build libqjs-v8.so (monolith linked in) and the runner qjs-v8
#   make -f v8.mk shell    only the runner qjs-v8, the QuickJS shell (std, os, module loader) on V8
#   make -f v8.mk test     run sm-qjs-test.c (examples/point.c and API probes) on V8
#   make -f v8.mk syms     list the JS_* functions the wrapper defines
# The V8 defines must match the build (pointer compression etc.), so they are
# taken from the ninja file of d8. ICU needs icudtl.dat next to the library.
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
V8     := $(ROOT)/v8
V8OUT  ?= $(V8)/out/x64.release
OUT    ?= $(ROOT)/build/qjs-api-wrap
QJS    ?= $(HOME)/Sources/quickjs
SONAME ?= libqjs-v8.so
V8DEFS := $(shell sed -n 's/^defines = //p' $(V8OUT)/obj/d8.ninja | head -1) -DV8_TLS_USED_IN_LIBRARY
CXX    := g++
CC     := gcc
CXXFLAGS := -std=gnu++20 -O1 -g -fPIC -fno-rtti -fno-exceptions -Wno-narrowing -I$(V8)/include -I$(QJS) $(V8DEFS)
# QuickJS's own helper sources (MIT), which libquickjs normally exports to modules: dbuf_*, unicode_*, lre_*,
# has_suffix, strstart. lre_realloc is the wrapper's
QJS_OBJ  := $(OUT)/cutils.o $(OUT)/libregexp.o $(OUT)/libunicode.o
LDFLAGS  := -shared -Wl,-soname,$(SONAME) -Wl,-z,defs $(QJS_OBJ) -Wl,--whole-archive $(V8OUT)/obj/libv8_monolith.a -Wl,--no-whole-archive -lpthread -ldl -lm

all: $(OUT)/libqjs-v8.so $(OUT)/qjs-v8
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)v8-qjs-wrap.cpp
$(OUT)/cutils.o: $(QJS)/cutils.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/libregexp.o: $(QJS)/libregexp.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/libunicode.o: $(QJS)/libunicode.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/libqjs-v8.so: $(HERE)v8-qjs-wrap.cpp $(QJS_OBJ)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@
$(OUT)/icudtl.dat: $(V8OUT)/icudtl.dat
	cp $< $@

# qjs-v8: the QuickJS shell (std, os, module loader, job loop) from the unmodified quickjs-libc.c
$(OUT)/quickjs-libc.o: $(QJS)/quickjs-libc.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -D_GNU_SOURCE -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/quickjs-config.h:
	@mkdir -p $(OUT)
	printf '#define QUICKJS_PREFIX "/usr/local"\n' > $@
$(OUT)/quickjs-find-module.o: $(QJS)/quickjs-find-module.c $(OUT)/quickjs-config.h
	$(CC) -O1 -g -fPIC -I$(OUT) -I$(QJS) -D_GNU_SOURCE -DHOST_SYSTEM_NAME='"$(shell $(CC) -dumpmachine)"' -c $< -o $@
$(OUT)/qjs-v8: $(HERE)qjs-sm.c $(HERE)qjs-repl.h $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o $(OUT)/libqjs-v8.so $(OUT)/icudtl.dat
	$(CC) -O1 -g -I$(QJS) -DQJS_SYNC_WASM -DQJS_REPL_D8 -c $(HERE)qjs-sm.c -o $(OUT)/qjs-v8.o
	$(CXX) $(OUT)/qjs-v8.o $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o -L$(OUT) -lqjs-v8 -Wl,-rpath,'$$ORIGIN' -Wl,--export-dynamic -lm -ldl -lpthread -o $@
shell: $(OUT)/qjs-v8

# the host: plain C against the real quickjs.h, plus the unmodified example module
$(OUT)/v8-qjs-test: $(HERE)sm-qjs-test.c $(QJS)/examples/point.c $(OUT)/libqjs-v8.so $(OUT)/icudtl.dat
	$(CC) -g -I$(QJS) -c $(QJS)/examples/point.c -o $(OUT)/point-v8.o
	$(CC) -g -I$(QJS) -DJS_SM_ModuleExports=JS_V8_ModuleExports -c $(HERE)sm-qjs-test.c -o $(OUT)/v8-qjs-test.o
	$(CXX) $(OUT)/v8-qjs-test.o $(OUT)/point-v8.o -L$(OUT) -lqjs-v8 -Wl,-rpath,$(OUT) -lm -o $@

# test_point.js with its ES import replaced: the host puts Point on the global object
$(OUT)/test_point_v8.js: $(QJS)/examples/test_point.js
	@mkdir -p $(OUT)
	sed '/^import /d' $< > $@
test: $(OUT)/v8-qjs-test $(OUT)/test_point_v8.js
	$(OUT)/v8-qjs-test $(OUT)/test_point_v8.js

# JS_*, js_* and __JS_* functions defined by the wrapper
syms: $(OUT)/libqjs-v8.so
	@nm -D --defined-only $< | awk '$$2=="T" && ($$3 ~ /^(JS_|js_|__JS_|lre_)/) {print $$3}' | sort

clean:
	rm -f $(OUT)/libqjs-v8.so $(OUT)/qjs-v8 $(OUT)/v8-qjs-test $(OUT)/qjs-v8.o $(OUT)/v8-qjs-test.o $(OUT)/point-v8.o $(OUT)/test_point_v8.js $(OUT)/icudtl.dat
.PHONY: all check test syms clean shell
