# Experiment: sm-qjs-wrap.cpp against the SpiderMonkey (Firefox ESR 153) built by ../build-spidermonkey.sh
#   make -f spidermonkey.mk check   syntax-only compile
#   make -f spidermonkey.mk         build libqjs-sm.so (static libjs linked in)
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
SMOBJ  := $(ROOT)/build/spidermonkey-esr153-obj
OUT    := $(ROOT)/build/qjs-api-wrap
CXX    := clang++
CXXFLAGS := -std=gnu++20 -O1 -g -fPIC -fno-rtti -fno-exceptions -w -DXP_UNIX -DXP_LINUX -I$(SMOBJ)/dist/include
LDFLAGS  := -shared $(SMOBJ)/js/src/build/libjs_static.a $(SMOBJ)/x86_64-unknown-linux-gnu/release/libjsrust.a -lz -lpthread -ldl -lm

all: $(OUT)/libqjs-sm.so
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)sm-qjs-wrap.cpp
$(OUT)/libqjs-sm.so: $(HERE)sm-qjs-wrap.cpp
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@
clean:
	rm -f $(OUT)/libqjs-sm.so
.PHONY: all check clean
