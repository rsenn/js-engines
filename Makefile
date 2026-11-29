# js-engines top-level Makefile: configuration only (the engines are built by build-*.sh).
#
#   make menuconfig       menu (lxdialog), writes ./.config
#   make nconfig          the same with ncurses       make xconfig  Qt      make gconfig  GTK
#   make config           line-oriented questions
#   make oldconfig | olddefconfig | defconfig [DEFCONFIG=file] | <name>_defconfig (configs/)
#   make savedefconfig    minimal ./defconfig (DEFCONFIG=file for another name)
#   make allyesconfig | allnoconfig | alldefconfig | randconfig
#   make cmake-args       print the cmake -D arguments of .config, one line per project
#   make check-config     compare the menu with the options the qjs-* projects' cmake accepts
#   make package          make stack --stage (build + install into build/package/<name>), then a .tar.gz and a glibc-version report (PACKAGEFLAGS)
#   make toolchains       list the cross compilers and sysroots found; make toolchain-file TC=<id> writes its cmake toolchain file
#   make stack            configure each enabled project with the target's cfg-* helper (STACKFLAGS="-n" dry run, --engines)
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

.PHONY: package
package:
	@bash $(KCONFIG_DIR)/package.sh $(PACKAGEFLAGS)

.PHONY: toolchains toolchain-file
toolchains:
	@bash $(KCONFIG_DIR)/toolchains.sh list | column -t -s '	'
toolchain-file:
	@bash $(KCONFIG_DIR)/toolchains.sh gen $(TC)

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
	@sed -n '3,11p' Makefile | sed 's/^# \{0,1\}//'
	@echo "  make sysroot-pi|sysroot-termux|sysroots  copy the target sysroots from ~/mnt (SYSROOTFLAGS=\"-n\" dry run)"
	@echo "  make kconfig-clean    remove the built kconfig tools (build/kconfig)"
