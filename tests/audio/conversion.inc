/* Exercise the complete converter selection and GRC3 filter state. */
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

enum { MAX_FRAMES = 5000 };
static short single[MAX_FRAMES * 2], streamed[MAX_FRAMES * 2];

static int convert(int from, int to, int chunk, short *out)
{
    sample_parms src = {.fmt = AFMT_S16_NE, .channels = 2, .rate = from};
    sample_parms dst = {.fmt = AFMT_S16_NE, .channels = 2, .rate = to};
    adev_t dev = {.src_quality = 3};
    dmap_t ring = {0};
    int frames = 0;
    assert(!setup_format_conversions(&dev, &ring, &src, &dst, &src, &dst, dst.fmt));
    assert(ring.convert_func && ring.expand_factor == UNIT_EXPAND * to / from);
    for (int start = 0; start < from / 10; start += chunk) {
        int count = from / 10 - start;
        if (count > chunk)
            count = chunk;
        unsigned char *in = ring.tmpbuf1, *scratch = ring.tmpbuf2;
        short *samples = (short *)in;
        for (int i = 0; i < count; i++) {
            samples[2 * i] = ((start + i) % 97 - 48) * 128;
            samples[2 * i + 1] = 0;
        }
        int bytes = count * 4;
        assert(!ring.convert_func(&dev, &ring, &in, &bytes, &scratch, &src, &dst));
        assert(bytes >= 0 && bytes % 4 == 0 && frames + bytes / 4 <= MAX_FRAMES);
        memcpy(out + frames * 2, in, bytes);
        frames += bytes / 4;
    }
    free(ring.srcstate[0]);
    free(ring.srcstate[1]);
    free(ring.tmpbuf1);
    free(ring.tmpbuf2);
    return frames;
}

int main(void)
{
    for (int from = 44100; from <= 48000; from += 3900) {
        int to = from == 44100 ? 48000 : 44100;
        int n = convert(from, to, MAX_FRAMES, single);
        assert(abs(n - to / 10) <= 1);
        assert(convert(from, to, 113, streamed) == n);
        assert(!memcmp(single, streamed, n * 4));
        int peak = 0;
        for (int i = 0; i < n; i++) {
            if (abs(single[2*i]) > peak)
                peak = abs(single[2*i]);
            assert(single[2*i + 1] == 0);
        }
        assert(peak > 4000);
    }
    return 0;
}
