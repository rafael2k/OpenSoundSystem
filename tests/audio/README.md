# Audio regression tests

Run the suite from the repository root with Python 3 and a C99 compiler.
It builds in a temporary directory and needs no sound device, kernel headers
or root privileges. The Linux modules workflow runs it before building DKMS.

```sh
python3 tests/audio-regression.py
CC=clang CFLAGS=-Werror python3 tests/audio-regression.py
CFLAGS="-O0 -g -fsanitize=address,undefined -fno-sanitize-recover=all" python3 tests/audio-regression.py
```

| Test | What it checks |
| --- | --- |
| `accounting.inc` | Buffer space in application bytes, whole frames, converted leftovers, mapped-buffer restrictions, playback delay, FIFO depth, wraparound and 64-bit frame counts |
| `accounting.inc` latency cases | PCM negotiation, USB packets, HDA alignment, small DMA rings, vmix periods, duplex direction checks and adaptive underrun recovery |
| `accounting.inc` position cases | Timestamp bounds, engine frames across a ring wrap, resampling, USB event reuse, inactive streams, resets and underruns |
| `capture.inc` | A simulated 44.1 kHz mono USB microphone feeding a stereo vmix client, empty and variable-size packets, packet timestamps, ring wraps and packed 24-bit input |
| `playback.inc` | Fixed-point vmix at unity gain, limiting, channel order, byte order, 16-bit and 32-bit output and mute |
| `conversion.inc` | Stereo conversion between 44.1 and 48 kHz in both directions, identical output across chunk sizes and silence on the unused channel |
| `copies.inc` | User and ring copy byte counts for native and resampled playback and capture |

The runner compiles production code with small stand-ins for kernel services
and USB requests. It extracts selected routines from the audio core, USB
driver and vmix output file. If a function moves or is renamed, update the
section boundaries in `prepare()`. The test sources use `.inc` so the OSS
build does not discover them as driver sources.

These are single-threaded checks. They do not exercise interrupt timing,
locking, floating-point vmix or live device switching. Verify those paths
separately on hardware before deploying a driver change.

The [live benchmark and baseline](benchmark.md) cover queue delay, blocking
I/O time, client CPU and xruns on HDA and USB. Run it separately with explicit
device paths.

The [latency guide](latency.md) covers negotiated and adaptive buffering
and timestamped engine positions.
The [hardware checks](hardware.md) cover simultaneous playback and capture,
profile replay and moving a live PulseAudio stream between HDA and USB.
