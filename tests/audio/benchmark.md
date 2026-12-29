# OSS audio baseline

At 44.1 kHz, halving the requested playback fragment from 2,048 to 1,024
bytes lowered median queued audio by about **37 ms** on both devices. The
48 kHz queue barely changed. Fragment sizing is a promising first place to
investigate before changing the mixer. The smaller request still had roughly
22 ms p99 write times at 44.1 kHz.

## Reproduce the measurements

Run from the repository root with Python 3, a C99 compiler and permission
to open the selected OSS devices. Use `ossinfo -v2` to find local paths.
Check vmix rates and SRC quality with `ossmix -d0` and `ossmix -d1`.
Use the same mixer settings and similar desktop load for comparisons.

The live test opens one device at a time. Playback writes silence. Capture
activates the selected input and discards samples in memory. Omit the
`--capture` arguments for playback only. The CSV contains measurements only.

```sh
python3 tests/audio-benchmark.py \
    --play /dev/oss/oss_hdaudio0/pcm0 --play /dev/oss/usb03f003c0-1/pcm0 \
    --capture /dev/oss/oss_hdaudio0/pcmin0 --capture /dev/oss/usb03f003c0-2/pcmin0 \
    > regular.csv
python3 tests/audio-benchmark.py --fragment-bytes 1024 \
    --play /dev/oss/oss_hdaudio0/pcm0 --play /dev/oss/usb03f003c0-1/pcm0 \
    > smaller.csv
python3 tests/audio-regression.py
```

Each live trial opens a fresh stream, requests four fragments and transfers
512 stereo frames of signed 16-bit native-endian audio per blocking call.
The client warms up for one second, then transfers four seconds of audio
rounded up to a whole block. Use `--seconds` and `--rounds` for longer runs.
A short transfer, failed ioctl, format mismatch or timeout stops the run.
Check the CSV for xruns and for frame rates close to the requested rate.
The script reports these measurements without enforcing a pass threshold.

## Live results on 2026-12-28

The machine ran Debian on an Intel Core i7-6700HQ with Linux
`6.12.117+deb13-amd64` and OSS DKMS `4.2-build2020-19`. The built-in
ALC298 and HyperX USB headset both used 48 kHz fixed-point vmix with
High SRC quality. The core had `max_intrate=100`. PulseAudio sinks were
suspended at the beginning and end of both runs. The benchmark accessed
OSS directly.

[All 36 trials](baseline.csv) completed with zero client xruns. Measured
throughput stayed within 0.4% of the requested rate. Each value below is
the median of three trials, with nearest-rank percentiles computed within
each trial. Ring sizes are reported by OSS in application bytes.

| Device | Playback Hz | Request B | Ring | CPU % | Write p99 ms | Queue p50 ms | Queue p95 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| HDA | 48000 | 2048 | 4 × 2048 | 0.44 | 11.85 | 53.88 | 54.21 |
| HDA | 48000 | 1024 | 4 × 2048 | 0.41 | 10.98 | 54.00 | 54.21 |
| HDA | 44100 | 2048 | 4 × 3764 | 0.65 | 21.58 | 85.96 | 95.33 |
| HDA | 44100 | 1024 | 4 × 1880 | 0.78 | 21.46 | 48.54 | 53.44 |
| USB | 48000 | 2048 | 4 × 2048 | 0.34 | 11.25 | 65.33 | 65.67 |
| USB | 48000 | 1024 | 4 × 2048 | 0.30 | 11.03 | 65.33 | 65.67 |
| USB | 44100 | 2048 | 4 × 3764 | 0.60 | 21.98 | 97.36 | 107.01 |
| USB | 44100 | 1024 | 4 × 1880 | 0.68 | 21.95 | 60.01 | 64.84 |

| Device | Capture Hz | Request B | Ring | CPU % | Read p99 ms | Backlog p50 ms | Backlog p95 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| HDA | 48000 | 2048 | 32 × 2048 | 0.37 | 10.82 | 0.00 | 0.00 |
| HDA | 44100 | 2048 | 32 × 1880 | 0.74 | 21.49 | 5.33 | 10.14 |
| USB | 48000 | 2048 | 32 × 2048 | 0.34 | 11.06 | 0.00 | 0.00 |
| USB | 44100 | 2048 | 32 × 1880 | 0.79 | 21.98 | 5.33 | 10.14 |

### Interpreting the results

- **Queue** uses `SNDCTL_DSP_GETODELAY` after each write. It includes the
  downstream queue reported by vmix. **Backlog** uses `SNDCTL_DSP_GETISPACE`
  after each read. Zero means no complete application frames remained
  available. Measuring physical round-trip latency requires a loopback test.
- **Wait** measures elapsed time inside each blocking read or write with
  `CLOCK_MONOTONIC`. **CPU** uses `CLOCK_PROCESS_CPUTIME_ID` as a percentage
  of one core. It includes client code, system calls and per-block sampling.
  Work in other threads and interrupt handlers is outside its scope.
- **Xruns** come from `SNDCTL_DSP_GETERROR` on the test stream. The client
  clears counters after warmup and reads playback underruns or capture
  overruns before close. These short trials cannot establish long-term
  stability under load.
- [setup_fragments](../../kernel/framework/audio/oss_audio_core.c) scales
  the requested size for conversion in powers of two. At 44.1 kHz playback,
  a 2,048-byte request grows to 4,096 device bytes. At 48 kHz, the minimum
  size from the interrupt limit rounds a 1,024-byte request up to 2,048
  device bytes. The core applies the requested fragment count cap only to
  playback. Compare negotiated sizes when interpreting latency.

## Copy counts in the audio core

The hardware-free [copy test](copies.inc) runs the production read and write
loops and GRC3 converter against a simulated, continuously serviced 48 kHz
ring. It counts bytes passed to `uiomove` and explicit ring `memcpy` calls
over four seconds of application audio. The counts exclude conversion
arithmetic, vmix sample processing, USB packet assembly and DMA.

| Direction | Client Hz | User copy B | Ring copy B | Total B/s |
| --- | ---: | ---: | ---: | ---: |
| Playback or capture | 48000 | 768000 | 0 | 192000 |
| Playback | 44100 | 705600 | 768000 | 368400 |
| Capture | 44100 | 705600 | 770048 | 368912 |

Converted capture consumed one additional 2,048-byte input block, leaving
1,876 converted bytes for the next read. These totals describe the test
ring. The live client does no kernel tracing.
