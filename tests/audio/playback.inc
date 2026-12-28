#define VMIX_MAIN
#include "output.inc"

int main(void)
{
    short samples[] = {1234, -1234, 32767, -32767, 1, -1};
    short out[6];
    vmix_sample_t left[3] = {0}, right[3] = {0};
    vmix_mixer_t mixer = {.play_engine = {.channels = 2, .chbufs = {left, right},
                           .outvol = 250, .channel_order = {0, 1}}};
    vmix_engine_t *eng = &mixer.play_engine;
    dmap_t ring = {.dmabuf = (unsigned char *)samples, .bytes_in_use = sizeof(samples)};
    adev_t dev = {.dmap_out = &ring};
    vmix_portc_t port = {.mixer = &mixer, .channels = 2, .volume = {250, 250},
                         .play_dma_pointer = 4};
    devices[0] = &dev;
    vmix_outmix_16ne(&port, 3);
    assert(port.play_dma_pointer == 4);
    eng->limiter_statevar = 0x10000; /* Steady-state unity gain. */
    process_limiter(&eng->limiter_statevar, eng->chbufs, 2, 3);
    export16ne(eng, out, eng->chbufs, 2, 3);
    for (int i = 0; i < 6; i++)
        assert(out[i] == samples[(i + 2) % 6]);

    /* Channel order and endian conversion on export, followed by mute. */
    eng->channel_order[0] = 1;
    eng->channel_order[1] = 0;
    export16oe(eng, out, eng->chbufs, 2, 3);
    assert(bswap16(out[0]) == -32767 && bswap16(out[1]) == 32767);
    int wide[6];
    export32ne(eng, wide, eng->chbufs, 2, 3);
    assert(wide[0] == -32767 * 65536 && wide[1] == 32767 * 65536);
    eng->outvol = 0;
    export32oe(eng, wide, eng->chbufs, 2, 3);
    for (int i = 0; i < 6; i++)
        assert(wide[i] == 0);
    return 0;
}
