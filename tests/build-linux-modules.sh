#!/bin/bash
# Run in a clean checkout, using the same build layout as the Debian DKMS package.
set -euo pipefail
headers=${1:-/lib/modules/$(uname -r)/build}
headers=$(realpath "$headers")
jobs=${JOBS:-4}

make -f debian/rules stamp-prepare-oss4 stamp-source-oss4
(
    cd build-tree/modules/oss4
    make -j"$jobs" -C "$headers" M="$PWD/core" modules
    make -C drivers osscore_symbols.inc
    make -j"$jobs" -C "$headers" M="$PWD/drivers" modules
)

# A driver built by kbuild but absent from this list won't be installed.
export LC_ALL=C
diff -u <(sed -n 's/^BUILT_MODULE_NAME\[[0-9]*\]="\([^"]*\)"/\1.ko/p' debian/oss4-dkms.dkms.in | sort) \
        <(find build-tree/modules/oss4 -name '*.ko' -printf '%f\n' | sort)
