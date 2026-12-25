# Linux USB audio and PulseAudio

## When moving Firefox to a headset freezes playback

PulseAudio can still list a headphone output after the OSS device behind it has
disconnected. On a HyperX Cloud Jet (USB ID `03f0:03c0`), selecting that output
in Firefox stalled playback. PulseAudio logged `No such device or address`
when it tried to reopen the old PCM node. The same Firefox stream played
normally on the internal HDA output.

Check the live devices and routing as the desktop user.

```sh
lsusb
ossinfo -a
pactl list short modules | grep -w module-oss
pactl list short sinks
pactl list short sources
pactl list sink-inputs
journalctl --user -u pulseaudio.service -n 40 --no-pager
```

Compare each module's `device=` argument with the active entries in
`ossinfo -a`. Parentheses around a device indicate that it is disabled.
An old node can still exist in `/dev/oss`. An idle PulseAudio sink can also
be `SUSPENDED` during normal operation. Check for an open error when trying
to play audio.

The affected machine showed these paths. The numbers depend on the order
in which OSS discovered the interfaces.

| Interface | Disconnected | Active |
| --- | --- | --- |
| Playback | `/dev/oss/usb03f003c0-1/pcm0` | `/dev/oss/usb03f003c0-4/pcm0` |
| Microphone | `/dev/oss/usb03f003c0-2/pcmin0` | `/dev/oss/usb03f003c0-5/pcmin0` |

## Recover a live session

The commands below show the HyperX session. Substitute the current paths,
module IDs, stream ID and names from your system. Record the original module
arguments, default devices, levels and mute settings first. Check for active
recordings before replacing a microphone module. Leave unrelated modules
loaded so applications such as QEMU can keep using HDA.

```sh
pactl info
pactl list short source-outputs
pactl get-sink-volume hyperx-output
pactl get-source-volume hyperx-input
pactl get-sink-mute hyperx-output
pactl get-source-mute hyperx-input
```

Move the affected stream to a working output first. Use the Firefox
**sink input** ID from `pactl list sink-inputs`. For unloading, use the
**module** IDs from `pactl list short modules`. Replace only stale modules.

```sh
pactl move-sink-input 2733 pulse-output
pactl unload-module 22
pactl load-module module-oss device=/dev/oss/usb03f003c0-4/pcm0 \
    sink_name=hyperx-output playback=1 record=0 mmap=0 rate=48000 \
    sink_properties=device.description=HyperX_Cloud_Jet_OSS
pactl unload-module 23
pactl load-module module-oss device=/dev/oss/usb03f003c0-5/pcmin0 \
    source_name=hyperx-input playback=0 record=1 mmap=0 rate=48000 \
    source_properties=device.description=HyperX_Cloud_Jet_Mic_OSS
```

Check volume and mute before returning the stream to the headset. On this
setup PulseAudio's OSS modules shared the default mixer, so changing a level
could also affect HDA. Use `ossinfo -x` and `ossmix -d N` to identify the
actual hardware controls. Recheck the Firefox stream ID if playback restarted.

```sh
pactl move-sink-input 2733 hyperx-output
pactl list short sink-inputs
pactl list short sinks
ossinfo -a -v2
```

During playback the stream should point to the running headset sink, and
OSS should show PulseAudio using the active USB playback engine. Confirm
that playback advances and the journal has no new device-open errors.

These commands affect the running server only. If you have explicit
`module-oss` lines in `~/.config/pulse/default.pa`, check them against the
paths after a fresh boot before editing them. The higher numbers in this
example can disappear after a driver reload.

## How Linux reconnects a headset

Each USB control, playback and recording interface has its own OSS slot.
The Linux wrapper in `setup/Linux/oss/build/usb_wrapper.inc` gives these
interfaces a shared device key for `find_devc()` in `oss_usb.c`. During a
single driver load, a reconnect can reuse the previous slots, mixer and
PCM names even when the device changes ports.

- Vendor and product IDs must match. A nonempty USB serial identifies a
  previously disconnected device across ports. The interface number selects
  its original slot.
- Without a serial, the device must return to the same USB bus and port path.
  With duplicate serials already known to OSS, an exact bus and port match
  resolves the ambiguity. Devices with indistinguishable serials cannot
  always be told apart on first encounter.
- A group with a live interface stays reserved for that USB device.
  If no suitable group exists, OSS allocates new slots.
- Rebooting or unloading the driver clears this history. A newly installed
  module takes effect on the next load. An existing stale PulseAudio route
  may still need the recovery steps above.

## Debian upgrades and driver reloads

The port-change fix is included in the source for Debian revision
`4.2-build2020-17`. Revision `-16` introduced the upgrade behavior that
leaves loaded modules running. Check the installed packages, DKMS builds
and running OSS build separately.

```sh
dpkg-query -W oss4-base oss4-dkms
dkms status -m oss4
cat /etc/oss4/version.dat
ossinfo -v1
```

If the installed and running build timestamps differ, reboot when convenient.
For a live reload, save the mixer with `sudo savemixer`, move active streams
to a temporary sink and source, and unload all PulseAudio OSS modules after
saving their arguments. Suspending a sink can leave mixer handles open.
Check `lsmod` for busy drivers and close remaining OSS clients before using
`sudo env SYSTEMCTL_SKIP_REDIRECT=1 /etc/init.d/oss4-base unload` followed by
`sudo env SYSTEMCTL_SKIP_REDIRECT=1 /etc/init.d/oss4-base start`. Avoid `force-reload` during an active
session because it can terminate applications. Restore the PulseAudio
modules, routes, volumes and mute settings, then check the running build.

## Verify the fix

Run `python3 tests/driver-controls.py` from the repository root for simulated
reconnection tests. In a clean checkout with Debian build dependencies and
kernel headers installed, run `tests/build-linux-modules.sh` to compile the
drivers and compare them with the DKMS module list.

For a hardware check, use a headset with a unique serial. Record the active
paths, mixer settings and PulseAudio routes. Unplug it, wait for disconnect,
then reconnect it on another port without unloading OSS. Confirm that the
same playback and capture paths are active, the mixer settings are retained,
and switching Firefox between HDA and the headset works. Repeat on the
original port and check that no additional device instances appeared.
