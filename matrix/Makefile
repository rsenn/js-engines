# Build matrix (shell + make only): the N-API adapter/loader, generated ESM shims for the prebuilt QuickJS modules, and
# per-runtime hooks so that `import 'stk'` works in Bun, Node and Deno (and the SpiderMonkey row, still partial).
#   make -C matrix            adapter + ESM shims + import map
#   make -C matrix check      import every module on every runtime found
#   matrix/bin/qjs-run bun    REPL (also node, deno)
#   make -C matrix MODDIR=/path/to/modules  OUT=...
HERE    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
ROOT    := $(abspath $(HERE)..)
OUT     ?= $(ROOT)/build/matrix
MODDIR  ?= /usr/local/lib/x86_64-linux-gnu/quickjs
QJS     ?= $(HOME)/Sources/quickjs
ADAPTER := $(ROOT)/build/qjs-api-wrap/qjs-napi.node
ESM     := $(OUT)/esm
# RUNTIMES: runtimes to use (default: all found); MODULES: only these modules (default: all);
# SKIP: modules never wrapped (imgui: broken/unmaintained, ffi: Bun and Deno have their own FFI)
SKIP     ?= imgui ffi
MODULES  ?= $(filter-out $(SKIP),$(patsubst %.so,%,$(notdir $(wildcard $(MODDIR)/*.so))))
RUNTIMES ?= $(foreach r,bun node deno,$(if $(shell command -v $(r) 2>/dev/null),$(r)))
PROBE   := $(patsubst deno,deno run -A,$(firstword $(RUNTIMES)))
RESERVED := default|class|function|delete|new|var|let|const|if|else|for|while|do|switch|case|return|this|typeof|void|with|yield|await|import|export|in|of|null|true|false|enum|super|try|catch|finally|throw|break|continue|debugger|instanceof|static|interface|package|private|protected|public|implements

all: esm

help:
	@echo "matrix: Bun/Node/Deno import the prebuilt QuickJS modules by bare name (N-API adapter + ESM shims)"
	@echo "runtimes found : $(or $(RUNTIMES),none)"
	@echo "module dir     : $(MODDIR)"
	@echo "skipped (SKIP) : $(SKIP)"
	@if [ -f $(ESM)/modules.txt ]; then echo "available      : $$(tr '\n' ' ' < $(ESM)/modules.txt)"; \
	  echo "not loadable   :"; sed 's/^/  /' $(ESM)/skipped.txt 2>/dev/null; \
	else echo "available      : (run 'make -C matrix' first)"; fi
	@echo "targets        : all (build), check (import every module on every runtime), test (qjs-* conformance tests), sm, clean, help"
	@echo "select         : make -C matrix RUNTIMES='bun deno' MODULES='stk opencv nanovg' check"
	@echo "repl           : matrix/bin/qjs-run bun|node|deno   (then: await import('stk'))"

adapter: $(ADAPTER)
$(ADAPTER): $(ROOT)/qjs-api-wrap/napi-qjs-wrap.cpp $(ROOT)/qjs-api-wrap/napi.mk
	$(MAKE) -f $(ROOT)/qjs-api-wrap/napi.mk loader QJS=$(QJS)

# one ESM file per loadable module: default export = the exports object, plus a named export per valid identifier
esm: $(ADAPTER) $(HERE)probe.mjs
	@test -n "$(PROBE)" || { echo "no bun, node or deno found" >&2; exit 1; }
	@mkdir -p $(ESM); rm -f $(ESM)/*.mjs $(ESM)/modules.txt $(ESM)/skipped.txt $(ESM)/shims.txt
	@for f in $(HERE)shims/*.mjs; do n=$$(basename $$f .mjs); sed 's|@ADAPTER@|$(ADAPTER)|' $$f > $(ESM)/$$n.mjs; mkdir -p $(OUT)/node_modules/$$n; ln -sf $(ESM)/$$n.mjs $(OUT)/node_modules/$$n/index.mjs; \
	  printf '{"name":"%s","type":"module","main":"index.mjs"}' $$n > $(OUT)/node_modules/$$n/package.json; echo $$n >> $(ESM)/shims.txt; done
	@echo '{"imports": {' > $(ESM)/importmap.json; sep=''; for n in $$(cat $(ESM)/shims.txt); do printf '%s"%s": "file://%s/%s.mjs"' "$$sep" "$$n" "$(ESM)" "$$n" >> $(ESM)/importmap.json; sep=', '; done; \
	for n in $(MODULES); do \
	  so=$(MODDIR)/$$n.so; \
	  r=$$($(PROBE) $(HERE)probe.mjs $(ADAPTER) $$so 2>&1 | tail -1); \
	  case "$$r" in \
	  OK*) names=$$(echo "$${r#OK}" | tr ' ' '\n' | grep -E '^[A-Za-z_$$][A-Za-z0-9_$$]*$$' | grep -vxE '$(RESERVED)' | sort -u | tr '\n' ',' | sed 's/,$$//'); \
	       { echo "import { createRequire } from 'node:module';"; \
	         echo "const m = createRequire(import.meta.url)('$(ADAPTER)').load('$$so');"; \
	         echo "export default m;"; \
	         [ -n "$$names" ] && echo "export const { $$names } = m;"; } > $(ESM)/$$n.mjs; \
	       mkdir -p $(OUT)/node_modules/$$n; ln -sf $(ESM)/$$n.mjs $(OUT)/node_modules/$$n/index.mjs; \
	       printf '{"name":"%s","type":"module","main":"index.mjs"}' $$n > $(OUT)/node_modules/$$n/package.json; \
	       ln -sfn $$n $(OUT)/node_modules/$$n.so; \
	       echo $$n >> $(ESM)/modules.txt; \
	       printf '%s"%s": "file://%s/%s.mjs"' "$$sep" "$$n" "$(ESM)" "$$n" >> $(ESM)/importmap.json; sep=', '; \
	       echo "  $$n: ok";; \
	  *)   echo "$$n: $${r#FAIL }" >> $(ESM)/skipped.txt; echo "  $$n: SKIPPED ($${r#FAIL })";; \
	  esac; \
	done; echo '}}' >> $(ESM)/importmap.json

# every module imported by bare name on every runtime found (the SpiderMonkey row is still partial)
check: esm
	@fail=0; for rt in $(RUNTIMES); do echo "== $$rt"; $(HERE)bin/qjs-run $$rt $(HERE)smoke.mjs || fail=1; done; \
	echo "== spidermonkey: partial (point.c-level API only), see TODO section 7"; exit $$fail
# conformance tests of the qjs-* projects on every runtime (nanovg: pixel dump compared with qjsm)
test: esm
	$(HERE)tests/nanovg-render.sh $(RUNTIMES)
sm:
	$(MAKE) -C $(ROOT)/poc test
clean:
	rm -rf $(OUT)
.PHONY: help all adapter esm check test sm clean
