# Experiment: sm-qjs-wrap.cpp = the QuickJS C API on SpiderMonkey (Firefox ESR 153 built by ../build-spidermonkey.sh)
#   make -f spidermonkey.mk check   syntax-only compile
#   make -f spidermonkey.mk         build libqjs-sm.so (static libjs plus the mfbt and mozglue objects)
#   make -f spidermonkey.mk test    run examples/point.c and test_point.js plus API probes on SpiderMonkey
#   make -f spidermonkey.mk syms    list the JS_* functions the wrapper defines
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
# a cross or other-target build: SMOBJ=<objdir of that target's SpiderMonkey> OUT=<output dir> CC='clang --target=... --sysroot=...'
# CXX likewise, SYSLIBS the libraries libc does not carry (-ldl -lpthread on glibc, nothing on bionic)
SMOBJ  ?= $(ROOT)/build/spidermonkey-esr153-obj
OUT    ?= $(ROOT)/build/qjs-api-wrap
SYSLIBS ?= -ldl -lpthread
# glibc: exit() runs SpiderMonkey's static destructors with the engine live and aborts (qjs-sm.c, on_exit)
QJS_SM_DEFS ?= -DQJS_SM_FAST_EXIT
# bionic (Android, Termux): mozglue logs through liblog, and the libc++ symbols it uses (std::string::push_back is
# hidden in libc++_shared) come from the static libc++ of the NDK sysroot (the fake NDK of build-spidermonkey.sh's
# Termux mode, or NDKLIB=<sysroot>/usr/lib/<triple>)
ifneq ($(findstring android,$(shell $(CXX) -dumpmachine 2>/dev/null)),)
NDKLIB ?= $(firstword $(wildcard $(ROOT)/build/fake-ndk/toolchains/llvm/prebuilt/*/sysroot/usr/lib/aarch64-linux-android))
QJS_SM_DEFS :=
SYSLIBS := -llog $(NDKLIB)/libc++_static.a $(NDKLIB)/libc++abi.a -Wl,--exclude-libs,libc++_static.a:libc++abi.a
endif
# modules built for QuickJS list libquickjs.so.<ver> as a dependency; a bundle gives the adapter that soname (and file name)
SONAME ?= libqjs-sm.so
RUSTLIB := $(wildcard $(SMOBJ)/*/release/libjsrust.a)
QJS    ?= $(HOME)/Sources/quickjs
CXX    ?= clang++
CC     ?= clang
CXXFLAGS := -std=gnu++20 -O1 -g -fPIC -fno-rtti -fno-exceptions -w -DXP_UNIX -DXP_LINUX -I$(SMOBJ)/dist/include -I$(QJS)
# libjs_static.a leaves mfbt, mozglue and mozalloc to the embedder (the js shell links their objects), so
# they are linked in here from the objdir
EXTRA_OBJ := $(wildcard $(SMOBJ)/mfbt/*.o $(SMOBJ)/mozglue/misc/*.o $(SMOBJ)/memory/mozalloc/*.o $(SMOBJ)/third_party/fmt/*.o)
# QuickJS's own helper sources (MIT), which libquickjs normally exports to modules: dbuf_*, unicode_*, lre_*,
# has_suffix, strstart. lre_realloc is the wrapper's
QJS_OBJ  := $(OUT)/cutils.o $(OUT)/libregexp.o $(OUT)/libunicode.o
LDFLAGS  := -shared -Wl,-soname,$(SONAME) -Wl,-z,defs $(QJS_OBJ) $(EXTRA_OBJ) $(SMOBJ)/js/src/build/libjs_static.a $(RUSTLIB) -lz $(SYSLIBS) -lm

all: $(OUT)/libqjs-sm.so $(OUT)/qjs-sm
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)sm-qjs-wrap.cpp
$(OUT)/cutils.o: $(QJS)/cutils.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/libregexp.o: $(QJS)/libregexp.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/libunicode.o: $(QJS)/libunicode.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -c $< -o $@
$(OUT)/libqjs-sm.so: $(HERE)sm-qjs-wrap.cpp $(QJS_OBJ)
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@

# qjs-sm: the QuickJS shell (std, os, module loader, job loop) from the unmodified quickjs-libc.c
$(OUT)/quickjs-libc.o: $(QJS)/quickjs-libc.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -I$(QJS) -D_GNU_SOURCE -DCONFIG_VERSION='"adapter"' -c $< -o $@
$(OUT)/quickjs-config.h:
	@mkdir -p $(OUT)
	printf '#define QUICKJS_PREFIX "/usr/local"\n' > $@
$(OUT)/quickjs-find-module.o: $(QJS)/quickjs-find-module.c $(OUT)/quickjs-config.h
	$(CC) -O1 -g -fPIC -I$(OUT) -I$(QJS) -D_GNU_SOURCE -DHOST_SYSTEM_NAME='"$(shell $(CC) -dumpmachine)"' -c $< -o $@
$(OUT)/qjs-sm: $(HERE)qjs-sm.c $(HERE)qjs-repl.h $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o $(OUT)/libqjs-sm.so
	$(CC) -O1 -g -I$(QJS) $(QJS_SM_DEFS) -DQJS_REPL_SM -c $(HERE)qjs-sm.c -o $(OUT)/qjs-sm.o
	$(CXX) $(OUT)/qjs-sm.o $(OUT)/quickjs-libc.o $(OUT)/quickjs-find-module.o -L$(OUT) -lqjs-sm -Wl,-rpath,'$$ORIGIN' -Wl,--export-dynamic -lm $(SYSLIBS) -o $@
shell: $(OUT)/qjs-sm

# the host: plain C against the real quickjs.h, plus the unmodified example module
$(OUT)/sm-qjs-test: $(HERE)sm-qjs-test.c $(QJS)/examples/point.c $(OUT)/libqjs-sm.so
	$(CC) -g -I$(QJS) -c $(QJS)/examples/point.c -o $(OUT)/point.o
	$(CC) -g -I$(QJS) -c $(HERE)sm-qjs-test.c -o $(OUT)/sm-qjs-test.o
	$(CXX) $(OUT)/sm-qjs-test.o $(OUT)/point.o -L$(OUT) -lqjs-sm -Wl,-rpath,$(OUT) -lm -o $@

# test_point.js with its ES import replaced: the host puts Point on the global object
$(OUT)/test_point_sm.js: $(QJS)/examples/test_point.js
	@mkdir -p $(OUT)
	sed '/^import /d' $< > $@
test: $(OUT)/sm-qjs-test $(OUT)/test_point_sm.js
	$(OUT)/sm-qjs-test $(OUT)/test_point_sm.js

# JS_*, js_* and __JS_* functions defined by the wrapper
syms: $(OUT)/libqjs-sm.so
	@nm -D --defined-only $< | awk '$$2=="T" && ($$3 ~ /^(JS_|js_|__JS_|lre_)/) {print $$3}' | sort

clean:
	rm -f $(OUT)/libqjs-sm.so $(OUT)/sm-qjs-test $(OUT)/*.o $(OUT)/test_point_sm.js
.PHONY: all check test syms clean shell
