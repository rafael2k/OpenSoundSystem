/*
 * Section layout for GTK 2 mixers with known control names.
 * Included by ossxmix.c. All control I/O stays in the normal widget handlers.
 * Released under GPL v2 only, like ossxmix.c.
 */
#include "sections.h"

typedef struct
{
  GtkWidget *section[N_SECTIONS];
  GtkWidget *inputs[3];
  GtkWidget *meters;
  GtkSizeGroup *footer;
} mixer_layout;

static GtkWidget *
section_box (mixer_layout *layout, enum section_id id)
{
  if (!layout->section[id])
    {
      GtkWidget *box = (id == ROUTING || id == ADVANCED)
                       ? gtk_vbox_new (FALSE, 6) : gtk_hbox_new (FALSE, 8);
      layout->section[id] = box;
    }
  return layout->section[id];
}

/* The viewport scrolls when necessary. Use the actual theme/font requisition
 * to stack wide rows before horizontal scrolling becomes necessary. */
static void
fit_row (GtkWidget *scroll, GtkAllocation *allocation, GtkWidget *row)
{
  int width = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "wide-width"));
  GtkOrientation orientation = allocation->width < width
                               ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;
  if (gtk_orientable_get_orientation (GTK_ORIENTABLE (row)) != orientation)
    gtk_orientable_set_orientation (GTK_ORIENTABLE (row), orientation);
}

static GtkWidget *
finish_layout (mixer_layout *layout)
{
  static const char *titles[] = {
    "Playback", "Recording", "Routing", "Virtual mixer", "Application channels", "Advanced"
  };
  GtkWidget *page = gtk_vbox_new (FALSE, 16);
  GtkSizeGroup *column[3];
  GtkWidget *row = NULL;
  int i;

  /* The HDA driver can enumerate recording inputs out of order. */
  for (i = 0; i < (int) G_N_ELEMENTS (layout->inputs); i++)
    if (layout->inputs[i])
      gtk_box_reorder_child (GTK_BOX (layout->section[RECORDING]), layout->inputs[i], -1);
  for (i = 0; i < 3; i++)
    column[i] = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
  gtk_container_set_border_width (GTK_CONTAINER (page), 12);
  for (i = 0; i < N_SECTIONS; i++)
    {
      GtkWidget *panel, *heading, *label;
      char *markup;
      if (i == MASTER)
        row = NULL;
      if (!layout->section[i])
        continue;
      if (!row)
        {
          row = gtk_hbox_new (FALSE, 20);
          gtk_box_pack_start (GTK_BOX (page), row, TRUE, TRUE, 0);
        }
      panel = gtk_vbox_new (FALSE, 8);
      gtk_size_group_add_widget (column[i % 3], panel);
      heading = gtk_hbox_new (FALSE, 8);
      label = gtk_label_new (NULL);
      markup = g_markup_printf_escaped ("<b>%s</b>", titles[i]);
      gtk_label_set_markup (GTK_LABEL (label), markup);
      g_free (markup);
      gtk_box_pack_start (GTK_BOX (heading), label, FALSE, FALSE, 0);
      gtk_box_pack_start (GTK_BOX (heading), gtk_hseparator_new (), TRUE, TRUE, 0);
      gtk_box_pack_start (GTK_BOX (panel), heading, FALSE, TRUE, 0);
      gtk_box_pack_start (GTK_BOX (panel), layout->section[i], TRUE, TRUE, 0);
      gtk_box_pack_start (GTK_BOX (row), panel, i != ROUTING && i != ADVANCED, TRUE, 0);
    }
  for (i = 0; i < 3; i++)
    g_object_unref (column[i]);
  if (layout->footer)
    g_object_unref (layout->footer);
  gtk_widget_show_all (page);
  {
    GList *rows = gtk_container_get_children (GTK_CONTAINER (page)), *l;
    for (l = rows; l; l = l->next)
      {
        GtkRequisition req;
        gtk_widget_size_request (l->data, &req);
        g_object_set_data (G_OBJECT (l->data), "wide-width", GINT_TO_POINTER (req.width + 32));
        g_signal_connect_object (scrolledwin, "size-allocate", G_CALLBACK (fit_row),
                                 l->data, 0);
      }
    g_list_free (rows);
  }
  return page;
}

static void
level_changed (GtkAdjustment *adjust, GtkWidget *label)
{
  oss_mixext *rec = g_object_get_data (G_OBJECT (label), "control");
  GtkAdjustment *left = g_object_get_data (G_OBJECT (label), "left");
  GtkAdjustment *right = g_object_get_data (G_OBJECT (label), "right");
  int l = rec->maxvalue - (int) left->value;
  int r = right ? rec->maxvalue - (int) right->value : l;
  char text[64];

  if (rec->flags & MIXF_CENTIBEL)
    g_snprintf (text, sizeof (text), l == r ? "%.1f dB" : "%.1f / %.1f dB",
                l / 10.0, r / 10.0);
  else if (rec->flags & MIXF_DECIBEL)
    g_snprintf (text, sizeof (text), l == r ? "%d dB" : "%d / %d dB", l, r);
  else if (!right && rec->maxvalue == 100)
    g_snprintf (text, sizeof (text), "%d%%", l);
  else if (!right)
    g_snprintf (text, sizeof (text), "%d / %d", l, rec->maxvalue);
  else
    g_snprintf (text, sizeof (text), l == r ? "%d" : "%d / %d", l, r);
  gtk_label_set_text (GTK_LABEL (label), text);
}

static void
add_fader (mixer_layout *layout, GtkWidget *parent, oss_mixext *rec,
           const char *title, GtkWidget *left, GtkWidget *right, GtkWidget *link)
{
  GtkWidget *frame = gtk_frame_new (title);
  GtkWidget *strip = gtk_vbox_new (FALSE, 4);
  GtkWidget *pair = gtk_hbox_new (FALSE, 2);
  GtkWidget *footer = gtk_alignment_new (0.5, 0.5, 0, 0);
  GtkWidget *center = gtk_alignment_new (0.5, 0.5, 0, 1);
  GtkWidget *label = gtk_label_new (NULL);
  GtkAdjustment *a = gtk_range_get_adjustment (GTK_RANGE (left));

  gtk_frame_set_shadow_type (GTK_FRAME (frame), GTK_SHADOW_NONE);
  gtk_label_set_width_chars (GTK_LABEL (label), 8);
  gtk_frame_set_label_align (GTK_FRAME (frame), 0.5, 0.5);
  gtk_widget_set_tooltip_text (frame, rec->extname);
  if (parent == layout->section[STREAMS])
    g_object_set_data (G_OBJECT (frame), "channel", GINT_TO_POINTER (1));
  manage_label (frame, rec);
  gtk_box_pack_start (GTK_BOX (parent), frame, TRUE, TRUE, 0);
  if (g_str_has_prefix (rec->extname, "record.rec") &&
      rec->extname[10] >= '1' && rec->extname[10] <= '3')
    layout->inputs[rec->extname[10] - '1'] = frame;
  gtk_container_add (GTK_CONTAINER (frame), strip);
  gtk_box_pack_start (GTK_BOX (strip), center, TRUE, TRUE, 0);
  gtk_container_add (GTK_CONTAINER (center), pair);
  gtk_widget_set_size_request (left, -1, 142);
  gtk_box_pack_start (GTK_BOX (pair), left, FALSE, TRUE, 0);
  layout->meters = pair;

  g_object_set_data (G_OBJECT (label), "control", rec);
  g_object_set_data (G_OBJECT (label), "left", a);
  g_signal_connect_object (a, "value-changed", G_CALLBACK (level_changed), label, 0);
  gtk_box_pack_start (GTK_BOX (strip), label, FALSE, FALSE, 0);
  if (!layout->footer)
    layout->footer = gtk_size_group_new (GTK_SIZE_GROUP_VERTICAL);
  gtk_size_group_add_widget (layout->footer, footer);
  gtk_box_pack_start (GTK_BOX (strip), footer, FALSE, FALSE, 0);
  if (right)
    {
      GtkAdjustment *b = gtk_range_get_adjustment (GTK_RANGE (right));
      gtk_widget_set_size_request (right, -1, 142);
      gtk_box_pack_start (GTK_BOX (pair), right, FALSE, TRUE, 0);
      g_object_set_data (G_OBJECT (label), "right", b);
      g_signal_connect_object (b, "value-changed", G_CALLBACK (level_changed), label, 0);
      gtk_button_set_label (GTK_BUTTON (link), "Link");
      gtk_widget_set_tooltip_text (link, "Adjust left and right together");
      gtk_container_add (GTK_CONTAINER (footer), link);
    }
  level_changed (a, label);
}
