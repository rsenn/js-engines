# Experiment: jsc-qjs-wrap.cpp against the JavaScriptCore built by ../build-jsc.sh
#   make -f jsc.mk check   syntax-only compile
#   make -f jsc.mk         build libqjs-jsc.so, linked against libJavaScriptCore
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
JSC    := $(ROOT)/build/jsc
OUT    := $(ROOT)/build/qjs-api-wrap
CXX    := clang++
CXXFLAGS := -std=c++17 -O1 -g -fPIC -I$(JSC)/JavaScriptCore/Headers
LDFLAGS  := -shared -L$(JSC)/lib -lJavaScriptCore -Wl,-rpath,$(JSC)/lib

all: $(OUT)/libqjs-jsc.so
check:
	$(CXX) $(CXXFLAGS) -fsyntax-only $(HERE)jsc-qjs-wrap.cpp
$(OUT)/libqjs-jsc.so: $(HERE)jsc-qjs-wrap.cpp
	@mkdir -p $(OUT)
	$(CXX) $(CXXFLAGS) $< $(LDFLAGS) -o $@
clean:
	rm -f $(OUT)/libqjs-jsc.so
.PHONY: all check clean
