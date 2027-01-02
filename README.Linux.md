# Building OSS4 on Linux

Use a clean checkout, a C build toolchain and the prepared headers for the
target kernel. On Debian the usual packages are `build-essential` and
`linux-headers-$(uname -r)`. Run these commands from the repository root.

```sh
kdir=/lib/modules/$(uname -r)/build
make -j4 -C "$kdir" M="$PWD" modules
```

This builds `osscore.ko` and 32 driver modules in the repository root.
It does not install or load them. Kbuild compiles the original sources and
resolves all module dependencies in one modpost pass. The host compiler
builds a small tool to generate each Linux wrapper and configuration header
from that driver's metadata. The target compiler uses kernel headers and
the target's byte order and errno values.

For a different kernel, set `kdir` to its build directory. Clean before
switching kernels or changing the set of drivers so obsolete modules are
removed.

```sh
make -C "$kdir" M="$PWD" clean
```

## Building the graphical mixer

`configure` prefers GTK4 and falls back to GTK2 when only the GTK2
development files are available. On Debian install `pkg-config` and
`libgtk-4-dev` or `libgtk2.0-dev`. The selection happens at build time.
Both versions produce `ossxmix`. The mixer uses the existing OSS mixer
interface and can run without rebuilding or reloading the kernel modules.

From a clean source tree, build the mixer in an empty directory.

```sh
src=$PWD
mkdir -p build-tree/mixer
cd build-tree/mixer
"$src/configure" --enable-libsalsa=NO
make -C cmd/ossxmix
target/bin/ossxmix
```

Use `--with-gtk=2` or `--with-gtk=4` in a fresh build directory to
require a particular toolkit. GTK4 has a device selector and a read-only
mode (`ossxmix -r`). GTK2 retains the original tabs and tray integration.
See the [mixer manual](cmd/ossxmix/ossxmix.man) for options.

Run `tests/ossxmix-gtk4.sh` and `tests/ossxmix-layout.sh` from the repository
root to test GTK4 and GTK2 respectively. They use mock controls on Xvfb.
Install the corresponding development packages, `xvfb`, `xauth` and
`dbus-daemon` to run both.

## Selecting drivers with Kconfig

The default build includes fixed-point vmix and the full Debian driver set.
The external Kconfig reads and writes `oss.config` when invoked as below.
Leave the repository's `.config` in place for the portable OSS build.

To build the core, vmix, Intel HD Audio and USB audio, start from a clean
tree. Run the kernel's configuration tool in a scratch directory to keep its
generated headers separate from the OSS headers.

```sh
root=$PWD
kdir=/lib/modules/$(uname -r)/build
mkdir -p build-tree/linux-config
(
    cd build-tree/linux-config || exit 1
    printf '%s\n' CONFIG_OSS4_VMIX=y CONFIG_OSS4_HDAUDIO=y CONFIG_OSS4_USB=y > selected
    KCONFIG_CONFIG="$root/oss.config" KCONFIG_ALLCONFIG="$PWD/selected" \
        "$kdir/scripts/kconfig/conf" --allnoconfig "$root/Kconfig"
)
make -j4 -C "$kdir" M="$PWD" modules
```

See [Kconfig](Kconfig) for the other choices. To return to the default
set, run the clean command and move `oss.config` out of the repository root.
The driver choices control which external modules are built. They do not
modify the running kernel's configuration.

## Debian packages and tests

The portable `configure` flow still builds the userspace tools. Debian
stages the same Kbuild files and unmodified kernel sources for DKMS and
module-assistant, along with the userspace build timestamp. A local
`oss.config` is excluded so the packages always provide all drivers.

With the Debian build dependencies installed, build the binary packages in
a fresh checkout using `dpkg-buildpackage -us -uc -b`. Install matching core
and driver modules as a set. A standalone build has its own timestamp and
can have different symbol versions from an older package.

Run the checks in a fresh checkout with the dependencies listed in
[the Linux workflow](.github/workflows/linux-modules.yml).

```sh
python3 tests/driver-controls.py
python3 tests/audio-regression.py
tests/build-linux-modules.sh "$kdir"
```

The module test compares the direct and staged builds with the DKMS module
list. It also checks a reduced configuration without vmix, generated-file
cleanup and incremental driver regeneration. No root privileges or active
sound devices are required.

## Measuring and tuning PCM latency

HDA, USB and vmix clients can request a buffer duration per stream. Existing
applications keep their current buffering unless they opt in. The Debian
`oss4-base` package built from this tree includes `osslatency` and its man
page. A modules-only build leaves userspace unchanged. To try the tool from
the repository root with matching drivers already loaded, run

```sh
cc -O2 -Iinclude cmd/osslatency/osslatency.c -o ./osslatency
ossinfo -v2
./osslatency -d /dev/dsp -c 1 -t 20000
```

Choose a free PCM device from `ossinfo`. This example requests a 20 ms ring
and prints the engine and fragment sizes without transferring samples.
Closing the stream releases the settings.

Add `-P -s 30` to play silence for a timed run and compare the engine
rate with the host monotonic clock. The report identifies the position
source so you can distinguish HDA hardware progress, USB packet updates
and the vmix software cursor.

- [Choose a target, run a sweep and use the C API](tests/audio/latency.md)
- [Read timestamped engine positions](tests/audio/latency.md#timestamped-engine-positions)
- [Compare direct USB with vmix on physical hardware](tests/audio/hardware.md)
- [Measure legacy fragment sizing and audio core copies](tests/audio/benchmark.md)
- [Run the hardware-free regression suite](tests/audio/README.md)
