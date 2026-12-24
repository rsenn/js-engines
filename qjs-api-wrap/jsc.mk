# jsc-qjs-wrap.cpp = the QuickJS C API on JavaScriptCore (JSCOnly built by ../build-jsc.sh)
#   make -f jsc.mk check    syntax-only compile of the wrapper and the glue
#   make -f jsc.mk          build libqjs-jsc.so and the runner qjs-jsc
#   make -f jsc.mk shell    only the runner qjs-jsc, the QuickJS shell (std, os, module loader) on JSC
#   make -f jsc.mk test     run sm-qjs-test.c (examples/point.c and API probes) on JSC
#   make -f jsc.mk syms     list the JS_* functions the wrapper defines
# The glue (jsc-qjs-glue.cpp) needs WebKit's internal headers: it is compiled with
# the flags of jsc.cpp from the build's compile_commands.json, so the WebKit/ tree
# and build/jsc must exist.
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
JSC    ?= $(ROOT)/build/jsc
OUT    ?= $(ROOT)/build/qjs-api-wrap
QJS    ?= $(HOME)/Sources/quickjs
SONAME ?= libqjs-jsc.so
CXX    := clang++
CC     := clang
# -I and -D of jsc.cpp (WebKit internals), without the header maps
JSCFLAGS := $(shell python3 -c "import json,sys; cc=json.load(open('$(JSC)/compile_commands.json')); c=[e for e in cc if e['file'].endswith('Source/JavaScriptCore/jsc.cpp')][0]['command']; print(' '.join(f for f in c.split() if (f.startswith('-I') and 'hmap' not in f) or f.startswith('-D')))" 2>/dev/null)
GLUEFLAGS := $(JSCFLAGS) -I$(HERE) -w -Wno-psabi -Qunused-arguments -fno-exceptions -fno-rtti -fcoroutines -O1 -g -std=c++23 -fPIC \
  -fvisibility=hidden -fvisibility-inlines-hidden -fno-strict-aliasing -fwrapv
WRAPFLAGS := -std=c++20 -O1 -g -fPIC -w -fno-exceptions -fno-rtti -I$(HERE) -I$(JSC)/JavaScriptCore/Headers -I$(QJS)
# QuickJS's own helper sources (MIT), which libquickjs normally exports to modules
QJS_OBJ  := $(OUT)/cutils.o $(OUT)/libregexp.o $(OUT)/libunicode.o
LDFLAGS  := -shared -Wl,-soname,$(SONAME) -Wl,-z,defs $(QJS_OBJ) -L$(JSC)/lib -lJavaScriptCore -Wl,-rpath,$(JSC)/lib -lm

all: $(OUT)/libqjs-jsc.so $(OUT)/qjs-jsc
check:
	$(CXX) $(WRAPFLAGS) -fsyntax-only $(HERE)jsc-qjs-wrap.cpp
	$(CXX) $(GLUEFLAGS) -fsyntax-only $(HERE)jsc-qjs-glue.cpp
$(OUT)/cutils.o: $(QJS)/cutils.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/libregexp.o: $(QJS)/libregexp.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/libunicode.o: $(QJS)/libunicode.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/jsc-qjs-wrap.o: $(HERE)jsc-qjs-wrap.cpp $(HERE)jsc-qjs-glue.h
	@mkdir -p $(OUT)
	$(CXX) $(WRAPFLAGS) -c $< -o $@
$(OUT)/jsc-qjs-glue.o: $(HERE)jsc-qjs-glue.cpp $(HERE)jsc-qjs-glue.h
	@mkdir -p $(OUT)
	$(CXX) $(GLUEFLAGS) -c $< -o $@
$(OUT)/libqjs-jsc.so: $(OUT)/jsc-qjs-wrap.o $(OUT)/jsc-qjs-glue.o $(QJS_OBJ)
	$(CXX) $(OUT)/jsc-qjs-wrap.o $(OUT)/jsc-qjs-glue.o $(LDFLAGS) -o $@

# qjs-jsc: the QuickJS shell (std, os, module loader, job loop) from the unmodified quickjs-libc.c
$(OUT)/quickjs-libc.o: $(QJS)/quickjs-libc.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -D_GNU_SOURCE -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/quickjs-config.h:
	@mkdir -p $(OUT)
	printf '#define QUICKJS_PREFIX "/usr/local"\n' > $@
$(OUT)/quickjs-find-module.o: $(QJS)/quickjs-find-module.c $(OUT)/quickjs-config.h
	$(CC) -O1 -g -fPIC -I$(OUT) -I$(QJS) -D_GNU_SOURCE -DHOST_SYSTEM_NAME='"$(shell $(CC) -dumpmachine)"' -c $< -o $@
$(OUT)/qjs-jsc: $(HERE)qjs-sm.c $(HERE)qjs-repl.h $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o $(OUT)/libqjs-jsc.so
	$(CC) -O1 -g -I$(QJS) -DQJS_SYNC_WASM -DQJS_REPL_JSC -c $(HERE)qjs-sm.c -o $(OUT)/qjs-jsc.o
	$(CXX) $(OUT)/qjs-jsc.o $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o -L$(OUT) -lqjs-jsc -Wl,-rpath,'$$ORIGIN' -Wl,--export-dynamic -lm -ldl -lpthread -o $@
shell: $(OUT)/qjs-jsc

# the host: plain C against the real quickjs.h, plus the unmodified example module
$(OUT)/jsc-qjs-test: $(HERE)sm-qjs-test.c $(QJS)/examples/point.c $(OUT)/libqjs-jsc.so
	$(CC) -g -I$(QJS) -c $(QJS)/examples/point.c -o $(OUT)/point-jsc.o
	$(CC) -g -I$(QJS) -DJS_SM_ModuleExports=JS_JSC_ModuleExports -c $(HERE)sm-qjs-test.c -o $(OUT)/jsc-qjs-test.o
	$(CXX) $(OUT)/jsc-qjs-test.o $(OUT)/point-jsc.o -L$(OUT) -lqjs-jsc -Wl,-rpath,$(OUT) -lm -o $@

# test_point.js with its ES import replaced: the host puts Point on the global object
$(OUT)/test_point_jsc.js: $(QJS)/examples/test_point.js
	@mkdir -p $(OUT)
	sed '/^import /d' $< > $@
test: $(OUT)/jsc-qjs-test $(OUT)/test_point_jsc.js
	$(OUT)/jsc-qjs-test $(OUT)/test_point_jsc.js

# JS_*, js_* and __JS_* functions defined by the wrapper
syms: $(OUT)/libqjs-jsc.so
	@nm -D --defined-only $< | awk '$$2=="T" && ($$3 ~ /^(JS_|js_|__JS_|lre_)/) {print $$3}' | sort

clean:
	rm -f $(OUT)/libqjs-jsc.so $(OUT)/jsc-qjs-test $(OUT)/qjs-jsc $(OUT)/*jsc*.o $(OUT)/test_point_jsc.js
.PHONY: all check test syms clean shell
