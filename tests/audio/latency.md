# Negotiating PCM buffering on OSS4

Use the extension when an application knows how much audio it wants in its
ring. A 20 ms request at 48 kHz mono S16 corresponds to 960 frames, or
1,920 bytes, split into four 240-frame fragments. The device may negotiate
a different size. Playback can also have data waiting downstream in vmix
and in the USB pipeline.

Build the core and drivers as a set using the [Linux instructions](../../README.Linux.md).
The [public header](../../include/soundcard.h) defines the extension. Older
OSS installations may reject these ioctls. Existing applications can keep
using `SNDCTL_DSP_SETFRAGMENT` and `SNDCTL_DSP_POLICY` with their existing
buffering rules.

## Try a target

Find the device with `ossinfo -v2`. Use a free device on a test system.
A timed playback run sends digital silence. A timed capture run activates
the selected input and discards all samples. The tool does not control PTT.
Keep transmit disabled for bench tests and avoid taking over a codec used
by a radio daemon.

```sh
osslatency -d /dev/dsp -c 1 -t 20000
osslatency -d /dev/dsp -c 1 -t 20000 -s 30
osslatency -d /dev/dsp -c 1 -t 20000 -i -s 30
```

With no `-s`, the tool opens and configures a stream without reading or
writing audio. The default is 48 kHz stereo S16. Use `-x` to request direct
access if the device is idle. Check the reported engine because exclusive
access depends on system policy. Each open configures only that stream.
Running the tool cannot retune a radio daemon or a PulseAudio stream.

### Reading the report

| Output | Meaning |
| --- | --- |
| `engine`, `engine_hz` | Path and clock that govern fragment sizing. The application rate may differ. |
| `min_frames`, `max_frames`, `step_frames` | Smallest, largest and incremental fragment sizes in engine frames. |
| `negotiated_us`, `fragment_us` | Total ring capacity and one fragment duration, rounded independently. |
| `limit_us` | Software queue limit at the end of a timed run. Adaptive playback can lower it while the ring stays the same size. |
| `mean_us`, `peak_us` | Average and maximum sampled playback queue or capture backlog after transfers. |
| `max_wait_us` | Longest timed read or write, including time waiting for the thread to run. |
| `xruns`, `frames_s`, `cpu_pct` | Underruns or overruns, application frames per second and client CPU as a percentage of one core. |

For example, the [USB headset test](hardware.md) negotiated an 8 ms ring
and reported about 10 ms queued. Playback can include samples already
passed downstream. A capture backlog of zero means the reader drained
the available data. Neither reading measures physical round-trip delay.

## Compare and reuse settings

```sh
osslatency -d /dev/dsp -c 1 -b -s 30 > playback.profile
osslatency -d /dev/dsp -c 1 -p playback.profile -s 120
```

Each candidate gets a fresh open and a one-second warmup. The benchmark
requests 40, 20, 12 and 8 ms. Different requests may round to the same ring.
The tool samples the queue after transferring approximately one engine
fragment at the application rate. It excludes warmup and drain from the
xrun count and rejects trials with xruns or throughput outside ±2% of
the requested rate. A failed sweep writes no profile entry.

The last line of a successful sweep identifies the lowest measured mean
queue among qualifying runs. Replay checks the OSS engine handle,
direction, format, channels, rate, adaptation setting and engine constraints.
A change of vmix client can change the handle. A profile is local to this
test and sets no system defaults. Recheck under representative CPU and
USB load. Choose extra margin for a transmitter and verify actual modem
decoding, the beginning and end of transmissions and turnaround separately.

## Application interface

Set format, channels and rate before negotiating. Use one direction per call.
On a duplex stream set both directions before the first transfer or buffer
query. A GET before SET reports limits without fixing or starting the ring.

```c
#include <sys/ioctl.h>
#include <soundcard.h>

int configure_tx(int fd, oss_latency_t *result)
{
    oss_latency_t l = { .direction = PCM_ENABLE_OUTPUT, .requested_us = 20000 };
    if (ioctl(fd, SNDCTL_DSP_SETLATENCY, &l) < 0)
        return -1;
    *result = l;
    return 0;
}

int query_rx(int fd, oss_latency_t *result)
{
    *result = (oss_latency_t){ .direction = PCM_ENABLE_INPUT };
    return ioctl(fd, SNDCTL_DSP_GETLATENCY, result);
}
```

- A zero request selects an automatic 20 ms starting target. The largest
  accepted request is 2,000,000 microseconds. The core rounds to the
  nearest allowed fragment size and clamps to the available ring.
- `rate`, `frame_bytes`, `fragment_frames` and `fragment_bytes` describe
  the engine. With format or rate conversion, use GETOSPACE or GETISPACE
  for application bytes. `min_frames`, `max_frames` and `step_frames` describe
  the allowed range and granularity for the four-fragment path.
- `OSS_LATENCY_FIXED` indicates committed geometry. `negotiated_us` is the
  entire ring capacity. `queue_limit_us` is the current software limit.
  `queued_us` measures playback queue delay including reported downstream
  buffering, or readable capture backlog. It is zero before start.
  Physical round-trip latency requires a loopback measurement.
- SET rejects mapped streams, unsupported engines, conflicts with legacy
  sizing requests and late reconfiguration. Reopen to change the format
  or ring geometry. Linux mmap is unavailable after SET.
- To enable adaptive playback, set `flags = OSS_LATENCY_ADAPTIVE` on SET,
  or run `osslatency -d /dev/dsp -a -s 30`. After ten seconds of engine progress without
  underruns, writes can queue three periods instead of four. An underrun
  restores the fourth period and restarts the timer. Existing queued data
  stays in place. Capture always uses the full negotiated ring.

### Handling a rejected request

Probe with GET after selecting the PCM format. If the running driver lacks
the extension, an older OSS build may return `EINVAL` even with a valid
direction. Check the loaded modules as well as the userspace header.
Applications that support older drivers can reopen and use their existing
fragment policy. Avoid silently falling back on a configuration error.

| Error on a supporting driver | What to check |
| --- | --- |
| `EINVAL` | Select exactly one direction, keep the target in range and request adaptation only for playback. Pass only input flags to SET. |
| `EACCES` | Open with read access for capture or write access for playback. |
| `EBUSY` on SET | Reopen and negotiate before I/O, buffer queries or legacy sizing calls. |
| Unsupported operation | Check the engine, format and available buffer size. Use read/write I/O without mmap. |

## Driver constraints

| Path | Sizing rule |
| --- | --- |
| HDA | Whole frames aligned to 128-byte descriptors. Use the interrupt-rate limit where four periods fit. A smaller DMA allocation may require faster interrupts. |
| OSS USB | Respect the driver's block bounds and its 1 ms packet cadence. At integral frames per millisecond, size in whole packets. At fractional rates, allow a variable packet length and align to frames. |
| vmix | Use multiples of the corresponding master callback size. Client requests leave other streams and the master clock alone. Loopback and vmix's local floating-point SRC are excluded. |

For a radio application, service playback and capture independently when
possible. An application that alternates blocking writes and reads can
starve playback while it waits for input. A successful one-direction
benchmark alone does not establish duplex stability. See the
[duplex bench procedure and physical measurements](hardware.md).

## Validation in a Linux 6.12 guest

A QEMU guest with emulated HDA and USB audio and a silent audio backend
exercised the driver API. An exclusive USB playback sweep at 48 kHz stereo
S16 with three seconds per target produced the following results.

| Requested ring | Mean queued | Frames/s | Xruns |
| ---: | ---: | ---: | ---: |
| 40 ms | 40.860 ms | 47,965 | 0 |
| 20 ms | 20.874 ms | 47,809 | 0 |
| 12 ms | 12.756 ms | 47,440 | 0 |
| 8 ms | 8.753 ms | 47,583 | 3 |

The sweep selected 12 ms. Replay succeeded on USB and rejected a different
HDA engine. In a separate adaptive USB trial, the negotiated 20 ms ring
remained fixed and the write limit fell to 15 ms. A sweep during concurrent
builds rejected every candidate for timing drift or xruns.

With a single thread alternating blocking mono writes and reads on HDA
vmix, both legacy and negotiated rings reported playback underruns.
Independent mono playback and capture processes at 48 kHz reported zero
xruns in a four-second measured window. The tests exclude close and drain.
These results exercise negotiation and failure handling under emulation.
Measure the actual radio codec and application before selecting a TX profile.
