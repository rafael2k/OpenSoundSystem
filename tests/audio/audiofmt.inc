#include "oss_config.h"
#define OSS_EIO (-5)
#define OSS_ENOSPC (-28)
#define PMALLOC(dev, size) calloc(1, size)
#define VMEM_CHECK(buf, len) assert((len) <= TMP_CONVERT_BUF_SIZE)
#undef DDB
#undef cmn_err
#define DDB(x) do { if (0) { x; } } while (0)
#define cmn_err(level, ...) fprintf(stderr, __VA_ARGS__)
#include "oss_audiofmt.c"
