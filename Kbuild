# SPDX-License-Identifier: GPL-2.0-only
# External Linux modules. Build the core and drivers in one modpost pass.
ccflags-y += -DOSS_KBUILD -D_KERNEL -I$(src)/setup/Linux/kbuild \
	-I$(src)/kernel/OS/Linux -I$(src)/kernel/OS/Linux/wrapper \
	-I$(src)/kernel/framework/include -I$(src)/kernel/framework/include/ossddk \
	-I$(src)/setup/Linux/oss/build -I$(src)/include -I$(src) -I$(obj)
# The Linux wrapper uses opaque OSS types instead of the portable definitions.
CFLAGS_REMOVE_setup/Linux/oss/build/osscore.o := -D_KERNEL

# Keep the optional Kconfig selection separate from the portable .config.
-include $(src)/oss.config
ifndef CONFIG_OSS4_CONFIGURED
CONFIG_OSS4_VMIX ?= y
endif

include $(src)/kernel/framework/Kbuild
include $(src)/kernel/drv/Kbuild

# The Debian package supplies its userspace build ID. For a standalone
# build, keep the same timestamp across incremental builds and modules.
targets += timestamp.h buildid.h
quiet_cmd_oss_stamp = GEN     $@
      cmd_oss_stamp = stamp=$$(if test -f $(src)/build.id; then cat $(src)/build.id; \
	else date -u +%Y%m%d%H%M; fi); \
	printf '\043define OSS_COMPILE_DATE "%s"\n\043define osdev_create osdev_create_%s\n' \
	"$$stamp" "$$stamp" > $@

$(obj)/timestamp.h: $(wildcard $(src)/build.id) FORCE
	$(call if_changed,oss_stamp)

quiet_cmd_oss_buildid = GEN     $@
      cmd_oss_buildid = printf '\043define OSS_BUILD_ID "%s"\n\043define __OPENOSS__\n\043define OSS_LICENSE "GPL"\n' \
	"$$(cat $<)" > $@

$(obj)/buildid.h: $(src)/buildid.dat FORCE
	$(call if_changed,oss_buildid)

oss-objects := $(foreach mod,$(obj-m:.o=),$($(mod)-y))
$(addprefix $(obj)/,$(oss-objects)): $(obj)/timestamp.h $(obj)/buildid.h
