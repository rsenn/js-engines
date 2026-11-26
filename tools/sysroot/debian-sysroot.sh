#!/bin/bash
# debian-sysroot.sh [-n] [SUITE] - an old Debian as a sysroot for the most compatible x86_64 (or aarch64) binaries.
#
# debootstrap puts a Debian SUITE (default bullseye, glibc 2.31; buster is 2.28) into /opt/debian-<suite>
# (default /opt/debian-<suite>, DEBIAN_SYSROOT_DIR changes the /opt) with the -dev packages the stack links against. toolchains.sh then lists it as
# `clang-debian-<suite>` (host clang --target + lld against it, like clang-pi) and `make package` reports the glibc needed.
# Needs root for debootstrap (run it yourself: `! make sysroot-bullseye`); the tree is chowned to you afterwards.
#   -n        print the commands only
# ARCH (default amd64), PACKAGES (extra -dev packages, space separated), MIRROR (default deb.debian.org/debian).
set -eu
dry=0; [ "${1:-}" = -n ] && { dry=1; shift; }
suite=${1:-bullseye}
arch=${ARCH:-amd64}
dest=${DEBIAN_SYSROOT_DIR:-/opt}/debian-$suite
pk=${PACKAGES:-}
base="libc6-dev,libstdc++-10-dev,libgcc-10-dev,linux-libc-dev,zlib1g-dev,libssl-dev,libasound2-dev,libx11-dev,libxrandr-dev,libxinerama-dev,libxcursor-dev,libxi-dev,libgl1-mesa-dev,libpng-dev,libjpeg-dev,libpulse-dev,libjack-dev,pkg-config"
[ "$suite" = buster ] && base=${base//-10-/-8-}
inc=$base${pk:+,${pk// /,}}
cmd=(sudo debootstrap --arch="$arch" --variant=minbase --include="$inc" "$suite" "$dest" "${MIRROR:-http://deb.debian.org/debian}")
echo "${cmd[*]}"
[ "$dry" = 1 ] && { echo "then: sudo chown -R $(id -un): $dest"; exit 0; }
command -v debootstrap >/dev/null || { echo "install it first: sudo apt install debootstrap" >&2; exit 1; }
[ -e "$dest" ] && { echo "$dest exists: remove it or pick another SYSROOT_DIR" >&2; exit 1; }
mkdir -p "$(dirname "$dest")" 2>/dev/null || sudo mkdir -p "$(dirname "$dest")"
"${cmd[@]}"
sudo chown -R "$(id -un):$(id -gn)" "$dest"
bash "$(dirname "$0")/relink.sh" "$dest"
echo "done: $dest; make toolchains should list clang-debian-$suite"
