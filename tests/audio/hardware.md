# PCM latency on physical hardware

## Testing a USB radio codec

Use this procedure on a free bench device. Keep PTT and VOX disabled and
leave any codec in use by a radio daemon alone. Timed playback writes
silence and timed capture reads and discards input. The tool has no radio
control interface.

1. Run `ossinfo -v2` and identify the codec's playback and capture nodes.
   They can be separate devices. Replace the example paths below with the
   nodes on the test machine. Check that `-x` actually reports `engine=USB`.
2. Start with fixed 20 ms rings at 48 kHz mono S16. Run the playback and
   capture commands in separate terminals so they overlap. Check the
   negotiated sizes in both directions. Omit `-x` on both streams to test
   sharing through vmix and confirm the reported engine again.

   ```sh
   osslatency -x -d /dev/dsp5 -c 1 -t 20000 -s 60
   ```

   ```sh
   osslatency -x -d /dev/dsp6 -c 1 -t 20000 -i -s 60
   ```

3. Repeat with `-a` on playback only. Compare `limit_us`, `mean_us`,
   `max_wait_us`, throughput and xruns under representative CPU and USB
   load. The [latency guide](latency.md) explains the counters.
4. Close the test streams, sweep each direction separately and replay the
   selected targets together. Use the same device, format and options for
   replay. Check the command's exit status before using a profile.

   ```sh
   osslatency -x -d /dev/dsp5 -c 1 -b -s 30 > playback.profile
   osslatency -x -d /dev/dsp6 -c 1 -i -b -s 30 > capture.profile
   ```

   Run these in separate terminals again.

   ```sh
   osslatency -x -d /dev/dsp5 -c 1 -p playback.profile -s 300
   ```

   ```sh
   osslatency -x -d /dev/dsp6 -c 1 -i -p capture.profile -s 300
   ```

For the Raspberry Pi 4 and IC-7100, measure the codec on the Pi before
choosing a target. Leave headroom for scheduling stalls. The daemon must
request its own settings on each open. Verify modem decoding and RX/TX
turnaround separately, including the first and last audio frames.

## ThinkPad and HyperX results, 2026-12-29

The host ran Linux `6.12.117+deb13-amd64` with an ALC298 HDA codec and
a HyperX Cloud Jet USB headset. The test compared OSS DKMS
`4.2-build2020-19` with the core, HDA and USB modules built together at
`5242bb7`. These measurements apply to the laptop and headset. The Pi and
IC-7100 have yet to be measured.

### Legacy applications and PulseAudio

The [legacy benchmark](benchmark.md) requested four 2,048-byte fragments
for stereo S16 playback and capture at 44.1 and 48 kHz on each device.
Each trial ran once, with one second of warmup and two measured seconds on
the installed build or three on the new build. All eight cases retained
their fragment sizes and counts. Both builds reported zero client xruns
during measurement. On the new build, throughput stayed within 0.17% of
the target rate.

A silent 48 kHz PulseAudio stream moved from HDA to USB and back twice
and drained successfully on both builds. With the new drivers the same
test also passed while a separate 44.1 kHz OSS stream played through USB
vmix. This checks stream progress and routing. It cannot establish audible
quality. Both builds logged occasional underruns around stream shutdown.
The client counters below exclude warmup and drain.

### Concurrent playback and capture

Separate processes requested 20 ms in each direction at 48 kHz mono S16.
Each pair ran for 12 measured seconds with adaptive playback. All six
streams reported zero xruns.

| Path | Playback ring | Final playback limit | Capture ring | Playback frames/s | Capture frames/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| HDA vmix | 21.333 ms | 16 ms | 21.333 ms | 47,978.0 | 47,999.9 |
| USB vmix | 21.333 ms | 16 ms | 42.667 ms | 47,978.6 | 47,998.6 |
| USB direct | 20 ms | 15 ms | 20 ms | 47,979.9 | 48,000.1 |

USB vmix used a 256-frame playback callback and a 512-frame capture
callback. Four capture periods therefore required 2,048 frames. Direct
USB accepted four 240-frame fragments in both directions.

### Direct USB playback sweep

With `-x -c 1 -b -s 3`, all four fixed targets qualified. Each row
reports three seconds of playback after a one-second warmup.

| Negotiated ring | Mean queued | Longest write | Frames/s | Xruns |
| ---: | ---: | ---: | ---: | ---: |
| 40 ms | 42.000 ms | 10.068 ms | 48,000.0 | 0 |
| 20 ms | 21.998 ms | 6.188 ms | 48,000.8 | 0 |
| 12 ms | 13.998 ms | 4.383 ms | 48,000.0 | 0 |
| 8 ms | 9.988 ms | 7.682 ms | 48,000.8 | 0 |

The sweep selected 8 ms. A four-second replay averaged 9.989 ms queued
at 47,999.5 frames/s with zero xruns. The longest write in the original
8 ms trial took nearly a full ring duration. Repeat under sustained load
before adopting that target. The [emulated USB sweep](latency.md#validation-in-a-linux-612-guest)
selected 12 ms on a different engine and workload.
