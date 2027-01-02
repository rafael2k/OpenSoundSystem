"""Run OSS audio paths in userspace with in-memory DMA rings and USB requests."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def section(source, first, after):
    """Keep contiguous production routines, including their local helpers."""
    start = source.index(first)
    return source[start:source.index(after, start)]


def prepare(tmp):
    # The full core and USB driver require kernel services. Compile their
    # actual ioctl and packet handlers without the device registration code.
    core = Path("kernel/framework/audio/oss_audio_core.c").read_text()
    usb = Path("kernel/drv/oss_usb/ossusb_audio.c").read_text()
    output = Path("kernel/framework/vmix_core/vmix_output.c").read_text()
    (tmp / "space.inc").write_text(
        section(core, "static void\nposition_discontinuity (", "static void\nreset_dmap (")
        + section(core, "static oss_uint64_t\nget_output_pointer (", "#define xrand(")
        + section(core, "static void\nlatency_underrun (", "static int\nfind_output_space ("))
    (tmp / "reset.inc").write_text(
        section(core, "static void\nreset_dmap (", "int\noss_alloc_dmabuf ("))
    (tmp / "counter.inc").write_text(
        section(core, "void\noss_audio_inc_byte_counter (", "static void\ndo_inputintr ("))
    (tmp / "usb.inc").write_text(
        section(usb, "#define TMPBUF_SIZE", "\n") + "\n"
        + section(usb, "static void start_input (", "static void\nplay_callback (")
        + section(usb, "static void\nrec_callback (", "#if 0")
        + section(usb, "static int\ninput_request_size (", "static void\nusbaudio_trigger ("))
    (tmp / "output.inc").write_text(output[:output.index("static void\nvmix_play_callback (")])
    (tmp / "io.inc").write_text(
        section(core, "static void\ncopy_read_noninterleaved(", "static void\nlatency_underrun (")
        + section(core, "static void\nstore_tmp_data (", "#ifdef MANAGE_DEV_DSP"))


with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    prepare(tmp)
    for name in ("accounting", "capture", "playback", "conversion", "copies"):
        binary = tmp / name
        subprocess.run([os.environ.get("CC", "cc"), "-std=c99", "-O2", "-Wall",
                        *shlex.split(os.environ.get("CFLAGS", "")), "-UNDEBUG",
                        "-Itests/audio", "-Iinclude", "-Ikernel/framework/include",
                        "-Ikernel/framework/vmix_core", "-Ikernel/framework/audio", "-I" + directory,
                        "-x", "c", f"tests/audio/{name}.inc",
                        *(["kernel/framework/audio/oss_grc3.c"] if name in ("conversion", "copies") else []),
                        "-o", binary], check=True)
        subprocess.run([binary], cwd=tmp, check=True, timeout=10)
        print(f"audio {name} passed", flush=True)
