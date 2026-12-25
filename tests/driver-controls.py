"""Compile the driver routines with mock buses so failures need no hardware."""
from pathlib import Path
import re
import subprocess
import tempfile


def functions(source, names):
    bodies = []
    for name in names.split():
        match = re.search(r"^(?:static )?(?:int|void)\n" + name + r" \(.*?^}", source, re.M | re.S)
        if not match:
            raise ValueError(f"Missing function {name}")
        bodies.append(match.group())
    return "\n".join(bodies)


def check(name, code):
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / name
        subprocess.run(["cc", "-std=c99", "-x", "c", "-", "-o", binary],
                       input="#include <assert.h>\n" + code, text=True, check=True)
        subprocess.run([binary], check=True)
        print(f"{name} passed")


hda = Path("kernel/drv/oss_hdaudio/oss_hdaudio.c").read_text()
check("hda-attach", "\n".join(line for line in hda.splitlines()
                             if line.startswith("#define INTEL_")) + r"""
#define PCI_VENDOR_ID 0
#define PCI_DEVICE_ID 1
#define EPROBE_DEFER 517
#define cmn_err(...) ((void)0)
typedef unsigned short oss_device_t;
#define pci_read_config_word(dev, reg, out) (*(out) = (dev)[reg])
static int already_attached, bound, defer, success, attempts;
#define hda_i915_init(dev) (++bound)
#define hda_i915_exit(dev) (bound = 0)
#define hda_i915_should_defer() defer
#define hda_attach_controller(dev, vendor, device) (++attempts, success)
""" + functions(hda, "hda_uses_i915 oss_hdaudio_attach") + r"""
int main(void) {
    oss_device_t dev[] = {0x1002, INTEL_DEVICE_SKL};
    defer = 1;
    assert(oss_hdaudio_attach(dev) == 0 && attempts == 1);
    dev[0] = INTEL_VENDOR_ID;
    dev[1] = INTEL_DEVICE_ICH7;
    assert(oss_hdaudio_attach(dev) == 0 && attempts == 2);
    dev[1] = INTEL_DEVICE_SKL;
    assert(oss_hdaudio_attach(dev) == -EPROBE_DEFER && attempts == 2);
    assert(!bound && !already_attached);
    defer = 0;
    assert(!oss_hdaudio_attach(dev) && !bound && !already_attached);
    success = 1;
    assert(oss_hdaudio_attach(dev) && bound == 1 && already_attached);
    assert(!oss_hdaudio_attach(dev) && bound == 1 && attempts == 4);
}
""")

usb = Path("kernel/drv/oss_usb/oss_usb.c").read_text()
check("usb-mixer", r"""
#define OSS_EIO (-5)
#define GET_CUR 1
#define TY_FEAT 1
#define TY_MIXER 2
#define TY_SELECT 3
#define CTL_KNOWN 1
#define cmn_err(...) ((void)0)
typedef struct { int typ; } unit_t;
typedef struct {
    int index, min_ch, max_ch, global, min, max, scale, value, flags;
    unit_t *unit;
} usb_control_t;
typedef struct { int disabled, ncontrols; usb_control_t *controls; } ossusb_devc;
static struct mixer { ossusb_devc *devc; } mixer, *mixer_devs[] = { &mixer };
#define OSS_EPIPE (-32)
#define OSS_EINVAL (-22)
#define SNDCTL_MIX_READ 0
#define SNDCTL_MIX_WRITE 1
static int results[2], calls;
#define udi_usb_snd_control_msg(...) results[calls++]
#define udi_usb_rcv_control_msg(dev, ep, rq, type, val, idx, buf, len, t) \
    ((buf)[0] = 1, (buf)[1] = 0, results[calls++])
""" + functions(usb, "decode_vol encode_vol read_feature_value write_feature_value "
                     "read_mixer_value write_mixer_value read_unit read_current_value "
                     "write_current_value mixer_func") + r"""
int main(void) {
    unit_t unit = { TY_FEAT };
    usb_control_t c = {.index=1, .max_ch=1, .max=255, .scale=255,
                       .value=42, .unit=&unit};
    ossusb_devc dev = {.ncontrols=1, .controls=&c};
    mixer.devc = &dev;
    results[0] = 2;
    results[1] = -32;
    assert(mixer_func(0, 0, SNDCTL_MIX_WRITE, 0x1234) == -32);
    assert(mixer_func(0, 0, SNDCTL_MIX_READ, 0) == 42);
    calls = 0;
    results[1] = 1;
    assert(write_current_value(0, &c, 0x1234) == OSS_EIO);
    calls = 0;
    assert(!read_current_value(0, &c) && c.value == 42);
    calls = 0;
    results[1] = 2;
    assert(read_current_value(0, &c) && c.value == 0x101);
    calls = 0;
    assert(write_current_value(0, &c, 0x1234) == 0x1234);
    for (unit.typ = TY_FEAT; unit.typ <= TY_SELECT; unit.typ++) {
        results[0] = unit.typ == TY_SELECT ? 0 : 1;
        calls = 0;
        assert(!read_current_value(0, &c) && c.value == 0x101);
        calls = 0;
        assert(write_current_value(0, &c, 1) == OSS_EIO);
    }
}
""")

wrapper = Path("setup/Linux/oss/build/usb_wrapper.inc").read_text()
check("usb-replug", r"""
#include <string.h>
struct bus { int busnum; };
struct usb_device {
    struct bus *bus;
    const char *devpath, *serial;
    struct { int idVendor, idProduct; } descriptor;
};
typedef struct {
    int enabled, group, vendor, product, iface_number, busnum;
    struct usb_device *usb_dev;
} udi_usb_devc;
static udi_usb_devc usb_devc_list[16];
static int ndevs;
""" + functions(wrapper, "udi_device_group udi_interface_slot") + r"""
static int attach(struct usb_device *dev, int number) {
    int group = udi_device_group(dev);
    int slot = udi_interface_slot(group, number);
    if (slot == ndevs)
        ndevs++;
    usb_devc_list[slot] = (udi_usb_devc){
        1, group, dev->descriptor.idVendor, dev->descriptor.idProduct,
        number, dev->bus->busnum, dev
    };
    return slot;
}
int main(void) {
    struct bus a = {1}, b = {2};
    struct usb_device original = {&a, "5", "headset", {0x03f0, 0x03c0}};
    struct usb_device moved = {&b, "2.1", "headset", {0x03f0, 0x03c0}};
    struct usb_device other = {&a, "5", "different", {0x03f0, 0x03c0}};
    for (int i = 0; i < 3; i++)
        assert(attach(&original, i) == i);
    usb_devc_list[0].enabled = 0;
    assert(udi_device_group(&moved) == ndevs); /* still in use */
    usb_devc_list[1].enabled = usb_devc_list[2].enabled = 0;
    assert(udi_device_group(&other) == ndevs);
    moved.descriptor.idProduct++;
    assert(udi_device_group(&moved) == ndevs);
    moved.descriptor.idProduct--;
    assert(attach(&moved, 0) == 0);
    assert(attach(&moved, 2) == 2);
    assert(attach(&moved, 1) == 1);
    assert(ndevs == 3);

    /* A second device with a duplicate serial gets its own slots. */
    assert(attach(&original, 0) == 3);
    for (int i = 0; i < ndevs; i++)
        usb_devc_list[i].enabled = 0;
    other.serial = "headset";
    assert(udi_device_group(&other) == 3);
    other.devpath = "4";
    assert(udi_device_group(&other) == ndevs);

    /* A port path alone is ambiguous across USB buses. */
    ndevs = 0;
    original.serial = NULL;
    assert(attach(&original, 0) == 0);
    usb_devc_list[0].enabled = 0;
    moved.serial = "";
    moved.devpath = original.devpath;
    assert(udi_device_group(&moved) == ndevs);
    moved.bus = &a;
    assert(attach(&moved, 0) == 0);
}
""")
