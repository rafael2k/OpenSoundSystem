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

#define OSS_EINVAL (-22)
#define OSS_ENOTSUP (-95)
#define OSS_EBUSY (-16)
int max_intrate = 100;

audio_format_info_p oss_find_format(unsigned int fmt)
{
    static audio_format_info_t pcm = {.is_linear = 1, .bits = 16};
    return fmt == AFMT_S16_NE ? &pcm : NULL;
}

#include "latency.inc"
#define OSS_EIO (-5)
static uint64_t tick;
#define OSS_MONOTONIC_NS() (tick += 10)
#include "counter.inc"
#include "reset.inc"
#include "position.inc"

static int cursor_reads, cursor_offset;

static int cursor(int dev, dmap_t *dmap, int direction)
{
    assert(dmap->dma_mode == direction);
    ++cursor_reads;
    return cursor_offset;
}

static void test_position(void)
{
    audiodrv_t driver = { .adrv_get_output_pointer = cursor, .adrv_get_input_pointer = cursor };
    dmap_t out = {.bytes_in_use = 4096, .fragment_size = 512, .frame_size = 4,
                  .user_frame_size = 2, .expand_factor = UNIT_EXPAND * 2,
                  .interrupt_count = 3, .dma_mode = PCM_ENABLE_OUTPUT}, in = out;
    adev_t dev = {.d = &driver, .hw_parms = {.fmt = AFMT_S16_NE, .rate = 48000},
                  .user_parms = {.rate = 44100}, .dmap_in = &in, .dmap_out = &out,
                  .dmask = DMASK_OUT, .enable_bits = PCM_ENABLE_OUTPUT | PCM_ENABLE_INPUT,
                  .go = 1};
    oss_position_t p = {0};
    assert(sizeof p == 64);
    p.direction = PCM_ENABLE_INPUT | PCM_ENABLE_OUTPUT;
    assert(audio_position(&dev, &p) == OSS_EINVAL);
    p.direction = PCM_ENABLE_INPUT;
    assert(audio_position(&dev, &p) == OSS_EACCES);
    dev.dmask |= DMASK_IN;
    assert(audio_position(&dev, &p) == OSS_ENOTSUP);
    dev.latency_engine = OSS_LATENCY_HDA;
    memset(&p, 0xff, sizeof p);
    p.direction = PCM_ENABLE_OUTPUT;
    assert(!audio_position(&dev, &p) && !p.flags && !p.frames && !p.monotonic_ns);
    assert(!p.reserved[4] && !out.flags && !cursor_reads && !tick);
    assert(p.rate == 48000 && p.source == OSS_POSITION_HDA_LPIB);

    /* A four-byte step that legacy GETOPTR would round down, just after
       hardware wraps but before the corresponding interrupt. */
    out.flags = DMAP_STARTED;
    out.byte_counter = (1ULL << 38) - 512;
    cursor_offset = 4;
    tick = 1ULL << 43;
    assert(!audio_position(&dev, &p) && p.flags == OSS_POSITION_VALID);
    assert(p.frames == (1ULL << 36) + 1 && p.monotonic_ns == (1ULL << 43) + 15);
    assert(p.span_ns == 10 && cursor_reads == 1 && out.interrupt_count == 3);
    assert(out.byte_counter == (1ULL << 38) - 512);
    cursor_offset = out.bytes_in_use;
    assert(audio_position(&dev, &p) == OSS_EIO);
    dev.enable_bits = PCM_ENABLE_INPUT;
    assert(!audio_position(&dev, &p) && !p.flags && cursor_reads == 2);

    in.flags = DMAP_STARTED;
    in.dma_mode = p.direction = PCM_ENABLE_INPUT;
    in.byte_counter = 8192;
    dev.latency_engine = OSS_LATENCY_VMIX;
    cursor_offset = 256;
    assert(!audio_position(&dev, &p) && p.source == OSS_POSITION_VMIX);
    assert(p.frames == 2112 && in.byte_counter == 8192 && cursor_reads == 3);

    /* No per-packet clock read until this direction is queried. */
    dev.latency_engine = OSS_LATENCY_USB;
    driver.adrv_get_input_pointer = NULL;
    tick = 100;
    oss_audio_inc_byte_counter(&in, 40);
    assert(tick == 100 && !audio_position(&dev, &p) && !p.flags);
    assert(in.timestamp_packets && !out.timestamp_packets);
    oss_audio_inc_byte_counter(&in, 192);
    assert(!audio_position(&dev, &p) && p.source == OSS_POSITION_USB_PACKET);
    assert(p.flags && p.frames == 2106 && p.monotonic_ns == 110 && !p.span_ns);
    tick = 400;
    oss_audio_inc_byte_counter(&in, 0);
    assert(!audio_position(&dev, &p) && p.monotonic_ns == 110);
    reset_dmap(&in);
    assert(!audio_position(&dev, &p) && !p.flags && p.generation == 1);
    assert(!in.packet_time_ns && in.timestamp_packets);
    in.flags = DMAP_STARTED;
    in.dma_mode = PCM_ENABLE_INPUT;
    oss_audio_inc_byte_counter(&in, 192);
    assert(!audio_position(&dev, &p) && p.frames == 48 && p.monotonic_ns == 410);
    latency_underrun(&out);
    assert(out.position_generation == 1 && !out.latency_adaptive);
}

static void test_latency(void)
{
    audiodrv_t driver = {0};
    sample_parms fmt = {.fmt = AFMT_S16_NE, .channels = 1, .rate = 48000};
    dmap_t out = {.buffsize = 65536}, in = out;
    adev_t dev = {.d = &driver, .hw_parms = fmt, .user_parms = fmt,
                  .dmap_in = &in, .dmap_out = &out, .policy = -1,
                  .dmask = DMASK_IN | DMASK_OUT, .min_fragments = 4,
                  .min_block = 128, .max_block = 2048};
    oss_latency_t l = {.direction = PCM_ENABLE_OUTPUT, .requested_us = 20000};
    assert(sizeof l == 80);
    assert(audio_latency(&dev, 1, &l) == OSS_ENOTSUP);
    dev.latency_engine = OSS_LATENCY_USB;
    assert(!audio_latency(&dev, 0, &l));
    assert(!out.flags && !l.flags && l.step_frames == 48 && l.min_frames == 96);
    l.requested_us = -1;
    assert(audio_latency(&dev, 1, &l) == OSS_EINVAL);
    l.requested_us = 20000;
    l.flags = OSS_LATENCY_ADAPTIVE;
    out.fragsize_rq = 11;
    assert(audio_latency(&dev, 1, &l) == OSS_EBUSY);
    out.fragsize_rq = 0;
    out.mapping_flags = DMA_MAP_MAPPED;
    assert(audio_latency(&dev, 1, &l) == OSS_ENOTSUP);
    out.mapping_flags = 0;
    assert(!audio_latency(&dev, 1, &l));
    assert(l.fragment_frames == 240 && l.fragment_bytes == 480);
    assert(l.fragment_us == 5000 && l.fragments == 4 && l.negotiated_us == 20000);
    assert(l.queue_limit_us == 20000 && !l.queued_us && !in.flags);
    l.flags = 0;
    assert(audio_latency(&dev, 1, &l) == OSS_EBUSY);
    out.flags |= DMAP_STARTED;
    out.dma_mode = PCM_ENABLE_OUTPUT;
    out.user_frame_size = 2;
    out.expand_factor = UNIT_EXPAND;
    out.data_rate = 96000;
    out.byte_counter = 9 * out.data_rate;
    out.user_counter = out.byte_counter + 960;
    assert(audio_space_in_queue(&dev, &out, 0) == 960);
    out.byte_counter += out.data_rate;
    out.user_counter += out.data_rate;
    assert(audio_space_in_queue(&dev, &out, 0) == 480);
    assert(!audio_latency(&dev, 0, &l));
    assert(l.queue_limit_us == 15000 && l.queued_us == 10000);
    assert(out.bytes_in_use == 1920 && l.flags == (OSS_LATENCY_FIXED | OSS_LATENCY_ADAPTIVE));
    out.user_counter = out.byte_counter + out.bytes_in_use;
    assert(audio_space_in_queue(&dev, &out, 0) == 0);
    out.user_counter = out.byte_counter - 2;
    out.underrun_flag = 1;
    assert(audio_space_in_queue(&dev, &out, 0) == 1920);
    assert(!out.latency_reserve && out.play_underruns == 1);

    l = (oss_latency_t){.direction = PCM_ENABLE_INPUT, .flags = OSS_LATENCY_ADAPTIVE};
    assert(audio_latency(&dev, 1, &l) == OSS_EINVAL);
    l.flags = 0;
    assert(!audio_latency(&dev, 1, &l) && l.fragment_us == 5000);
    in.flags |= DMAP_STARTED | DMAP_COOKED;
    in.dma_mode = PCM_ENABLE_INPUT;
    in.user_frame_size = 2;
    in.expand_factor = UNIT_EXPAND;
    in.byte_counter = 384;
    in.tmpbuf_len = 96;
    assert(!audio_latency(&dev, 0, &l) && l.queued_us == 5000);

    /* HDA DMA descriptors, including six-channel non-power-of-two frames. */
    out = (dmap_t){.buffsize = 65536};
    dev.latency_engine = OSS_LATENCY_HDA;
    dev.max_block = 0;
    dev.hw_parms.channels = 6;
    l = (oss_latency_t){.direction = PCM_ENABLE_OUTPUT, .requested_us = 1};
    assert(!audio_latency(&dev, 1, &l));
    assert(l.fragment_bytes % 128 == 0 && l.fragment_bytes % 12 == 0);
    assert(l.fragment_us >= 10000 && l.fragment_frames == 480);
    dev.hw_parms.channels = 2;
    out = (dmap_t){.buffsize = 4096};
    assert(!audio_latency(&dev, 0, &l) && l.min_frames == 256 && l.max_frames == 256);
    out = (dmap_t){.buffsize = 256};
    assert(audio_latency(&dev, 0, &l) == OSS_ENOTSUP);

    /* 44.1 kHz application on 48 kHz vmix. Never split a mixer callback. */
    out = (dmap_t){.buffsize = 65536};
    dev.latency_engine = OSS_LATENCY_VMIX;
    dev.hw_parms.channels = dev.user_parms.channels = 2;
    dev.user_parms.rate = 44100;
    dev.latency_play_frames = 256;
    l = (oss_latency_t){.direction = PCM_ENABLE_OUTPUT, .requested_us = 20000};
    assert(!audio_latency(&dev, 1, &l));
    assert(l.rate == 48000 && l.fragment_frames == 256 && l.negotiated_us == 21333);
    assert(l.fragment_bytes * l.fragments <= out.buffsize);
    dev.dmask = DMASK_OUT;
    l.direction = PCM_ENABLE_INPUT;
    assert(audio_latency(&dev, 0, &l) == OSS_EACCES);
}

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

    test_latency();
    test_position();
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
