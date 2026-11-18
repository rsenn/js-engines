# PoC: examples/point.c (unmodified QuickJS C module) running on SpiderMonkey.
#   make -C poc          build everything and run the tests
#   make -C poc clean
QJS    ?= $(HOME)/Sources/quickjs
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
SMOBJ  := $(ROOT)/build/spidermonkey-esr153-obj
OUT    := $(ROOT)/build/poc
CXX    := clang++
CC     := clang
SMFLAGS := -std=gnu++20 -O1 -g -fPIC -fno-rtti -fno-exceptions -w -DXP_UNIX -DXP_LINUX \
           -I$(SMOBJ)/dist/include -I$(QJS) -I$(HERE)
# what the js shell links besides its own sources (js/src/shell/js.list): mfbt,
# mozglue and mozalloc objects, which libjs_static.a leaves to the embedder
SHDIR   := $(SMOBJ)/js/src/shell
GLUE    := $(addprefix $(SHDIR)/,$(filter-out Unified_cpp_js_src_shell% ../editline/%,$(shell cat $(SHDIR)/js.list)))
SMLIBS  := $(GLUE) $(SMOBJ)/js/src/build/libjs_static.a $(SMOBJ)/build/pure_virtual/libpure_virtual.a \
           $(SMOBJ)/x86_64-unknown-linux-gnu/release/libjsrust.a -lz -lpthread -ldl -lm

all: test

$(OUT)/libqjs-sm.so: $(HERE)qjs-sm.cpp $(HERE)qjs-poc.h
	@mkdir -p $(OUT)
	$(CXX) $(SMFLAGS) -shared $< $(SMLIBS) -o $@

# the module is compiled against the real quickjs.h, no changes
$(OUT)/point.so: $(QJS)/examples/point.c
	@mkdir -p $(OUT)
	$(CC) -O1 -g -fPIC -shared -I$(QJS) $< -lm -o $@

$(OUT)/host: $(HERE)host.c $(HERE)qjs-poc.h $(OUT)/libqjs-sm.so
	$(CC) -O1 -g -I$(QJS) -I$(HERE) $< -L$(OUT) -lqjs-sm -Wl,-rpath,$(OUT) -ldl -o $@

# test_point.js, with its ES import replaced by the global the host exposes
# (and a final expression, so the host has something to print)
$(OUT)/test_point.js: $(QJS)/examples/test_point.js
	@mkdir -p $(OUT)
	sed 's|^import .*|const { Point } = point;|' $< > $@
	echo '"norm=" + new Point(3, 4).norm() + " x=" + new Point(7, 1).x' >> $@

test: $(OUT)/host $(OUT)/point.so $(OUT)/test_point.js
	$(OUT)/host $(OUT)/point.so point $(OUT)/test_point.js

clean:
	rm -rf $(OUT)
.PHONY: all test clean
