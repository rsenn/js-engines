# qjs-txiki: the tree install-engine.sh installs, in $(OUT)/txiki: tjs, the shim qjsx.so built with the same engine
# sources and flags, the launcher and the modules. `make -f qjs-api-wrap/txiki.mk` (WRAP_txiki of Config.engines.in).
#   TXIKI=dir     txiki.js source tree (build-txiki.sh: SRC)
#   TXBUILD=dir   its build directory (build-txiki.sh: BUILD)
#   FFI=dir       qjs-ffi checkout, built into modules/ffi.so when present
HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT := $(abspath $(HERE)..)
OUT ?= $(ROOT)/build/qjs-api-wrap
TXIKI ?= $(ROOT)/txiki.js
TXBUILD ?= $(ROOT)/build/txiki
FFI ?= $(HOME)/Sources/qjs-ffi

# values from the menu arrive with a literal ~
override TXIKI := $(patsubst ~/%,$(HOME)/%,$(TXIKI))
override TXBUILD := $(patsubst ~/%,$(HOME)/%,$(TXBUILD))
override FFI := $(patsubst ~/%,$(HOME)/%,$(FFI))

D := $(OUT)/txiki
Q := $(TXIKI)/deps/quickjs
FLAGSMK := $(TXBUILD)/deps/quickjs/CMakeFiles/qjs.dir/flags.make
ENGFLAGS = $(shell sed -n 's/^C_DEFINES = //p;s/^C_FLAGS = //p' $(FLAGSMK))
FFICFLAGS = $(shell pkg-config --cflags libffi)

all: $(D)/qjsx.so $(D)/tjs runner $(if $(wildcard $(FFI)/ffi.c),$(D)/modules/ffi.so)

$(TXBUILD)/tjs:
	@echo "$@ is missing: build txiki.js first (bash build-txiki.sh)" >&2; exit 1
$(D)/tjs: $(TXBUILD)/tjs
	@mkdir -p $(D)
	cp $< $@
$(D)/qjsx.so: $(HERE)txiki-shim.c $(TXBUILD)/tjs
	@mkdir -p $(D)
	$(CC) $(ENGFLAGS) -w -shared -fPIC -DBUILDING_QJS_SHARED -I$(Q) $(FFICFLAGS) $< \
	  $(addprefix $(Q)/,quickjs.c dtoa.c libregexp.c libunicode.c) -o $@ -ldl -lm -lpthread
$(D)/modules/ffi.so: $(wildcard $(FFI)/*.c) $(TXBUILD)/tjs
	@mkdir -p $(@D)
	$(CC) -O2 -shared -fPIC -DJS_SHARED_LIBRARY -D_GNU_SOURCE -I$(Q) -I$(FFI) -I$(FFI)/cmake $(FFICFLAGS) \
	  $(wildcard $(FFI)/*.c) -o $@ -lffi -ldl -lpthread -lm
runner:
	@mkdir -p $(D)/bin $(D)/modules
	cp $(ROOT)/matrix/txiki/load.js $(ROOT)/matrix/txiki/preload.js $(D)/
	cp $(ROOT)/matrix/bin/qjs-txiki $(D)/bin/
clean:
	rm -rf $(D)
.PHONY: all runner clean
