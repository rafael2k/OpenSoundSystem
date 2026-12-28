/* Minimal host environment for single-threaded audio regression tests. */
#ifndef TEST_OSS_CONFIG_H
#define TEST_OSS_CONFIG_H
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <soundcard.h>

typedef uint64_t oss_uint64_t;
typedef int64_t oss_int64_t;
typedef unsigned long oss_native_word;
typedef int oss_dma_handle_t, oss_mutex_t;
typedef void oss_device_t;
typedef struct _dmap_t dmap_t;
typedef int *ioctl_arg;
struct fileinfo { int mode; };
struct _audiodrv_t {
    int (*adrv_get_output_pointer)(int, dmap_t *, int);
    int (*adrv_get_input_pointer)(int, dmap_t *, int);
    int (*adrv_local_qlen)(int);
    int (*adrv_set_format)(int, int);
    int (*adrv_set_channels)(int, int);
};
#include <audio_core.h>

static adev_t *devices[2];
adev_t **audio_engines = devices;
#define MUTEX_ENTER_IRQDISABLE(lock, flags) ((flags) = 0)
#define MUTEX_EXIT_IRQRESTORE(lock, flags) ((void)(flags))
#define DDB(x)
#define cmn_err(...) ((void)0)
#endif
