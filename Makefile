# js-engines top-level Makefile: configuration and the build of the stack (the engines are
# built by build-*.sh). `make help` prints the targets and variables (tools/kconfig/help.txt).
#
# The configuration language and its frontends are Buildroot's copy of the kernel's kconfig,
# vendored in tools/kconfig (see tools/kconfig/README.md). The menu is Config.in. The tools are
# built on first use into build/kconfig with the host compiler.

TOPDIR := $(CURDIR)
KCONFIG_DIR := tools/kconfig
KCONFIG_BUILD := $(TOPDIR)/build/kconfig
CONFIG_IN := Config.in
HOSTCC ?= gcc
DEFCONFIG ?= defconfig

# The Buildroot copy of kconfig reads the config file name from BR2_CONFIG (not KCONFIG_CONFIG)
# and resolves `source` lines against srctree.
CONFIG_ENV := srctree=$(TOPDIR) BR2_CONFIG=$(TOPDIR)/.config

.DEFAULT_GOAL := help

# one make call per tool: a call with two goals (conf and mconf) fails in the lxdialog flags
$(KCONFIG_BUILD)/%onf:
	@mkdir -p $(@D)/lxdialog
	@$(MAKE) --no-print-directory -C $(KCONFIG_DIR) -f Makefile.br CONFIG_SHELL=/bin/sh \
	    CC="$(HOSTCC)" HOSTCC="$(HOSTCC)" obj=$(@D) $(@F) >$(@D)/$(@F).log 2>&1 || \
	    { cat $(@D)/$(@F).log; echo "building $(@F) failed (needs libncurses-dev for mconf/nconf)"; exit 1; }

.PHONY: menuconfig nconfig xconfig gconfig config
menuconfig: $(KCONFIG_BUILD)/mconf
	@$(CONFIG_ENV) $< $(CONFIG_IN)
nconfig: $(KCONFIG_BUILD)/nconf
	@$(CONFIG_ENV) $< $(CONFIG_IN)
xconfig: $(KCONFIG_BUILD)/qconf
	@$(CONFIG_ENV) $< $(CONFIG_IN)
gconfig: $(KCONFIG_BUILD)/gconf
	@$(CONFIG_ENV) $< $(CONFIG_IN)
config: $(KCONFIG_BUILD)/conf
	@$(CONFIG_ENV) $< $(CONFIG_IN)

.PHONY: oldconfig olddefconfig syncconfig
oldconfig olddefconfig syncconfig: $(KCONFIG_BUILD)/conf
	@$(CONFIG_ENV) $< --$@ $(CONFIG_IN)

.PHONY: allyesconfig allnoconfig alldefconfig randconfig
allyesconfig allnoconfig alldefconfig randconfig: $(KCONFIG_BUILD)/conf
	@$(CONFIG_ENV) $< --$@ $(CONFIG_IN)
	@$(CONFIG_ENV) $< --olddefconfig $(CONFIG_IN) >/dev/null

.PHONY: defconfig
defconfig: $(KCONFIG_BUILD)/conf
	@$(CONFIG_ENV) $< --defconfig=$(DEFCONFIG) $(CONFIG_IN)

# make musl_defconfig loads configs/musl_defconfig
%_defconfig: $(KCONFIG_BUILD)/conf
	@test -f configs/$@ || { echo "no configs/$@"; exit 1; }
	@$(CONFIG_ENV) $< --defconfig=configs/$@ $(CONFIG_IN)

.PHONY: savedefconfig
savedefconfig: $(KCONFIG_BUILD)/conf
	@$(CONFIG_ENV) $< --savedefconfig=$(DEFCONFIG) $(CONFIG_IN)

.PHONY: cmake-args
cmake-args:
	@test -f .config || { echo "no .config: run make menuconfig or make <name>_defconfig first"; exit 1; }
	@sh $(KCONFIG_DIR)/config2cmake.sh .config

.PHONY: check-config
check-config:
	@sh $(KCONFIG_DIR)/check-options.sh $(CHECKFLAGS)

# the packaging step of the Android app target on its own (after make stack STACKFLAGS=--build)
.PHONY: apk
apk:
	@bash android-app/build-apk.sh

.PHONY: toolchains toolchain-file toolchain-files
toolchains:
	@bash $(KCONFIG_DIR)/toolchains.sh list | column -t -s '	'
toolchain-files:
	@bash $(KCONFIG_DIR)/toolchains.sh gen-all
toolchain-file:
	@bash $(KCONFIG_DIR)/toolchains.sh gen $(TC)

# the verbs: CONFIG is expanded to a full config first (expand-config.sh), then stack.sh/package.sh run on it
CONFIG ?=
STACKRUN = c=$$(sh $(KCONFIG_DIR)/expand-config.sh '$(CONFIG)' '$(KCONFIG_BUILD)/conf') && bash $(KCONFIG_DIR)/stack.sh
SELECT = $(if $(DRYRUN),-n) $(if $(ONLY),--only $(ONLY)) $(if $(ENGINES),--engines)

.PHONY: plan configure all install package clean
plan configure all install clean package: $(KCONFIG_BUILD)/conf
plan:
	@$(STACKRUN) -n $(SELECT) $$c
configure:
	@$(STACKRUN) $(SELECT) $$c
all:
	@$(STACKRUN) --build $(SELECT) $$c
install:
	@$(STACKRUN) $(if $(DESTDIR),--stage $(DESTDIR),--install) $(SELECT) $$c
clean:
	@$(STACKRUN) --clean $(SELECT) $$c
package:
	@c=$$(sh $(KCONFIG_DIR)/expand-config.sh '$(CONFIG)' '$(KCONFIG_BUILD)/conf') && bash $(KCONFIG_DIR)/package.sh $(if $(NOBUILD),--no-build) $(if $(NAME),--name $(NAME)) $(if $(ROOT),--root $(ROOT)) $(PACKAGEFLAGS) $$c

.PHONY: stack stack-clean
stack:
	@bash $(KCONFIG_DIR)/stack.sh $(STACKFLAGS)

# remove the build directories and in-source cmake debris of the projects of .config (STACKFLAGS="-n" lists them)
stack-clean:
	@bash $(KCONFIG_DIR)/stack.sh --clean $(STACKFLAGS)

.PHONY: kconfig-clean
# local copies of the target sysroots (tools/sysroot/sysroot.sh): SYSROOT_DIR (default ~/sysroots), NO_STATIC=1, SYSROOTFLAGS="-n"
.PHONY: sysroot-pi sysroot-termux sysroots
sysroot-pi sysroot-termux: sysroot-%:
	@bash tools/sysroot/sysroot.sh $(SYSROOTFLAGS) $*

sysroots: sysroot-pi sysroot-termux

# an old Debian by debootstrap for portable binaries (needs root; run it yourself): make sysroot-bullseye
.PHONY: sysroot-bullseye sysroot-buster
sysroot-bullseye sysroot-buster: sysroot-%:
	@bash tools/sysroot/debian-sysroot.sh $(SYSROOTFLAGS) $*

kconfig-clean:
	rm -rf $(KCONFIG_BUILD)

.PHONY: help
help:
	@if [ -t 1 ]; then sed -e 's/^\([A-Z][A-Za-z ,]*\)$$/\x1b[1m\1\x1b[0m/' -e '1s/^\([^:]*\):/\x1b[1m\1\x1b[0m:/' $(KCONFIG_DIR)/help.txt; else cat $(KCONFIG_DIR)/help.txt; fi
