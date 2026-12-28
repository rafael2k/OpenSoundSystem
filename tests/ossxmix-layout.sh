#!/bin/sh
# Exercise the GTK mixer on a virtual display without OSS hardware.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test-ossxmix"; rmdir "$tmp"' EXIT

cc -Wall -Wno-deprecated-declarations -Iinclude -Icmd/ossxmix -x c - \
  cmd/ossxmix/gtkvu.c $(pkg-config --cflags --libs gtk+-2.0) \
  -o "$tmp/test-ossxmix" <<'EOF'
#include <assert.h>
#include <sys/ioctl.h>
static int mixer_ioctl (unsigned long request, void *arg);
#define ioctl(fd, request, arg) mixer_ioctl (request, arg)
#define main ossxmix_main
#include "ossxmix.c"
#undef main
#undef ioctl

static oss_mixext controls[] = {
  {.type = MIXT_DEVROOT},
  {.type = MIXT_MARKER},
  {.type = MIXT_STEREOSLIDER16, .id = "front", .extname = "front",
   .flags = MIXF_WRITEABLE | MIXF_CENTIBEL, .maxvalue = 500},
  {.type = MIXT_ONOFF, .id = "mute", .extname = "headph.mute",
   .flags = MIXF_WRITEABLE, .maxvalue = 1},
  {.type = MIXT_MONOSLIDER16, .id = "vmix0-outvol", .extname = "vmix0-outvol",
   .flags = MIXF_PCMVOL | MIXF_CENTIBEL, .maxvalue = 250},
  {.type = MIXT_STEREOPEAK, .id = "vmix0-outvu", .extname = "vmix0-outvu",
   .maxvalue = 144}
};
static int values[] = {0, 0, (200 << 16) | 200, 1, 200, 0};
static int writes;

static int
mixer_ioctl (unsigned long request, void *arg)
{
  oss_mixext *rec = arg;
  oss_mixer_value *value = arg;
  oss_mixerinfo *info = arg;
  int i;

  switch (request)
    {
    case SNDCTL_MIXERINFO:
      info->enabled = 1;
      info->nrext = G_N_ELEMENTS (controls);
      info->caps = 0;
      info->modify_counter = 1;
      break;
    case SNDCTL_MIX_EXTINFO:
      i = rec->ctrl;
      *rec = controls[i];
      rec->ctrl = i;
      break;
    case SNDCTL_MIX_READ:
      value->value = values[value->ctrl];
      break;
    case SNDCTL_MIX_WRITE:
      writes++;
      values[value->ctrl] = value->value;
      break;
    default:
      assert (0);
    }
  return 0;
}

int
main (int argc, char **argv)
{
  GtkWidget *page;
  ctlrec_t *stereo;

  gtk_init (&argc, &argv);
  dev = 0;
  assert (use_sections (controls, G_N_ELEMENTS (controls)));
  controls[5].parent = 1;
  assert (!use_sections (controls, G_N_ELEMENTS (controls)));
  controls[5].parent = 0;
  strcpy (controls[2].extname, "unknown");
  assert (!use_sections (controls, G_N_ELEMENTS (controls)));
  strcpy (controls[2].extname, "front");
  classic_layout = 1;
  assert (!use_sections (controls, G_N_ELEMENTS (controls)));
  classic_layout = 0;

  scrolledwin = gtk_scrolled_window_new (NULL, NULL);
  page = load_devinfo (dev);
  assert (page && peak_list[dev]);
  for (stereo = control_list[dev]; stereo; stereo = stereo->next)
    if (stereo->mixext->ctrl == 2) break;
  assert (stereo && gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (stereo->gang)));
  assert (writes == 0);

  /* External changes must update the display without echoing any writes. */
  fully_started = 1;
  values[2] = (300 << 16) | 250;
  values[3] = 0;
  poll_all (NULL);
  assert (writes == 0);
  assert (!gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (stereo->gang)));
  assert (GTK_ADJUSTMENT (stereo->left)->value == 250);
  assert (GTK_ADJUSTMENT (stereo->right)->value == 200);
  gtk_adjustment_set_value (GTK_ADJUSTMENT (stereo->left), 100);
  assert (values[2] == ((300 << 16) | 400));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (stereo->gang), TRUE);
  assert (values[2] == ((400 << 16) | 400));
  gtk_adjustment_set_value (GTK_ADJUSTMENT (stereo->right), 120);
  assert (values[2] == ((380 << 16) | 380));
  assert (writes == 3);
  puts ("ossxmix layout and mixer callbacks passed");
  gtk_widget_destroy (page);
  gtk_widget_destroy (scrolledwin);
  return 0;
}
EOF
G_DEBUG=fatal-criticals xvfb-run -a "$tmp/test-ossxmix"
