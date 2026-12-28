/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef OSS_LINUX_LOCAL_CONFIG_H
#define OSS_LINUX_LOCAL_CONFIG_H

#define CONFIG_OSS_GRC_MIN_QUALITY 3
#define CONFIG_OSS_GRC_MAX_QUALITY 3
#define CONFIG_OSS_MIDI
#ifdef CONFIG_OSS_VMIX
#define OSS_CONFIG_OPTIONS "--config-vmix=FIXEDPOINT"
#else
#define OSS_CONFIG_OPTIONS "--config-vmix=DISABLED"
#endif

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define OSS_BIG_ENDIAN
#else
#define OSS_LITTLE_ENDIAN
#endif

#endif
