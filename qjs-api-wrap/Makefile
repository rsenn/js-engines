# builds the three experiment wrappers; per engine: make -f jsc.mk | v8.mk | spidermonkey.mk [check]
all check clean:
	$(MAKE) -f $(dir $(abspath $(lastword $(MAKEFILE_LIST))))jsc.mk $@
	$(MAKE) -f $(dir $(abspath $(lastword $(MAKEFILE_LIST))))v8.mk $@
	$(MAKE) -f $(dir $(abspath $(lastword $(MAKEFILE_LIST))))spidermonkey.mk $@
.PHONY: all check clean
