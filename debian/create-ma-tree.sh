#!/bin/bash
# Stage the same source layout for DKMS and module-assistant. Leave generated
# Kbuild files and any local driver selection out of the source packages.
set -euo pipefail
shopt -s nullglob
dest=${1:?expected destination directory}
build=${2:?expected configured userspace build directory}

mkdir -p "$dest"
cp --parents Kbuild Kconfig buildid.dat include/{soundcard,oss_userdev_exports}.h \
    kernel/{framework,drv}/Kbuild kernel/OS/Linux/{*.[ch],wrapper/*.h} \
    kernel/framework/*/*.{c,h,inc} kernel/framework/include/ossddk/*.{h,PHh} \
    setup/gen_driver_linux.inc setup/Linux/kbuild/*.[ch] \
    setup/Linux/oss/build/*.{c,h,inc} "$dest/"
cp "$build/build.id" "$dest/"

while read -r name; do
    [[ $name == osscore ]] && continue
    dir=kernel/drv/$name
    files=("$dir"/*.{c,h,inc})
    for metadata in "$dir"/.{name,devices,config,params}; do
        if [[ -f $metadata ]]; then
            files+=("$metadata")
        fi
    done
    cp --parents "${files[@]}" "$dest/"
done < <(sed -n 's/^BUILT_MODULE_NAME\[[0-9]*\]="\([^"]*\)"/\1/p' debian/oss4-dkms.dkms.in)
