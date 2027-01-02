/* Drive actual USB completion, ring copy, vmix import and client export. */
#define VMIX_MAIN
#define PMALLOC(dev, size) calloc(1, size)
#define oss_audio_ioctl(dev, file, cmd, arg) ((void)(arg))
#define oss_audio_set_rate(dev, rate) (rate)
#include "vmix_input.c"

typedef struct {
    unsigned char *data;
    int len, capacity;
} udi_usb_request_t;

typedef struct { int disabled; } ossusb_devc;
typedef struct {
    ossusb_devc *devc;
    int stopping, audio_dev, convert_3byte, fragment_size;
    unsigned char *tmp_buf[1], *endpoint_desc;
    udi_usb_request_t *datapipe[1];
} ossusb_portc;

#define AINTR_NO_POINTER_UPDATES 2
#define OSS_EBUSY (-16)
#define udi_usb_request_actlen(req) ((req)->len)
#define udi_usb_request_actdata(req) ((req)->data)
#define udi_usb_submit_request(req, cb, arg, ep, type, buf, size) \
    ((req)->data = (buf), (req)->capacity = (size), 0)
#ifndef linux
#define linux 1 /* Resubmit from the completion callback on Linux. */
#endif
static uint64_t packet_clock;
#define OSS_MONOTONIC_NS() (++packet_clock)
#include "counter.inc"
#include "usb.inc"

static int mono(int dev, int channels) { return 1; }
static int set_format(int dev, int format) { return format; }
static void input_interrupt(int dev, int flags)
{
    dmap_t *d = audio_engines[dev]->dmap_in;
    if (dev == 0)
        d->audio_callback(dev, d->callback_parm);
}

int main(void)
{
    /* A 64-frame fragment spans multiple 1 ms packets at 44.1 kHz.
       Neither the hardware nor the client ring fits the whole test. */
    short hw[128] = {0}, out[2 * 96] = {0};
    unsigned char scratch[90], descriptor[] = {0, 0, 0, 0, 90, 0};
    udi_usb_request_t request = {0};
    ossusb_devc usb = {0};
    ossusb_portc port = {.devc = &usb, .datapipe = {&request},
                         .endpoint_desc = descriptor, .fragment_size = 88,
                         .tmp_buf = {scratch}};
    dmap_t in = {.dmabuf = (unsigned char *)hw, .nfrags = 2, .fragment_size = 128};
    dmap_t client = {.dmabuf = (unsigned char *)out, .bytes_in_use = sizeof(out)};
    audiodrv_t driver = {.adrv_set_channels = mono, .adrv_set_format = set_format};
    vmix_mixer_t mixer = {.play_engine.rate = 44100, .record_engine.outvol = 250};
    vmix_portc_t stream = {.mixer = &mixer, .channels = 2, .audio_dev = 1,
                           .rec_mixing_func = vmix_rec_export_16ne};
    adev_t mic = {.d = &driver, .dmap_in = &in, .vmix_mixer = &mixer,
                  .inputintr = input_interrupt, .iformat_mask = AFMT_S16_NE};
    adev_t app = {.dmap_in = &client, .inputintr = input_interrupt};
    devices[0] = &mic;
    devices[1] = &app;
    mixer.client_portc[0] = &stream;
    mixer.num_clientdevs = 1;
    vmix_setup_record_engine(&mixer, &mic, &in);
    vmix_engine_t *eng = &mixer.record_engine;
    assert(eng->hw_channels == 1 && eng->channels == 2);
    assert(in.frame_size == 2 && in.data_rate == 88200 && eng->samples_per_frag == 64);

    /* A zero-length first packet must not stop capture. */
    in.timestamp_packets = 1;
    rec_callback(&request, &port);
    assert(request.data == scratch && request.capacity == 90 && !in.byte_counter);
    assert(!packet_clock && !in.packet_time_ns);
    stream.trigger_bits = PCM_ENABLE_INPUT;
    int sent = 0, received = 0;
    for (int packet = 1; packet <= 100; ++packet) {
        int count = packet % 10 == 0 ? 45 : 44;
        short samples[45];
        for (int i = 0; i < count; ++i)
            samples[i] = (sent + i) % 5000 - 2500;
        request.len = count * sizeof(short);
        assert(request.len <= request.capacity);
        memcpy(request.data, samples, request.len);
        request.capacity = 0;
        rec_callback(&request, &port);
        assert(request.data == scratch && request.capacity == 90);
        sent += count;
        assert(in.packet_time_ns == (unsigned)packet);
        assert(in.byte_counter == 2 * sent && in.user_counter == 128 * (sent / 64));
        while (received < (sent / 64) * 64) {
            int offset = 2 * (received % 96);
            assert(out[offset] == received % 5000 - 2500);
            assert(out[offset + 1] == out[offset]);
            received++;
        }
        assert(stream.rec_dma_pointer == 4 * (received % 96));
    }
    assert(received == 4352 && sent == 4410 && in.interrupt_count == 68);
    assert(eng->vu[0] && eng->vu[0] == eng->vu[1]);
    free(eng->chbufs[0]);
    free(eng->chbufs[1]);

    /* Packed little-endian 24-bit input crosses the end of the ring. */
    int32_t words[3] = {0, 42, 0};
    unsigned char packed[] = {0xff, 0xff, 0x7f, 0, 0, 0x80};
    dmap_t wide = {.dmabuf = (unsigned char *)words, .bytes_in_use = sizeof(words),
                   .byte_counter = 8};
    port.convert_3byte = 1;
    assert(copy_input(&port, &wide, packed, sizeof(packed)) == 8);
    assert(words[2] == 0x7fffff00 && words[0] == INT32_MIN && words[1] == 42);
    return 0;
}
