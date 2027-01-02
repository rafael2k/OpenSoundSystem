/* SPDX-License-Identifier: GPL-2.0-only */
/* GTK4 mixer. Only explicit user edits may change mixer values. */
#ifdef OSS_GTK4
#include <gtk/gtk.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <soundcard.h>
#include "sections.h"

typedef struct
{
  oss_mixext *ext;
  GtkWidget *widget, *left, *right, *link, *value, *title;
  int choices[OSS_ENUM_MAXVALUE], nchoices;
  int engine, shift, distance, peak[2];
  gboolean syncing;
} Control;

static int global_fd = -1, mixer_fd = -1, requested = -1;
static gboolean hide_legacy, read_only, reload, refresh;
static oss_mixerinfo current;
static oss_mixext *records;
static Control *controls;
static GtkWidget *window, *scroll, *selector, *status;
static GArray *devices;

static GtkWidget *
box (GtkOrientation axis, int spacing)
{
  return gtk_box_new (axis, spacing);
}

static void
append (GtkWidget *parent, GtkWidget *child)
{
  gtk_box_append (GTK_BOX (parent), child);
}

static GtkWidget *
label (const char *name)
{
  GtkWidget *w = gtk_label_new (name);
  gtk_label_set_ellipsize (GTK_LABEL (w), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (w), 22);
  return w;
}

static void
report (const char *message)
{
  gtk_label_set_text (GTK_LABEL (status), message);
  gtk_widget_set_visible (status, *message != 0);
}

/* Rebuild on the next timer tick, never while a widget callback is active. */
static gboolean
transfer (Control *c, gboolean write, int *value)
{
  oss_mixext *e = c->ext;
  oss_mixer_value v = { .dev = e->dev, .ctrl = e->ctrl,
                        .timestamp = e->timestamp, .value = *value };
  if (write && (read_only || c->syncing || reload ||
                !(e->flags & MIXF_WRITEABLE) || (e->flags & MIXF_DISABLED)))
    return FALSE;
  if (ioctl (mixer_fd, write ? SNDCTL_MIX_WRITE : SNDCTL_MIX_READ, &v) < 0)
    {
      int err = errno;
      if (err == EIDRM || err == EPIPE || err == ENODEV)
        reload = TRUE;
      if (write)
        {
          report (g_strerror (err));
          refresh = TRUE;
        }
      return FALSE;
    }
  *value = v.value;
  return TRUE;
}

static void
level (Control *c, int left, int right)
{
  char text[64];
  gboolean pair = c->right && left != right;
  if (c->ext->type == MIXT_3D)
    g_snprintf (text, sizeof text, "%d%% / %d°", left, right);
  else if (c->ext->flags & MIXF_CENTIBEL)
    g_snprintf (text, sizeof text, pair ? "%.1f / %.1f dB" : "%.1f dB",
                left / 10., right / 10.);
  else if (c->ext->flags & MIXF_DECIBEL)
    g_snprintf (text, sizeof text, pair ? "%d / %d dB" : "%d dB", left, right);
  else if (pair)
    g_snprintf (text, sizeof text, "%d / %d", left, right);
  else if (!c->right && c->ext->maxvalue != 100)
    g_snprintf (text, sizeof text, "%d / %d", left, c->ext->maxvalue);
  else
    g_snprintf (text, sizeof text, "%d%s", left, c->ext->maxvalue == 100 ? "%" : "");
  gtk_label_set_text (GTK_LABEL (c->value), text);
}

static void
show_value (Control *c, unsigned int raw, gboolean initial)
{
  int left, right;
  char text[64];
  c->syncing = TRUE;
  if (c->left)
    {
      unsigned mask = c->shift ? (1u << c->shift) - 1 : G_MAXUINT;
      left = raw & mask;
      right = c->right ? (raw >> c->shift) & mask : left;
      if (c->ext->type == MIXT_3D)
        {
          left = raw & 255;
          right = raw >> 16;
          c->distance = raw & 0xff00;
        }
      gtk_range_set_value (GTK_RANGE (c->left), left);
      if (c->right)
        {
          gtk_range_set_value (GTK_RANGE (c->right), right);
          if (c->link && (initial || left != right))
            gtk_check_button_set_active (GTK_CHECK_BUTTON (c->link), left == right);
        }
      level (c, left, right);
    }
  else if (GTK_IS_CHECK_BUTTON (c->widget))
    gtk_check_button_set_active (GTK_CHECK_BUTTON (c->widget), raw & 1);
  else if (GTK_IS_DROP_DOWN (c->widget))
    {
      guint i = 0;
      while (i < (guint) c->nchoices && (unsigned) c->choices[i] != raw)
        i++;
      gtk_drop_down_set_selected (GTK_DROP_DOWN (c->widget),
                                  i < (guint) c->nchoices ? i : GTK_INVALID_LIST_POSITION);
    }
  else if (GTK_IS_LABEL (c->widget))
    {
      if (c->ext->flags & MIXF_HZ)
        g_snprintf (text, sizeof text, "%g kHz", raw / 1000.);
      else if (c->ext->flags & MIXF_OKFAIL)
        g_strlcpy (text, raw ? "OK" : "Failed", sizeof text);
      else if (c->ext->type == MIXT_HEXVALUE)
        g_snprintf (text, sizeof text, "0x%x", raw);
      else
        g_snprintf (text, sizeof text, "%d", (int) raw);
      gtk_label_set_text (GTK_LABEL (c->widget), text);
    }
  c->syncing = FALSE;
}

static void
edit (GtkWidget *sender, Control *c)
{
  int raw;
  if (c->syncing) return;
  if (c->left)
    {
      unsigned l = gtk_range_get_value (GTK_RANGE (c->left));
      unsigned r = c->right ? gtk_range_get_value (GTK_RANGE (c->right)) : l;
      if (c->link && gtk_check_button_get_active (GTK_CHECK_BUTTON (c->link)))
        {
          if (sender == c->link && l == r) return;
          l = r = sender == c->link ? MAX (l, r) : sender == c->right ? r : l;
        }
      else if (sender == c->link)
        return;
      if (c->ext->type == MIXT_3D)
        raw = l | c->distance | (r << 16);
      else
        raw = c->shift ? l | (r << c->shift) : l;
    }
  else if (GTK_IS_DROP_DOWN (sender))
    {
      guint index = gtk_drop_down_get_selected (GTK_DROP_DOWN (sender));
      if (index >= (guint) c->nchoices) return;
      raw = c->choices[index];
    }
  else
    raw = gtk_check_button_get_active (GTK_CHECK_BUTTON (sender));
  if (transfer (c, TRUE, &raw))
    {
      show_value (c, raw, FALSE);
      report ("");
    }
}

static void
choose (GtkWidget *sender, GParamSpec *pspec, Control *c)
{
  edit (sender, c);
}

static GtkWidget *
scale (Control *c, const char *channel, int maximum)
{
  int low = MIN (c->ext->minvalue, maximum);
  int high = MAX (c->ext->minvalue, maximum);
  GtkWidget *w = gtk_scale_new_with_range (GTK_ORIENTATION_VERTICAL, low, high, 1);
  gtk_range_set_inverted (GTK_RANGE (w), maximum > c->ext->minvalue);
  gtk_widget_set_size_request (w, -1, 132);
  gtk_widget_set_vexpand (w, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (w),
                                  GTK_ACCESSIBLE_PROPERTY_LABEL, channel, -1);
  g_signal_connect (w, "value-changed", G_CALLBACK (edit), c);
  return w;
}

static void
fader (Control *c, GtkWidget *strip, GtkSizeGroup *footer)
{
  oss_mixext *e = c->ext;
  GtkWidget *pair = box (GTK_ORIENTATION_HORIZONTAL, 2);
  gboolean spatial = e->type == MIXT_3D;
  gboolean stereo = e->type == MIXT_STEREOSLIDER || e->type == MIXT_STEREOSLIDER16;
  c->shift = e->type == MIXT_SLIDER ? 0 :
    (e->type == MIXT_STEREOSLIDER16 || e->type == MIXT_MONOSLIDER16) ? 16 : 8;
  gtk_widget_set_halign (pair, GTK_ALIGN_CENTER);
  append (strip, pair);
  c->left = scale (c, spatial ? "Volume" : stereo ? "Left" : e->extname,
                   spatial ? 100 : e->maxvalue);
  append (pair, c->left);
  c->value = label ("");
  gtk_widget_set_size_request (c->value, 74, -1);
  gtk_widget_add_css_class (c->value, "dim-label");
  append (strip, c->value);
  if (stereo || spatial)
    {
      c->right = scale (c, spatial ? "Angle" : "Right", spatial ? 360 : e->maxvalue);
      append (pair, c->right);
    }
  GtkWidget *bottom = box (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_size_group_add_widget (footer, bottom);
  gtk_widget_set_halign (bottom, GTK_ALIGN_CENTER);
  append (strip, bottom);
  if (stereo)
    {
      c->link = gtk_check_button_new_with_label ("Link");
      gtk_widget_set_tooltip_text (c->link, "Adjust left and right together");
      g_signal_connect (c->link, "toggled", G_CALLBACK (edit), c);
      append (bottom, c->link);
    }
  if (sscanf (e->id, "@pcm%d", &c->engine) != 1)
    sscanf (e->id, "@dsp%d", &c->engine);
}

static GtkWidget *
dropdown (Control *c)
{
  oss_mixext *e = c->ext;
  oss_mixer_enuminfo names = { .dev = e->dev, .ctrl = e->ctrl };
  GtkStringList *strings = gtk_string_list_new (NULL);
  GtkWidget *w;
  int i;
  if (ioctl (mixer_fd, SNDCTL_MIX_ENUMINFO, &names) < 0)
    names.nvalues = 0;
  names.strings[sizeof names.strings - 1] = 0;
  for (i = 0; i < MIN (e->maxvalue, OSS_ENUM_MAXVALUE); i++)
    if (e->enum_present[i / 8] & (1 << (i % 8)))
      {
        char number[16];
        int offset = names.strindex[i];
        g_snprintf (number, sizeof number, "%d", i);
        gtk_string_list_append (strings, i < names.nvalues && offset >= 0 &&
          offset < (int) sizeof names.strings ? names.strings + offset : number);
        c->choices[c->nchoices++] = i;
      }
  w = gtk_drop_down_new (G_LIST_MODEL (strings), NULL);
  g_signal_connect (w, "notify::selected", G_CALLBACK (choose), c);
  return w;
}

static int width_adjust;

static void
meters (Control *c, GtkWidget *pair)
{
  int channels = c->ext->type == MIXT_STEREOPEAK || c->ext->type == MIXT_STEREOVU ? 2 : 1;
  for (int i = 0; i < channels; i++)
    {
      GtkWidget *bar = gtk_level_bar_new_for_interval (0, 1);
      gtk_orientable_set_orientation (GTK_ORIENTABLE (bar), GTK_ORIENTATION_VERTICAL);
      gtk_level_bar_set_inverted (GTK_LEVEL_BAR (bar), TRUE);
      gtk_widget_set_size_request (bar, 10 + width_adjust * 2, 120);
      gtk_widget_set_vexpand (bar, TRUE);
      gtk_level_bar_add_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_LOW, .65);
      gtk_level_bar_add_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_HIGH, .9);
      append (pair, bar);
      if (i) c->right = bar;
      else c->left = bar;
    }
  c->widget = pair;
}

static gboolean
is_meter (oss_mixext *e)
{
  return e->type == MIXT_MONOPEAK || e->type == MIXT_MONOVU ||
         e->type == MIXT_STEREOPEAK || e->type == MIXT_STEREOVU;
}

static void
update (Control *c, gboolean initial)
{
  int raw = 0;
  if (!transfer (c, FALSE, &raw))
    {
      if (!is_meter (c->ext)) gtk_widget_set_sensitive (c->widget, FALSE);
      return;
    }
  if (is_meter (c->ext))
    {
      for (int i = 0; i < (c->right ? 2 : 1); i++)
        {
          int v = (raw >> (8 * i)) & 255;
          c->peak[i] = MAX (v, c->peak[i] - 6);
          gtk_level_bar_set_value (GTK_LEVEL_BAR (i ? c->right : c->left),
              MIN (1., (double) c->peak[i] / MAX (1, c->ext->maxvalue)));
        }
      return;
    }
  show_value (c, raw, initial);
  gtk_widget_set_sensitive (c->widget, GTK_IS_LABEL (c->widget) ||
      (!read_only && (c->ext->flags & MIXF_WRITEABLE) && !(c->ext->flags & MIXF_DISABLED)));
}

static void
update_channel (Control *c)
{
  oss_audioinfo info = { .dev = c->engine };
  char name[3 * OSS_LABEL_SIZE + 32]; /* U+FFFD uses three bytes. */
  if (ioctl (global_fd, SNDCTL_ENGINEINFO, &info) == -1) return;
  if (*info.label)
    {
      /* The kernel can truncate a process name inside a UTF-8 character. */
      info.label[sizeof info.label - 1] = 0;
      g_autofree char *valid = g_utf8_make_valid (info.label, -1);
      g_snprintf (name, sizeof name, "PCM %d · %s", c->engine, valid);
    }
  else
    g_snprintf (name, sizeof name, "PCM %d", c->engine);
  if (strcmp (gtk_label_get_text (GTK_LABEL (c->title)), name))
    {
      gtk_label_set_text (GTK_LABEL (c->title), name);
      gtk_widget_set_tooltip_text (c->title, name);
    }
}

static GtkWidget *
panel (GtkFlowBox *row, const char *name, gboolean vertical)
{
  GtkWidget *group = box (GTK_ORIENTATION_VERTICAL, 10);
  GtkWidget *heading = label (name);
  GtkWidget *body = box (vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (heading, "heading");
  gtk_label_set_xalign (GTK_LABEL (heading), 0);
  append (group, heading);
  append (group, gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
  append (group, body);
  gtk_flow_box_insert (row, group, -1);
  return body;
}

static GtkWidget *
make_control (Control *c, const char *name, GtkSizeGroup *footer)
{
  oss_mixext *e = c->ext;
  GtkWidget *strip = box (GTK_ORIENTATION_VERTICAL, 6);
  c->engine = -1;
  c->title = label (name);
  gtk_widget_set_tooltip_text (strip, e->extname);
  gtk_widget_set_hexpand (strip, TRUE);
  gtk_label_set_xalign (GTK_LABEL (c->title), e->type == MIXT_ENUM ? 0 : .5);
  append (strip, c->title);
  switch (e->type)
    {
    case MIXT_MUTE:
    case MIXT_ONOFF:
      gtk_widget_set_visible (c->title, FALSE);
      c->widget = gtk_check_button_new_with_label (name);
      g_signal_connect (c->widget, "toggled", G_CALLBACK (edit), c);
      break;
    case MIXT_ENUM:
      c->widget = dropdown (c);
      break;
    case MIXT_STEREOSLIDER:
    case MIXT_MONOSLIDER:
    case MIXT_STEREOSLIDER16:
    case MIXT_MONOSLIDER16:
    case MIXT_SLIDER:
    case MIXT_3D:
      if (e->type == MIXT_3D || e->maxvalue != e->minvalue)
        {
          fader (c, strip, footer);
          c->widget = strip;
          break;
        }
      G_GNUC_FALLTHROUGH;
    case MIXT_VALUE:
    case MIXT_HEXVALUE:
      c->widget = label ("");
      break;
    default:
      if (is_meter (e))
        meters (c, box (GTK_ORIENTATION_HORIZONTAL, 3));
      else
        {
          append (strip, label ("Unsupported control"));
          return strip;
        }
    }
  if (c->widget != strip) append (strip, c->widget);
  if (c->engine >= 0) update_channel (c);
  update (c, TRUE);
  return strip;
}

static GtkWidget *
page (int n)
{
  const char *titles[] = { "Playback", "Recording", "Routing", "Virtual mixer",
                            "Application channels", "Advanced" };
  g_autoptr(GtkSizeGroup) footer = gtk_size_group_new (GTK_SIZE_GROUP_VERTICAL);
  GtkWidget *content = box (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *sections[N_SECTIONS] = { NULL };
  GtkWidget *rows[2], **groups = g_new0 (GtkWidget *, n);
  gboolean grouped = use_sections (records, n), visible = !hide_legacy;
  GtkWidget *inputs[3] = { NULL };
  controls = g_new0 (Control, n);
  gtk_widget_set_margin_top (content, 8);
  gtk_widget_set_margin_bottom (content, 8);
  gtk_widget_set_margin_start (content, 12);
  gtk_widget_set_margin_end (content, 12);
  for (int i = 0; i < 2; i++)
    {
      rows[i] = gtk_flow_box_new ();
      gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (rows[i]), GTK_SELECTION_NONE);
      gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (rows[i]), 1);
      gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (rows[i]), grouped ? 3 : 8);
      gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (rows[i]), 10);
      gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (rows[i]), 14);
      append (content, rows[i]);
    }
  for (int i = 0; i < n; i++)
    {
      Control *c = &controls[i];
      oss_mixext *e = c->ext = &records[i];
      GtkWidget *parent, *w;
      enum section_id id = PLAYBACK;
      const char *name;
      if (e->type == MIXT_MARKER) visible = TRUE;
      if (!visible || e->type == MIXT_MARKER || e->type == MIXT_DEVROOT ||
          e->type == MIXT_GROUP) continue;
      if (grouped && is_meter (e) && i && controls[i-1].left)
        {
          meters (c, gtk_widget_get_parent (controls[i-1].left));
          continue;
        }
      if (grouped)
        {
          name = control_title (e, &id);
          if (!sections[id])
            sections[id] = box (id == ROUTING || id == ADVANCED ?
              GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 4);
          parent = sections[id];
        }
      else
        {
          int group = e->parent > 0 && e->parent < i ? e->parent : 0;
          name = *e->extname ? e->extname : channel_name (e->id);
          if (!groups[group])
            groups[group] = panel (GTK_FLOW_BOX (rows[0]),
              group ? channel_name (records[group].id) : "Mixer", TRUE);
          parent = groups[group];
        }
      w = make_control (c, name, footer);
      append (parent, w);
      if (grouped && g_str_has_prefix (e->extname, "record.rec") &&
          e->extname[10] >= '1' && e->extname[10] <= '3')
        inputs[e->extname[10] - '1'] = w;
    }
  for (int i = 2; i >= 0; i--)
    if (inputs[i]) gtk_box_reorder_child_after (GTK_BOX (sections[RECORDING]), inputs[i], NULL);
  for (int i = 0; i < N_SECTIONS; i++)
    if (sections[i])
      append (panel (GTK_FLOW_BOX (rows[i / 3]), titles[i], FALSE), sections[i]);
  for (int i = 0; i < 2; i++)
    if (!gtk_widget_get_first_child (rows[i])) gtk_widget_set_visible (rows[i], FALSE);
  g_free (groups);
  return content;
}

static void
clear_page (void)
{
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), NULL);
  g_clear_pointer (&controls, g_free);
  g_clear_pointer (&records, g_free);
  if (mixer_fd >= 0) close (mixer_fd);
  mixer_fd = -1;
}

static void
select_device (GtkDropDown *list, GParamSpec *pspec, gpointer data)
{
  guint index = gtk_drop_down_get_selected (list);
  if (index >= devices->len) return;
  clear_page ();
  current = g_array_index (devices, oss_mixerinfo, index);
  report ("");
  mixer_fd = open (current.devnode, read_only ? O_RDONLY : O_RDWR);
  if (mixer_fd < 0)
    {
      report (g_strerror (errno));
      return;
    }
  records = g_new0 (oss_mixext, current.nrext);
  for (int i = 0; i < current.nrext; i++)
    {
      records[i].dev = current.dev;
      records[i].ctrl = i;
      if (ioctl (mixer_fd, SNDCTL_MIX_EXTINFO, &records[i]) < 0)
        {
          report (g_strerror (errno));
          clear_page ();
          return;
        }
    }
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), page (current.nrext));
}

static void
discover (void)
{
  g_autoptr(GArray) next = g_array_new (FALSE, FALSE, sizeof (oss_mixerinfo));
  g_autoptr(GtkStringList) names = gtk_string_list_new (NULL);
  int count = 0, selected = -1, priority = G_MININT;
  gboolean changed = reload;
  if (ioctl (global_fd, SNDCTL_MIX_NRMIX, &count) < 0)
    {
      report (g_strerror (errno));
      return;
    }
  for (int i = 0; i < count; i++)
    {
      oss_mixerinfo info = { .dev = i };
      if (requested >= 0 && i != requested) continue;
      if (ioctl (global_fd, SNDCTL_MIXERINFO, &info) < 0 ||
          !info.enabled || info.nrext < 1) continue;
      if (next->len >= devices->len)
        changed = TRUE;
      else
        {
          oss_mixerinfo *old = &g_array_index (devices, oss_mixerinfo, next->len);
          if (info.dev != old->dev || info.nrext != old->nrext ||
              strcmp (info.devnode, old->devnode) ||
              strcmp (info.handle, old->handle) || strcmp (info.name, old->name))
            changed = TRUE;
        }
      if (current.dev == i && !strcmp (current.handle, info.handle))
        {
          priority = G_MAXINT;
          selected = next->len;
        }
      else if (info.priority > priority)
        {
          priority = info.priority;
          selected = next->len;
        }
      char *name = g_strdup_printf ("%d · %s", i, info.name);
      gtk_string_list_append (names, name);
      g_free (name);
      g_array_append_val (next, info);
    }
  if (!changed && next->len == devices->len && controls) return;

  reload = FALSE;
  g_array_unref (devices);
  devices = g_steal_pointer (&next);
  g_signal_handlers_block_by_func (selector, select_device, NULL);
  gtk_drop_down_set_model (GTK_DROP_DOWN (selector), G_LIST_MODEL (names));
  gtk_drop_down_set_selected (GTK_DROP_DOWN (selector), selected);
  g_signal_handlers_unblock_by_func (selector, select_device, NULL);
  if (selected >= 0)
    select_device (GTK_DROP_DOWN (selector), NULL, NULL);
  else
    {
      clear_page ();
      report ("No available OSS mixer");
    }
}

static gboolean
poll_mixer (gpointer data)
{
  static unsigned tick;
  oss_mixerinfo info = { .dev = current.dev };
  tick++;
  if (reload || tick % 40 == 0) discover ();
  if (!controls || !gtk_widget_get_mapped (scroll)) return G_SOURCE_CONTINUE;
  if (tick % 4 == 0)
    {
      info.dev = current.dev;
      if (ioctl (global_fd, SNDCTL_MIXERINFO, &info) < 0 || !info.enabled ||
          info.nrext != current.nrext || strcmp (info.handle, current.handle))
        {
          reload = TRUE;
          return G_SOURCE_CONTINUE;
        }
      refresh |= current.modify_counter != info.modify_counter;
      current.modify_counter = info.modify_counter;
    }
  for (int i = 0; i < current.nrext && !reload; i++)
    {
      Control *c = &controls[i];
      if (!c->widget) continue;
      if (tick % 10 == 0 && c->title && c->engine >= 0) update_channel (c);
      if (is_meter (c->ext) || refresh || (tick % 20 == 0 && (c->ext->flags & MIXF_POLL)))
        update (c, FALSE);
    }
  refresh = FALSE;
  return G_SOURCE_CONTINUE;
}

static int width = 1180, height = 710;
static gboolean background;
static guint timer;

static void
activate (GtkApplication *app, gpointer data)
{
  GtkWidget *header = gtk_header_bar_new ();
  GtkWidget *body = box (GTK_ORIENTATION_VERTICAL, 6);
  window = gtk_application_window_new (app);
  gtk_window_set_title (GTK_WINDOW (window), "OSS Mixer");
  gtk_window_set_default_size (GTK_WINDOW (window), width, height);
  gtk_window_set_titlebar (GTK_WINDOW (window), header);
  selector = gtk_drop_down_new (NULL, NULL);
  gtk_header_bar_set_title_widget (GTK_HEADER_BAR (header), selector);
  g_signal_connect (selector, "notify::selected", G_CALLBACK (select_device), NULL);
  status = gtk_label_new ("");
  gtk_widget_add_css_class (status, "error");
  append (body, status);
  scroll = gtk_scrolled_window_new ();
  gtk_widget_set_vexpand (scroll, TRUE);
  append (body, scroll);
  gtk_window_set_child (GTK_WINDOW (window), body);
  devices = g_array_new (FALSE, FALSE, sizeof (oss_mixerinfo));
  current.dev = -1;
  discover ();
  timer = g_timeout_add (50, poll_mixer, NULL);
  gtk_window_present (GTK_WINDOW (window));
  if (background) gtk_window_minimize (GTK_WINDOW (window));
}

static void
shutdown_mixer (GtkApplication *app, GtkWindow *removed, gpointer data)
{
  if (timer) g_source_remove (timer);
  clear_page ();
  g_array_unref (devices);
}

int
main (int argc, char **argv)
{
  const char *path = g_getenv ("OSS_MIXERDEV");
  int opt;
  while ((opt = getopt (argc, argv, "Sbd:g:hn:w:xcr")) != -1)
    switch (opt)
      {
      case 'c': classic_layout = TRUE; break;
      case 'x': hide_legacy = TRUE; break;
      case 'r': read_only = TRUE; break;
      case 'b': background = TRUE; break;
      case 'S': break; /* No legacy tray icon in GTK4. */
      case 'w': width_adjust = CLAMP (atoi (optarg), 1, 4); break;
      case 'n': width_adjust = -CLAMP (atoi (optarg), 1, 2); break;
      case 'g':
        if (sscanf (optarg, "%d:%d", &width, &height) != 2 || width < 1 || height < 1)
          return 2;
        break;
      case 'd':
        if (sscanf (optarg, "%d", &requested) != 1 || requested < 0) return 2;
        break;
      default:
        g_print ("Usage: ossxmix [-bcxhrS] [-d mixer] [-g width:height] [-n size] [-w size]\n"
                 "GTK4 mixer. -r read only, -c driver groups, -x hide legacy controls\n");
        return opt == 'h' ? 0 : 2;
      }
  if (optind < argc) return 2;
  if (!path) path = "/dev/mixer";
  global_fd = open (path, O_RDONLY);
  if (global_fd < 0)
    {
      perror (path);
      return 1;
    }
  g_autoptr(GtkApplication) app = gtk_application_new ("org.opensound.ossxmix",
                                                        G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (activate), NULL);
  g_signal_connect (app, "window-removed", G_CALLBACK (shutdown_mixer), NULL);
  int result = g_application_run (G_APPLICATION (app), 1, argv);
  close (global_fd);
  return result;
}
#endif /* OSS_GTK4 */
