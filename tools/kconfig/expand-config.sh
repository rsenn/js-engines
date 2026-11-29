#!/bin/sh
# expand-config.sh CONFIG CONF - print the path of a full .config for CONFIG.
#   CONFIG empty        ./.config (the menu's own file), which must exist
#   CONFIG is a file    a defconfig (savedefconfig output) or a full .config, expanded by conf --defconfig
#   CONFIG is a name    configs/<name> or configs/<name>_defconfig (make termux_defconfig's files)
# The expansion goes to build/config/<name>.config, so ./.config is never touched and the options the
# file does not name get their menu defaults. CONF is the built kconfig `conf` binary.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
cd "$top"
c=${1:-}; conf=${2:?conf binary}
if [ -z "$c" ]; then
    [ -f .config ] || { echo "expand-config: no .config: run make menuconfig or make <name>_defconfig, or pass CONFIG=<file>" >&2; exit 1; }
    echo .config; exit 0
fi
for f in "$c" "configs/$c" "configs/${c}_defconfig"; do [ -f "$f" ] && { src=$f; break; }; done
[ -n "${src:-}" ] || { echo "expand-config: no such config: $c (tried $c, configs/$c, configs/${c}_defconfig)" >&2; exit 1; }
mkdir -p build/config
out=build/config/$(basename "$src").config
srctree=$top BR2_CONFIG=$top/$out "$conf" --defconfig="$src" Config.in >/dev/null
echo "$out"
