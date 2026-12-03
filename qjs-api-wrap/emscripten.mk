# Experiment: emscripten-qjs-wrap.cpp + emscripten-qjs-lib.js = the QuickJS C API on the JS engine of an Emscripten
# host (browser, AudioWorklet, node); an unmodified QuickJS C module compiles to WASM and loads through qjs_load_module
#   make -f emscripten.mk            build $(OUT)/em-point.js/.wasm from examples/point.c
#   make -f emscripten.mk test       run test_point.js against it under node (memory-limited)
#   make -f emscripten.mk test-all   also sndobj, stk (qjs-sound, unmodified) and a worklet-like scope run
#   make -f emscripten.mk check      syntax-only compile of the shim
# Needs emcc: EMSDK=/mnt/data/opt/emsdk (sourced by the rules). Module(s) linked in: MOD (init: js_init_module_<MOD>).
HERE   := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT   := $(abspath $(HERE)..)
OUT    := $(ROOT)/build/qjs-api-wrap/em
QJS    ?= $(HOME)/Sources/quickjs
EMSDK  ?= /mnt/data/opt/emsdk
EMENV  := . $(EMSDK)/emsdk_env.sh >/dev/null 2>&1
MOD    ?= point
# the module's init function must be named js_init_module_$(MOD): point.c is built with -DJS_SHARED_LIBRARY off
# C++ exceptions: quickjs-stk.cpp catches stk::StkError; without this a throw aborts the whole instance (kills an AudioWorklet)
EXFLAGS ?= -fwasm-exceptions
CFLAGS := -O2 -g0 -I$(QJS) $(EXFLAGS)
comma := ,
LINK   := $(EXFLAGS) -sMODULARIZE=1 -sEXPORT_NAME=createQjs -sINITIAL_MEMORY=67108864 -sALLOW_MEMORY_GROWTH=0 -sSTACK_SIZE=1048576 \
          -sENVIRONMENT=web,worker,node -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPF32,HEAPF64,UTF8ToString,ccall \
          -sINCOMING_MODULE_JS_API=wasmBinary,print,printErr,locateFile,instantiateWasm,onAbort -sEXPORTED_FUNCTIONS=_malloc,_free,_qjs_load_module --js-library $(HERE)emscripten-qjs-lib.js
SHIM   := -DQJS_MODULE_LIST='X($(MOD))'

all: $(OUT)/em-$(MOD).js
check:
	$(EMENV); em++ -std=c++17 $(CFLAGS) $(SHIM) -fsyntax-only $(HERE)emscripten-qjs-wrap.cpp
$(OUT)/em-$(MOD).js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(QJS)/examples/$(MOD).c
	@mkdir -p $(OUT)
	$(EMENV); emcc $(CFLAGS) -Djs_init_module=js_init_module_$(MOD) -c $(QJS)/examples/$(MOD).c -o $(OUT)/$(MOD).o
	$(EMENV); em++ -std=c++17 $(CFLAGS) $(SHIM) -c $(HERE)emscripten-qjs-wrap.cpp -o $(OUT)/emscripten-qjs-wrap.o
	$(EMENV); em++ $(OUT)/$(MOD).o $(OUT)/emscripten-qjs-wrap.o $(LINK) -o $@

# qjs-sound's quickjs-sndobj.cpp, unmodified (QS = the qjs-sound tree, read only; libsndobj.a from its wasm/ build)
QS     ?= $(QJS)/qjs-sound
QSB    ?= $(QS)/build/wasm
QSINC  := -I$(QS)/cmake -I$(QS) -I$(QS)/third_party/sndobj/include -I$(QS)/third_party/sndobj/src
SNDOBJ_OBJS := $(OUT)/qs-sndobj.o $(OUT)/qs-js-utils.o $(OUT)/qs-js-typedarray.o
$(OUT)/qs-sndobj.o: $(QS)/quickjs-sndobj.cpp
	@mkdir -p $(OUT)
	$(EMENV); em++ -std=c++17 $(CFLAGS) -w $(QSINC) -c $< -o $@
$(OUT)/qs-js-utils.o: $(QS)/js-utils.c
	$(EMENV); emcc $(CFLAGS) -w $(QSINC) -c $< -o $@
$(OUT)/qs-js-typedarray.o: $(QS)/js-typedarray.c
	$(EMENV); emcc $(CFLAGS) -w $(QSINC) -c $< -o $@
$(OUT)/em-sndobj.js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(SNDOBJ_OBJS) $(QSB)/libsndobj.a
	$(EMENV); em++ -std=c++17 $(CFLAGS) -DQJS_MODULE_LIST='X(sndobj)' -c $< -o $(OUT)/emscripten-qjs-wrap-sndobj.o
	$(EMENV); em++ $(OUT)/emscripten-qjs-wrap-sndobj.o $(SNDOBJ_OBJS) $(QSB)/libsndobj.a $(LINK) -o $@
sndobj: $(OUT)/em-sndobj.js
# a build for an AudioWorkletGlobalScope: no environment detection, no fetch (the host passes the wasm bytes as Module.wasmBinary)


$(OUT)/em-sndobj-worklet.js: $(OUT)/em-sndobj.js
	$(EMENV); em++ $(OUT)/emscripten-qjs-wrap-sndobj.o $(SNDOBJ_OBJS) $(QSB)/libsndobj.a $(subst -sENVIRONMENT=web$(comma)worker$(comma)node,-sENVIRONMENT=web$(comma)shell,$(LINK)) -o $@
sndobj-worklet: $(OUT)/em-sndobj-worklet.js

# qjs-sound's quickjs-stk.cpp, unmodified, with libstk.a (the Rt* IO classes are not in the wasm libstk.a: see the qjs-sound plan)
STKINC := -DUSE_STK -D__OS_LINUX__ -D__LITTLE_ENDIAN__ -I$(QS)/cmake -I$(QS) -I$(QS)/third_party/stk/include
# until qjs-sound's wasm/shims/ provide RtWvIn/RtWvOut/RtMidi*/RtAudio, those symbols stay unresolved (they abort when called)
STK_UNDEF ?= -sERROR_ON_UNDEFINED_SYMBOLS=0 -Wl,--unresolved-symbols=ignore-all
STK_OBJS := $(OUT)/qs-stk.o $(OUT)/qs-js-utils.o $(OUT)/qs-js-typedarray.o
$(OUT)/qs-stk.o: $(QS)/quickjs-stk.cpp
	@mkdir -p $(OUT)
	$(EMENV); em++ -std=c++17 $(CFLAGS) -w $(STKINC) -c $< -o $@
$(OUT)/em-stk.js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(STK_OBJS) $(QSB)/libstk.a
	$(EMENV); em++ -std=c++17 $(CFLAGS) -DQJS_MODULE_LIST='X(stk)' -c $< -o $(OUT)/emscripten-qjs-wrap-stk.o
	$(EMENV); em++ $(OUT)/emscripten-qjs-wrap-stk.o $(STK_OBJS) $(QSB)/libstk.a $(LINK) $(STK_UNDEF) -o $@
stk: $(OUT)/em-stk.js

# qjs-modules (the web-portable ones, unmodified): the driver that completes the C API of the shim (Promise, BigInt, Eval, ...)
QM      ?= $(QJS)/qjs-modules
QM_MODS ?= pointer predicate deep repeater path queue list lexer inspect
# compiled in, not loadable by name: lexer.c already registers the Location class (a second js_init_module_location aborts)
QM_LIB  ?= location
QM_SRC  ?= async-closure base64 bitset buffer-utils char-utils debug iteration js-utils lexer list-utils location ng-regexp path-lib path-sys \
           pointer predicate property-enumeration queue stream-utils token utils vector virtual-properties vtparse walk wasm-sections
QMINC   := -I$(QM)/include -I$(QM) -I$(QM)/third_party -I$(QM)/third_party/libutf/include -I$(QJS) -I$(QS)/cmake -DJS_SHARED_LIBRARY
QMX     := $(foreach m,$(QM_MODS),X($(m)))
# qjs-modules calls function pointers through casts of another signature (stream-utils.c writer_free: a 1-argument
# finalizer called as a 2-argument one), which native code tolerates and wasm traps on
QM_LINK ?= -sEMULATE_FUNCTION_POINTER_CASTS=1
QMDIR   := $(OUT)/qm
QMOBJS  := $(addprefix $(QMDIR)/m-,$(addsuffix .o,$(QM_MODS) $(QM_LIB))) $(addprefix $(QMDIR)/s-,$(addsuffix .o,$(QM_SRC))) \
           $(QMDIR)/cutils.o $(QMDIR)/libutf.o $(QMDIR)/libregexp.o $(QMDIR)/libunicode.o $(QMDIR)/qsort_r.o
$(QMDIR)/m-%.o: $(QM)/quickjs-%.c
	@mkdir -p $(QMDIR)
	$(EMENV); emcc $(CFLAGS) -w $(QMINC) -Djs_init_module=js_init_module_$* -c $< -o $@
$(QMDIR)/s-%.o: $(QM)/src/%.c
	@mkdir -p $(QMDIR)
	$(EMENV); emcc $(CFLAGS) -w $(QMINC) -c $< -o $@
$(QMDIR)/cutils.o: $(QJS)/cutils.c
	$(EMENV); emcc $(CFLAGS) -w -DCONFIG_VERSION='"0"' -I$(QJS) -c $< -o $@
$(QMDIR)/libregexp.o: $(QJS)/libregexp.c
	$(EMENV); emcc $(CFLAGS) -w -DCONFIG_VERSION='"0"' -I$(QJS) -c $< -o $@
$(QMDIR)/libunicode.o: $(QJS)/libunicode.c
	$(EMENV); emcc $(CFLAGS) -w -DCONFIG_VERSION='"0"' -I$(QJS) -c $< -o $@
$(QMDIR)/libutf.o: $(QM)/third_party/libutf/src/libutf.c
	$(EMENV); emcc $(CFLAGS) -w -I$(QM)/third_party/libutf/include -c $< -o $@
$(QMDIR)/qsort_r.o: $(QM)/src/compat/qsort_r.c
	$(EMENV); emcc $(CFLAGS) -w -c $< -o $@
$(OUT)/em-modules.js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(QMOBJS)
	$(EMENV); em++ -std=c++17 $(CFLAGS) -DQJS_MODULE_LIST='$(QMX)' -c $< -o $(QMDIR)/wrap.o
	$(EMENV); em++ $(QMDIR)/wrap.o $(QMOBJS) $(LINK) $(QM_LINK) -o $@
modules: $(OUT)/em-modules.js

# every test runs under a memory limit (CLAUDE.md); the sndobj/stk/worklet tests need qjs-sound's wasm/ build (libsndobj.a, libstk.a)
RUN := timeout 60 systemd-run --user --scope -q -p MemoryMax=4G -p MemorySwapMax=0
TESTS := $(ROOT)/tests/emscripten
# both qjs-sound modules in one instance (an AudioWorklet runs one wasm)
SOUND_OBJS := $(OUT)/qs-sndobj.o $(OUT)/qs-stk.o $(OUT)/qs-js-utils.o $(OUT)/qs-js-typedarray.o
$(OUT)/em-sound.js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(SOUND_OBJS) $(QSB)/libsndobj.a $(QSB)/libstk.a
	$(EMENV); em++ -std=c++17 $(CFLAGS) -DQJS_MODULE_LIST='X(sndobj) X(stk)' -c $< -o $(OUT)/emscripten-qjs-wrap-sound.o
	$(EMENV); em++ $(OUT)/emscripten-qjs-wrap-sound.o $(SOUND_OBJS) $(QSB)/libsndobj.a $(QSB)/libstk.a $(LINK) $(STK_UNDEF) -o $@
sound: $(OUT)/em-sound.js

# tests/emscripten/apitest.c: the API calls added for qjs-modules, in isolation
$(OUT)/apitest.o: $(TESTS)/apitest.c
	@mkdir -p $(OUT)
	$(EMENV); emcc $(CFLAGS) -Djs_init_module=js_init_module_apitest -c $< -o $@
$(OUT)/em-apitest.js: $(HERE)emscripten-qjs-wrap.cpp $(HERE)emscripten-qjs-lib.js $(OUT)/apitest.o
	$(EMENV); em++ -std=c++17 $(CFLAGS) -DQJS_MODULE_LIST='X(apitest)' -c $< -o $(OUT)/emscripten-qjs-wrap-apitest.o
	$(EMENV); em++ $(OUT)/emscripten-qjs-wrap-apitest.o $(OUT)/apitest.o $(LINK) -o $@
apitest: $(OUT)/em-apitest.js

test: $(OUT)/em-point.js
	$(RUN) node $(TESTS)/point.mjs $<
test-all: test $(OUT)/em-apitest.js $(OUT)/em-modules.js $(OUT)/em-sndobj.js $(OUT)/em-stk.js $(OUT)/em-sndobj-worklet.js $(OUT)/em-sound.js
	$(RUN) node --expose-gc $(TESTS)/api.mjs $(OUT)/em-apitest.js
	$(RUN) node --expose-gc $(TESTS)/modules.mjs $(OUT)/em-modules.js
	$(RUN) node --expose-gc $(TESTS)/sndobj.mjs $(OUT)/em-sndobj.js
	$(RUN) node --expose-gc $(TESTS)/stk.mjs $(OUT)/em-stk.js
	$(RUN) node $(TESTS)/worklet.mjs $(OUT)/em-sndobj-worklet.js
	$(RUN) node --expose-gc $(TESTS)/both.mjs $(OUT)/em-sound.js
clean:
	rm -rf $(OUT)
.PHONY: apitest modules all check test test-all clean sndobj stk sound sndobj-worklet
