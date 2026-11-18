# builds the experiment wrappers; per engine: make -f jsc.mk | v8.mk | spidermonkey.mk | napi.mk [check|test]
HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
all check clean:
	$(MAKE) -f $(HERE)jsc.mk $@
	$(MAKE) -f $(HERE)v8.mk $@
	$(MAKE) -f $(HERE)spidermonkey.mk $@
	$(MAKE) -f $(HERE)napi.mk $@
.PHONY: all check clean
