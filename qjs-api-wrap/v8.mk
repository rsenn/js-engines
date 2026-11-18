# Experiment: v8-qjs-wrap.cpp against the V8 built by ../build-v8.sh (GCC, monolith)
#   make -f v8.mk check    syntax-only compile
#   make -f v8.mk          build libqjs-v8.so (monolith linked in)
# The V8 defines must match the build (pointer compression etc.), so they are
# taken from the ninja file of d8.
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
V8     := $(ROOT)/v8
V8OUT  := $(V8)/out/x64.release
OUT    := $(ROOT)/build/qjs-api-wrap
V8DEFS := $(shell sed -n 's/^defines = //p' $(V8OUT)/obj/d8.ninja | head -1) -DV8_TLS_USED_IN_LIBRARY
CXX    := g++
CXXFLAGS := -std=gnu++20 -O1 -g -fPIC -fno-rtti -fno-exceptions -Wno-narrowing \
            -I$(V8)/include $(V8DEFS)
LDFLAGS  := -shared -Wl,--whole-archive $(V8OUT)/obj/libv8_monolith.a -Wl,--no-whole-archive -lpthread -ldl

all: $(OUT)/libqjs-v8.so
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)v8-qjs-wrap.cpp
$(OUT)/libqjs-v8.so: $(HERE)v8-qjs-wrap.cpp
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@
clean:
	rm -f $(OUT)/libqjs-v8.so
.PHONY: all check clean
