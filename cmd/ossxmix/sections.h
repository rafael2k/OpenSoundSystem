/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared mixer classification for ossxmix and ossxmix4. */
enum section_id
{
  PLAYBACK, RECORDING, ROUTING, MASTER, STREAMS, ADVANCED, N_SECTIONS
};

static int classic_layout;

static const char *
channel_name (const char *id)
{
  const char *separator = strchr (id, '_');
  return separator ? separator + 1 : id + (*id == '@');
}

/* Match the full path. In particular, "mute" and "vol" alone do not
 * identify a control. Leave unfamiliar mixer trees in their native layout. */
static const char *
control_title (oss_mixext *rec, enum section_id *section)
{
  static const struct
  {
    const char *path, *title;
    enum section_id section;
  } names[] = {
    {"front", "Front", PLAYBACK},
    {"rear", "Rear", PLAYBACK},
    {"jack.black", "Black jack", PLAYBACK},
    {"headph.vol", "Headphones", PLAYBACK},
    {"headph.mute", "Mute headphones", ROUTING},
    {"rec.vol", "Microphone", RECORDING},
    {"rec.mute", "Mute microphone", ROUTING},
    {"mic", "Mic level", RECORDING},
    {"mic.rec", "Record from mic", ROUTING},
    {"mic-src-vol", "Mic gain", RECORDING},
    {"mic-src-mute", "Mute mic", ROUTING},
    {"loopback-mute", "Mute loopback", ROUTING},
    {"jack.int-mic", "Internal mic", RECORDING},
    {"record.rec1-sel", "Input 1", RECORDING},
    {"record.rec2-sel", "Input 2", RECORDING},
    {"record.rec3-sel", "Input 3", RECORDING},
    {"jack.int-speaker.mode", "Speaker output", ROUTING},
    {"jack.int-speaker.mute", "Mute speaker", ROUTING},
    {"jack.black.mode", "Black jack output", ROUTING},
    {"jack.black.mute", "Mute black jack", ROUTING},
    {"enable", "Enable virtual mixer", ADVANCED},
    {"rate", "Sample rate", ADVANCED},
    {"src", "Resampling", ADVANCED},
    {"channels", "Channels", ADVANCED},
    {"outvol", "Output", MASTER},
    {"invol", "Input", MASTER},
    {"outvu", "Output meter", MASTER},
    {"invu", "Input meter", MASTER}
  };
  const char *path = rec->extname;
  gboolean vmix = g_str_has_prefix (path, "vmix");
  unsigned i;

  if (vmix)
    {
      path += 4;
      if (!g_ascii_isdigit (*path))
        return NULL;
      path += strspn (path, "0123456789");
      if (*path == '-')
        path++;
      else if ((g_str_has_prefix (path, ".pcm") && g_ascii_isdigit (path[4]) &&
                path[4 + strspn (path + 4, "0123456789")] == '\0') ||
               (!*path && (rec->type == MIXT_STEREOPEAK || rec->type == MIXT_STEREOVU)))
        {
          *section = STREAMS;
          return channel_name (rec->id);
        }
      else
        return NULL;
    }

  for (i = 0; i < G_N_ELEMENTS (names); i++)
    if ((names[i].section >= MASTER) == vmix && !strcmp (path, names[i].path))
      {
        *section = names[i].section;
        return names[i].title;
      }
  return NULL;
}

static gboolean
use_sections (oss_mixext *records, int n)
{
  int i;
  enum section_id section;
  gboolean has_fader = FALSE, after_fader = FALSE;

  if (classic_layout)
    return FALSE;
  for (i = 0; i < n; i++)
    {
      oss_mixext *rec = &records[i];
      gboolean meter_allowed = after_fader;
      after_fader = FALSE;
      switch (rec->type)
        {
        case MIXT_DEVROOT:
        case MIXT_MARKER:
        case MIXT_GROUP:
          continue;
        case MIXT_MONOSLIDER:
        case MIXT_MONOSLIDER16:
        case MIXT_STEREOSLIDER:
        case MIXT_STEREOSLIDER16:
        case MIXT_SLIDER:
          has_fader = TRUE;
          after_fader = (rec->flags & MIXF_PCMVOL) != 0;
          break;
        case MIXT_STEREOPEAK:
        case MIXT_STEREOVU:
          /* VMIX emits a stereo meter immediately after its fader. */
          if (!meter_allowed || records[i-1].parent != rec->parent)
            return FALSE;
          break;
        case MIXT_VALUE:
        case MIXT_ONOFF:
#ifdef MIXT_MUTE
        case MIXT_MUTE:
#endif
        case MIXT_ENUM:
          break;
        default:
          return FALSE;
        }
      if (!control_title (rec, &section))
        return FALSE;
    }
  return has_fader;
}
