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

# libv8_monolith.a is not PIC (GCC, initial-exec TLS), so it cannot go into a
# shared object; the wrapper is built as an object until V8 is rebuilt with PIC
all: $(OUT)/qjs-v8.o
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)v8-qjs-wrap.cpp
$(OUT)/qjs-v8.o: $(HERE)v8-qjs-wrap.cpp
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@
clean:
	rm -f $(OUT)/qjs-v8.o
.PHONY: all check clean
