/* One timed OSS stream. Keep formatting and statistics out of the I/O loop. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <soundcard.h>

enum { FRAME_BYTES = 4, FRAMES = 512 };
static unsigned char block[FRAMES * FRAME_BYTES];

#define CHECK(call) do { if ((call) < 0) { perror(#call); exit(1); } } while (0)

static long long now(clockid_t clock)
{
    struct timespec ts;
    CHECK(clock_gettime(clock, &ts));
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void transfer(int fd, int capture)
{
    ssize_t n = capture ? read(fd, block, sizeof block) : write(fd, block, sizeof block);
    if (n < 0) {
        perror(capture ? "read" : "write");
        exit(1);
    }
    if (n != sizeof block) {
        fprintf(stderr, "Short transfer of %zd bytes\n", n);
        exit(1);
    }
}

struct sample {
    long long wait_ns;
    int queued_bytes;
};

int main(int argc, char **argv)
{
    if (argc != 6)
        return 2;
    int capture = !strcmp(argv[1], "capture");
    int rate = atoi(argv[3]), seconds = atoi(argv[4]), shift = atoi(argv[5]);
    if ((!capture && strcmp(argv[1], "play")) || (rate != 44100 && rate != 48000)
        || seconds < 1 || seconds > 600 || shift < 8 || shift > 14)
        return 2;
    int count = (rate * seconds + FRAMES - 1) / FRAMES;
    struct sample *samples = calloc(count, sizeof *samples);
    if (!samples) {
        perror("calloc");
        return 1;
    }

    int fd = open(argv[2], capture ? O_RDONLY : O_WRONLY);
    CHECK(fd);
    int fmt = AFMT_S16_NE, channels = 2, actual = rate, fragments = (4 << 16) | shift;
    CHECK(ioctl(fd, SNDCTL_DSP_SETFMT, &fmt));
    CHECK(ioctl(fd, SNDCTL_DSP_CHANNELS, &channels));
    CHECK(ioctl(fd, SNDCTL_DSP_SPEED, &actual));
    CHECK(ioctl(fd, SNDCTL_DSP_SETFRAGMENT, &fragments));
    if (fmt != AFMT_S16_NE || channels != 2 || actual != rate) {
        fprintf(stderr, "Device did not accept stereo S16 at %d Hz\n", rate);
        return 1;
    }

    long long start = now(CLOCK_MONOTONIC);
    do {
        transfer(fd, capture);
    } while (now(CLOCK_MONOTONIC) - start < 1000000000LL);

    audio_buf_info space;
    audio_errinfo errors;
    CHECK(ioctl(fd, capture ? SNDCTL_DSP_GETISPACE : SNDCTL_DSP_GETOSPACE, &space));
    CHECK(ioctl(fd, SNDCTL_DSP_GETERROR, &errors));  /* Read and clear warmup. */
    long long cpu = now(CLOCK_PROCESS_CPUTIME_ID);
    start = now(CLOCK_MONOTONIC);
    for (int i = 0; i < count; i++) {
        long long before = now(CLOCK_MONOTONIC);
        transfer(fd, capture);
        samples[i].wait_ns = now(CLOCK_MONOTONIC) - before;
        if (capture) {
            CHECK(ioctl(fd, SNDCTL_DSP_GETISPACE, &space));
            samples[i].queued_bytes = space.bytes;
        } else {
            CHECK(ioctl(fd, SNDCTL_DSP_GETODELAY, &samples[i].queued_bytes));
        }
    }
    long long elapsed = now(CLOCK_MONOTONIC) - start;
    cpu = now(CLOCK_PROCESS_CPUTIME_ID) - cpu;
    CHECK(ioctl(fd, SNDCTL_DSP_GETERROR, &errors));  /* Exclude close/drain. */
    CHECK(close(fd));

    printf("%d %d %d %lld %lld %d\n", FRAMES, space.fragstotal, space.fragsize,
           elapsed, cpu, capture ? errors.rec_overruns : errors.play_underruns);
    for (int i = 0; i < count; i++)
        printf("%lld %d\n", samples[i].wait_ns, samples[i].queued_bytes);
    free(samples);
    return 0;
}
