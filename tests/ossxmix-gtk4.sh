#!/bin/sh
# GTK4 mixer callbacks, device selection and reload without OSS hardware.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test-ossxmix"; rmdir "$tmp"' EXIT
${CC:-cc} -Wall -Werror ${CFLAGS:-} -DOSS_GTK4 -Iinclude -Icmd/ossxmix -x c - \
  $(pkg-config --cflags --libs gtk4) -o "$tmp/test-ossxmix" <<'EOF'
#include <assert.h>
#include <sys/ioctl.h>
static int fake_ioctl (unsigned long request, void *arg);
#define ioctl(fd, request, arg) fake_ioctl (request, arg)
#define main ossxmix_main
#include "ossxmix4.c"
#undef main
#undef ioctl

static oss_mixext fake[] = {
  {.type = MIXT_DEVROOT}, {.type = MIXT_MARKER},
  {.type = MIXT_STEREOSLIDER16, .extname = "front", .maxvalue = 500,
   .flags = MIXF_WRITEABLE | MIXF_CENTIBEL},
  {.type = MIXT_ONOFF, .extname = "headph.mute", .flags = MIXF_WRITEABLE},
  {.type = MIXT_ENUM, .extname = "vmix0-src", .flags = MIXF_WRITEABLE,
   .maxvalue = 4, .enum_present = {9}},
  {.type = MIXT_MONOSLIDER16, .extname = "vmix0.pcm5", .id = "@pcm5",
   .flags = MIXF_PCMVOL | MIXF_WRITEABLE, .maxvalue = 250},
  {.type = MIXT_STEREOPEAK, .extname = "vmix0-outvu", .maxvalue = 144},
  {.type = MIXT_VALUE, .extname = "vmix0-rate", .flags = MIXF_HZ},
  {.type = MIXT_MONOSLIDER, .extname = "rec.vol", .maxvalue = 255}
};
static int values[] = {0, 0, (200 << 16) | 200, 1, 3, 150, 72 | (144 << 8), 48000, 127};
static int writes, present = 1, changed, stale;
static const char *node = "/dev/null";

static int
fake_ioctl (unsigned long request, void *arg)
{
  oss_mixext *e = arg;
  oss_mixer_value *v = arg;
  oss_mixerinfo *info = arg;
  oss_mixer_enuminfo *names = arg;
  int i;
  switch (request)
    {
    case SNDCTL_MIX_NRMIX: *(int *)arg = 2; break;
    case SNDCTL_MIXERINFO:
      info->enabled = info->dev == 0 || present;
      info->priority = info->dev;
      info->modify_counter = changed;
      info->nrext = G_N_ELEMENTS (fake);
      strcpy (info->devnode, node);
      strcpy (info->name, info->dev ? "USB" : "HDA");
      break;
    case SNDCTL_MIX_EXTINFO:
      i = e->ctrl;
      *e = fake[i];
      e->ctrl = i;
      e->timestamp = 17;
      break;
    case SNDCTL_MIX_ENUMINFO:
      names->nvalues = 4;
      names->strindex[3] = 4;
      memcpy (names->strings, "Off\0High", 9);
      break;
    case SNDCTL_ENGINEINFO:
      strcpy (((oss_audioinfo *)arg)->label, "Music \xc3");
      break;
    case SNDCTL_MIX_READ:
      assert (v->timestamp == 17);
      v->value = values[v->ctrl];
      break;
    case SNDCTL_MIX_WRITE:
      assert (v->timestamp == 17);
      if (stale) { errno = EIDRM; return -1; }
      values[v->ctrl] = v->value;
      writes++;
      break;
    default: assert (0);
    }
  return 0;
}

static gboolean
test_mixer (gpointer data)
{
  Control *f = &controls[2];
  assert (current.dev == 1 && writes == 0);
  assert (use_sections (records, current.nrext));
  assert (gtk_check_button_get_active (GTK_CHECK_BUTTON (f->link)));
  assert (gtk_drop_down_get_selected (GTK_DROP_DOWN (controls[4].widget)) == 1);
  assert (!gtk_widget_get_sensitive (controls[8].widget));
  assert (strstr (gtk_label_get_text (GTK_LABEL (controls[5].title)), "Music"));
  assert (g_utf8_validate (gtk_label_get_text (GTK_LABEL (controls[5].title)), -1, NULL));
  assert (!strcmp (gtk_label_get_text (GTK_LABEL (controls[7].widget)), "48 kHz"));
  values[2] = (300 << 16) | 250;
  values[3] = values[4] = 0;
  changed++;
  for (int i = 0; i < 4; i++) poll_mixer (NULL);
  assert (writes == 0 && !gtk_check_button_get_active (GTK_CHECK_BUTTON (f->link)));
  assert (gtk_range_get_value (GTK_RANGE (f->left)) == 250);
  assert (gtk_range_get_value (GTK_RANGE (f->right)) == 300);
  assert (gtk_level_bar_get_value (GTK_LEVEL_BAR (controls[6].left)) == .5);
  gtk_range_set_value (GTK_RANGE (f->left), 400);
  assert (values[2] == ((300 << 16) | 400));
  gtk_check_button_set_active (GTK_CHECK_BUTTON (f->link), TRUE);
  assert (values[2] == ((400 << 16) | 400));
  gtk_range_set_value (GTK_RANGE (f->right), 380);
  assert (values[2] == ((380 << 16) | 380) && writes == 3);
  gtk_drop_down_set_selected (GTK_DROP_DOWN (controls[4].widget), 1);
  gtk_check_button_set_active (GTK_CHECK_BUTTON (controls[3].widget), TRUE);
  assert (values[4] == 3 && values[3] == 1 && writes == 5);
  stale = 1;
  gtk_range_set_value (GTK_RANGE (f->right), 390);
  assert (reload);
  stale = 0;
  poll_mixer (NULL);
  assert (!reload && writes == 5 && current.dev == 1);
  node = "/dev/zero";
  discover ();
  assert (!strcmp (current.devnode, node) && current.dev == 1 && writes == 5);
  gtk_drop_down_set_selected (GTK_DROP_DOWN (selector), 0);
  assert (current.dev == 0);
  gtk_drop_down_set_selected (GTK_DROP_DOWN (selector), 1);
  present = 0;
  discover ();
  assert (current.dev == 0 && devices->len == 1);
  present = 1;
  read_only = classic_layout = TRUE;
  discover ();
  assert (current.dev == 0 && devices->len == 2);
  assert (!gtk_widget_is_sensitive (controls[2].left));
  gtk_range_set_value (GTK_RANGE (controls[2].left), 100);
  assert (writes == 5);
  gtk_window_destroy (GTK_WINDOW (window));
  return G_SOURCE_REMOVE;
}

int
main (int argc, char **argv)
{
  g_setenv ("OSS_MIXERDEV", "/dev/null", TRUE);
  g_idle_add (test_mixer, NULL);
  int result = ossxmix_main (argc, argv);
  assert (mixer_fd == -1 && controls == NULL && writes == 5);
  puts ("GTK4 mixer callbacks, read-only mode and hotplug passed");
  return result;
}
EOF
GTK_A11Y=none GSK_RENDERER=cairo G_DEBUG=fatal-criticals \
  timeout 20 xvfb-run -a dbus-run-session -- "$tmp/test-ossxmix"
