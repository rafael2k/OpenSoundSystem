#include "oss_config.h"
#define OSS_EACCES (-13)
#define OSS_EPERM (-1)
#define UP_STATUS(x)
#define DOWN_STATUS(x)
#define oss_audio_set_error(...) ((void)0)
#define setup_fragments(...) ((void)0)
#define prepare_output(...) ((void)0)
#define prepare_input(...) ((void)0)
#include "space.inc"

static int hardware_offset(int dev, dmap_t *dmap, int direction) { return 16; }
static int fifo_bytes(int dev) { return 32; }

static void test_ring_wrap(adev_t *dev, dmap_t ring)
{
    count_info pos;
    oss_count_t frames;
    int delay;
    ring.flags |= DMAP_STARTED;
    ring.frame_size = 2;
    ring.expand_factor = UNIT_EXPAND / 2;
    ring.byte_counter = 65536 - 2048;
    ring.user_counter = 65536 + 80;
    dev->d->adrv_get_output_pointer = hardware_offset;
    dev->d->adrv_get_input_pointer = hardware_offset;
    dev->d->adrv_local_qlen = fifo_bytes;
    /* A device reporting offset 16 just before the wrap interrupt. */
    ring.dma_mode = PCM_ENABLE_OUTPUT;
    assert(!get_long_ptr(dev, &ring, (ioctl_arg)&frames, PCM_ENABLE_OUTPUT));
    assert(frames.samples == (65536 + 16) / 2 && frames.fifo_samples == 16);
    assert(get_odelay(dev, &ring, &delay) == (80 - 16 + 32) * 2);
    ring.dma_mode = PCM_ENABLE_INPUT;
    assert(!get_iptr(dev, &ring, (ioctl_arg)&pos));
    assert(pos.ptr == 32 && pos.bytes == (65536 + 16) * 2);
    assert(!get_long_ptr(dev, &ring, (ioctl_arg)&frames, PCM_ENABLE_INPUT));
    assert(frames.samples == (65536 + 16) / 2 && frames.fifo_samples == 0);
    dev->d->adrv_get_input_pointer = dev->d->adrv_get_output_pointer = NULL;
    dev->d->adrv_local_qlen = NULL;

    /* USB drivers advance by packet bytes, independently of fragments. */
    ring.byte_counter = 65536 + 90;
    assert(!get_iptr(dev, &ring, (ioctl_arg)&pos));
    assert(pos.ptr == 180 && pos.bytes == (65536 + 90) * 2);
    ring.dma_mode = PCM_ENABLE_OUTPUT;
    assert(!get_optr(dev, &ring, (ioctl_arg)&pos));
    assert(pos.ptr == 180 && pos.bytes == (65536 + 90) * 2);
}

static void test_pointers(adev_t *dev, dmap_t ring)
{
    count_info pos;
    oss_count_t frames;
    ring.fragment_size = 512;
    ring.nfrags = ring.bytes_in_use / ring.fragment_size;
    for (int input = 0; input <= 1; input++) {
        int (*getptr)(adev_p, dmap_p, ioctl_arg) = input ? get_iptr : get_optr;
        ring.dma_mode = input ? PCM_ENABLE_INPUT : PCM_ENABLE_OUTPUT;
        ring.flags = DMAP_PREPARED;
        assert(getptr(dev, &ring, (ioctl_arg)&pos) == 0);
        assert(!pos.bytes && !pos.ptr && !pos.blocks);
        ring.flags |= DMAP_STARTED;
        /* Cross a ring boundary well past 4 GiB. Keep sub-KiB steps. */
        for (int i = -1; i <= 2; i++) {
            uint64_t bytes = (1ULL << 36) + i * ring.fragment_size;
            int offset = bytes % ring.bytes_in_use;
            ring.byte_counter = bytes;
            ring.fragment_counter = offset / ring.fragment_size;
            ring.interrupt_count = 3;
            assert(getptr(dev, &ring, (ioctl_arg)&pos) == 0);
            assert(pos.ptr == offset * UNIT_EXPAND / ring.expand_factor);
            assert(pos.bytes == ((bytes * UNIT_EXPAND / ring.expand_factor) & 0x3fffffff));
            assert(pos.blocks == 3 && !ring.interrupt_count);
            assert(!get_long_ptr(dev, &ring, (ioctl_arg)&frames, ring.dma_mode));
            assert(frames.samples == bytes * UNIT_EXPAND / ring.expand_factor
                                     / ring.user_frame_size);
        }
    }
}

int main(void)
{
    audiodrv_t driver = {0};
    dmap_t ring = {.flags = DMAP_PREPARED, .nfrags = 32, .fragment_size = 2048,
                   .bytes_in_use = 65536, .frame_size = 4, .user_frame_size = 4,
                   .expand_factor = UNIT_EXPAND * 48000 / 44100};
    adev_t dev = {.d = &driver, .open_mode = OPEN_READ | OPEN_WRITE,
                  .dmap_in = &ring, .dmap_out = &ring};
    audio_buf_info space;
    ioctl_arg arg = (ioctl_arg)&space;

    /* 44.1 kHz application on a 48 kHz USB headset. */
    test_pointers(&dev, ring);
    test_ring_wrap(&dev, ring);
    assert(!get_ospace(&dev, &ring, arg));
    assert(space.fragsize == 1880 && space.fragstotal == 32);
    assert(space.bytes == 1880 * 32 && space.fragments == 32);
    ring.user_counter = 2048;
    assert(!get_ospace(&dev, &ring, arg));
    assert(space.fragments == 31);
    ring.user_counter = 0;
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.fragments == 1 && space.bytes == space.fragsize);
    ring.mapping_flags = DMA_MAP_MAPPED;
    assert(get_ispace(&dev, &ring, arg) == OSS_EPERM);
    assert(get_ospace(&dev, &ring, arg) == OSS_EPERM);
    ring.mapping_flags = 0;

    /* Direct audio uses device bytes without any conversion or reserve. */
    ring.flags |= DMAP_STARTED;
    ring.expand_factor = UNIT_EXPAND;
    ring.byte_counter = 4096;
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.bytes == 4096 && space.fragments == 2);
    ring.user_counter = 8192;
    assert(!get_ospace(&dev, &ring, arg));
    assert(space.bytes == 61440 && space.fragments == 30);

    /* A mono input becoming stereo doubles raw bytes. Bytes already
       converted and awaiting read() must only be counted once. */
    ring.flags |= DMAP_COOKED;
    ring.frame_size = 2;
    ring.expand_factor = UNIT_EXPAND / 2;
    test_pointers(&dev, ring);
    ring.user_counter = 3072;
    ring.tmpbuf_len = 512;
    ring.tmpbuf_ptr = 128;
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.bytes == 2048 + 384);
    ring.tmpbuf_ptr = ring.tmpbuf_len = 0;
    ring.user_counter = ring.byte_counter + ring.bytes_in_use - 2048;
    assert(!get_ospace(&dev, &ring, arg));
    assert(space.bytes == 4096 - 4 && space.fragments == 0);
    ring.dma_mode = PCM_ENABLE_OUTPUT;
    ring.fragment_counter = 2;
    int delay;
    assert(get_odelay(&dev, &ring, &delay) == 2 * (65536 - 2048));
    assert(delay == 2 * (65536 - 2048));

    /* A stream with a narrower application format scales down the ring,
       but even a partial read must not halve the converted data again. */
    ring.user_frame_size = 2;
    ring.frame_size = 4;
    ring.expand_factor = 2 * UNIT_EXPAND;
    test_pointers(&dev, ring);
    ring.user_counter = ring.byte_counter;
    ring.tmpbuf_len = 512;
    ring.tmpbuf_ptr = 127;
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.bytes == 384 && space.fragments == 0);
    /* A stale device counter cannot cancel unread converted bytes. */
    ring.user_counter += 128;
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.bytes == 384 && space.fragments == 0);
    ring.tmpbuf_len = ring.tmpbuf_ptr = 0;
    ring.byte_counter = ring.user_counter + (1ULL << 32);
    assert(!get_ispace(&dev, &ring, arg));
    assert(space.bytes == 32768 && space.fragments == 32);
    return 0;
}
