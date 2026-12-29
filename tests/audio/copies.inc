/* Exercise blocking read/write with a continuously serviced stereo ring. */
#include "audiofmt.inc"
#define OSS_EACCES (-13)
#define OSS_ENXIO (-6)
#define OSS_ENOTSUP (-95)
#define OSS_EAGAIN (-11)
#define OSS_EINTR (-4)
#define OSS_EFAULT (-14)
#define ISSET_FILE_FLAG(file, flag) 0
#define UP_STATUS(x)
#define DOWN_STATUS(x)
#define oss_reset_wait_queue(q)
#define audio_reset_input(dev) abort()
#define audio_reset_output(dev) abort()
#define reset_dmap(dmap) abort()
#define prepare_input(dev, ring) (abort(), -1)
#define prepare_output(dev, ring) (abort(), -1)
#define launch_input(dev, ring) abort()
#define launch_output(dev, ring) abort()
#define AUDIO_MALLOC(dev, size) (abort(), NULL)
#undef cmn_err
#define cmn_err(...) ((void)0)

enum { UIO_READ, UIO_WRITE, BLOCK = 2048 };
int num_audio_engines = 1;
#define ADEV_NOINPUT 0x8
#define ADEV_NOOUTPUT 0x10
#define ADEV_NONINTERLEAVED 0x08000000
static unsigned long sync_seed;
static int user_bytes, ring_bytes;
typedef unsigned char *uio_t;

static int uiomove(unsigned char *ptr, int size, int direction, uio_t *user)
{
    user_bytes += size;
    if (direction == UIO_READ)
        memcpy(*user, ptr, size);
    else
        memcpy(ptr, *user, size);
    *user += size;
    return 0;
}

static void *copy_ring(void *dst, const void *src, size_t size)
{
    ring_bytes += size;
    return memcpy(dst, src, size);
}

/* No interrupts or waits. Split at the end of each simulated ring. */
static int find_output_space(adev_t *dev, dmap_t *ring, int *space, int count)
{
    int offset = ring->user_counter % ring->buffsize;
    *space = ring->buffsize - offset;
    return offset;
}

static int find_raw_input_space(adev_t *dev, dmap_t *ring, int *offset)
{
    *offset = ring->user_counter % ring->buffsize;
    return BLOCK - *offset % BLOCK;
}

static int advance(adev_t *dev, dmap_t *ring, int size)
{
    ring->user_counter += size;
    return 0;
}

#define move_wrpointer advance
#define move_raw_rdpointer advance
#define memcpy copy_ring
/* The core tracks an offset for diagnostics compiled out in this harness. */
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "io.inc"
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#undef memcpy

static void measure(int capture, int rate)
{
    enum { SECONDS = 4, HW_RATE = 48000 };
    unsigned char data[BLOCK] = {0}, dma[4 * BLOCK] = {0};
    sample_parms user = {.fmt = AFMT_S16_NE, .channels = 2, .rate = rate};
    sample_parms hw = user;
    hw.rate = HW_RATE;
    dmap_t ring = {.dmabuf = dma, .buffsize = sizeof dma, .flags = DMAP_PREPARED,
                   .dma_mode = capture ? PCM_ENABLE_INPUT : PCM_ENABLE_OUTPUT,
                   .frame_size = 4, .user_frame_size = 4, .expand_factor = UNIT_EXPAND};
    adev_t dev = {.enabled = 1, .src_quality = 3, .open_mode = capture ? OPEN_READ : OPEN_WRITE,
                  .dmap_in = &ring, .dmap_out = &ring, .user_parms = user, .hw_parms = hw};
    audio_engines[0] = &dev;
    if (rate != HW_RATE) {
        ring.flags |= DMAP_COOKED;
        assert(!setup_format_conversions(&dev, &ring, capture ? &hw : &user,
                                         capture ? &user : &hw, &user, &hw, hw.fmt));
        if (capture)
            ring.expand_factor = UNIT_EXPAND * UNIT_EXPAND / ring.expand_factor;
    }
    user_bytes = ring_bytes = 0;
    for (int remaining = SECONDS * rate * 4; remaining > 0; remaining -= BLOCK) {
        int n = remaining < BLOCK ? remaining : BLOCK;
        uio_t ptr = data;
        int done = capture ? oss_audio_read(0, NULL, &ptr, n) : oss_audio_write(0, NULL, &ptr, n);
        assert(done == n && ptr == data + n);
    }
    printf("%s %d Hz copies in %d s, user %d B, ring %d B, buffered %d B\n",
           capture ? "capture" : "play", rate, SECONDS, user_bytes, ring_bytes,
           ring.tmpbuf_len - ring.tmpbuf_ptr);
    assert(user_bytes == SECONDS * rate * 4);
    if (rate == HW_RATE)
        assert(ring_bytes == 0);
    else
        assert(abs(ring_bytes - SECONDS * HW_RATE * 4) <= BLOCK);
    free(ring.srcstate[0]);
    free(ring.srcstate[1]);
    free(ring.tmpbuf1);
    free(ring.tmpbuf2);
}

int main(void)
{
    for (int capture = 0; capture <= 1; capture++) {
        measure(capture, 48000);
        measure(capture, 44100);
    }
    return 0;
}
