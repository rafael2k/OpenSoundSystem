#!/bin/bash
# Run in a clean checkout. Test both direct Kbuild and the packaged source tree.
set -euo pipefail
headers=$(realpath "${1:-/lib/modules/$(uname -r)/build}")
jobs=${JOBS:-4}
export LC_ALL=C

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n 's/^BUILT_MODULE_NAME\[[0-9]*\]="\([^"]*\)"/\1.ko/p' \
    debian/oss4-dkms.dkms.in | sort > "$tmp/expected"

build_modules() {
    local tree=$1
    make -j"$jobs" -C "$headers" M="$tree" modules
    diff -u "$tmp/expected" <(find "$tree" -maxdepth 1 -name '*.ko' -printf '%f\n' | sort)
    # A single modpost must resolve references to the core.
    grep -qw oss_register_chrdev "$tree/Module.symvers"
    test ! -e "$tree/osscore_symbols.inc"
}

# Stage before building so the portable configure script sees pristine inputs.
make -f debian/rules stamp-source-oss4
build_modules "$PWD"
tree="$PWD/build-tree/modules/oss4"
build_modules "$tree"
cmp "$tree/oss_usb_module.c" oss_usb_module.c
cmp "$tree/oss_hdaudio_module.c" oss_hdaudio_module.c

# Clean and reconfigure only a temporary copy of the package.
cp -a "$tree" "$tmp/oss4"
cd "$tmp"
make -C "$headers" M="$tmp/oss4" clean
test ! -e oss4/oss_usb_module.c
test ! -e oss4/oss_usb_cfg.h
test ! -e oss4/setup/Linux/kbuild/oss-gen
printf '%s\n' CONFIG_OSS4_HDAUDIO=y CONFIG_OSS4_USB=y > selected
KCONFIG_CONFIG="$tmp/oss4/oss.config" KCONFIG_ALLCONFIG="$tmp/selected" \
    "$headers/scripts/kconfig/conf" --allnoconfig oss4/Kconfig
printf '%s\n' oss_hdaudio.ko oss_usb.ko osscore.ko > expected
build_modules "$tmp/oss4"
if grep -q 'vmix_core/' oss4/osscore.mod; then
    echo 'vmix built despite being disabled' >&2
    exit 1
fi

# A metadata change should regenerate only its own driver.
touch marker
touch oss4/kernel/drv/oss_usb/.params
build_modules "$tmp/oss4"
test oss4/oss_usb_module.c -nt marker
test ! oss4/oss_hdaudio_module.c -nt marker
