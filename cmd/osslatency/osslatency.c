/* Probe OSS PCM buffering on a private stream. GPL-2.0-only. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <soundcard.h>

static void
usage (void)
{
  fprintf (stderr, "Usage: osslatency -d device [-i] [-x] [-r Hz] [-c 1|2] "
           "[-t usec | -p profile | -b] [-a] [-P] [-s seconds]\n"
           "  -i capture (discard), default playback (silence)\n"
           "  -x request exclusive access, bypassing vmix\n"
           "  -t target ring duration, 0 for automatic\n"
           "  -a adaptive playback limit\n"
           "  -P report timestamped engine positions (requires -s)\n"
           "  -p reuse the matching result from a saved sweep\n"
           "  -s run timed I/O, default negotiation only\n"
           "  -b compare 40, 20, 12 and 8 ms targets (requires -s)\n");
  exit (2);
}

static int
number (const char *s, int min, int max)
{
  char *end;
  long n = strtol (s, &end, 10);
  if (end == s || *end || n < min || n > max)
    usage ();
  return (int) n;
}

static void
fail (const char *what)
{
  perror (what);
  exit (1);
}

static long long
now (clockid_t clock)
{
  struct timespec ts;
  if (clock_gettime (clock, &ts) < 0)
    fail ("clock_gettime");
  return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

struct options
{
  const char *device, *profile;
  int capture, exclusive, rate, channels, target, adaptive, seconds, positions;
  char key[256];
};

/* A sweep report is also a profile. Match the engine, stream and constraints
 * before using a result. The driver still negotiates every new open. */
static int
profile_target (const struct options *o)
{
  FILE *fp = fopen (o->profile, "r");
  char line[512];
  if (!fp)
    fail (o->profile);
  while (fgets (line, sizeof line, fp))
    if (!strncmp (line, o->key, strlen (o->key)))
      {
        char *value = line + strlen (o->key);
        value[strcspn (value, "\r\n")] = 0;
        fclose (fp);
        return number (value, 1, 2000000);
      }
  fprintf (stderr, "No matching sweep result in %s\n", o->profile);
  exit (1);
}

static void
transfer (int fd, int capture, unsigned char *block, size_t bytes)
{
  ssize_t n;
  do
    n = capture ? read (fd, block, bytes) : write (fd, block, bytes);
  while (n < 0 && errno == EINTR);
  if (n < 0)
    fail (capture ? "read" : "write");
  if ((size_t) n != bytes)
    {
      fprintf (stderr, "Short transfer (%ld of %lu bytes)\n",
               (long) n, (unsigned long) bytes);
      exit (1);
    }
}

static void
get_position (int fd, int direction, oss_position_t *p)
{
  memset (p, 0, sizeof (*p));
  p->direction = direction;
  if (ioctl (fd, SNDCTL_DSP_GETPOSITION, p) < 0)
    fail ("GETPOSITION (requires a supporting OSS driver)");
}

static void
report_positions (const oss_position_t *first, const oss_position_t *last)
{
  const char *source = "unknown";
  switch (first->source)
    {
    case OSS_POSITION_HDA_LPIB: source = "hda-lpib"; break;
    case OSS_POSITION_USB_PACKET: source = "usb-packet"; break;
    case OSS_POSITION_VMIX: source = "vmix"; break;
    }
  printf ("position_source=%s engine_hz=%d\n", source, first->rate);
  for (int i = 0; i < 2; i++)
    {
      const oss_position_t *p = i ? last : first;
      printf ("position=%s valid=%d generation=%u frames=%llu "
              "monotonic_ns=%llu span_ns=%llu\n", i ? "end" : "start",
              !!(p->flags & OSS_POSITION_VALID), p->generation, p->frames,
              p->monotonic_ns, p->span_ns);
    }
  if ((first->flags & last->flags & OSS_POSITION_VALID) &&
      first->generation == last->generation && first->source == last->source &&
      first->rate == last->rate && last->frames > first->frames &&
      last->monotonic_ns > first->monotonic_ns)
    printf ("observed_engine_hz=%.3f\n", (last->frames - first->frames) * 1e9 /
            (last->monotonic_ns - first->monotonic_ns));
  else
    puts ("observed_engine_hz=unavailable");
}

/* Return the mean queue in microseconds, or -1 on xruns or timing drift. */
static int
measure (int fd, const struct options *o, oss_latency_t *l)
{
  int frames = (int) (((long long) l->fragment_frames * o->rate +
                       l->rate / 2) / l->rate);
  int bytes = frames * 2 * o->channels;
  unsigned char *block = calloc (1, bytes);
  audio_errinfo errors;
  oss_position_t first, last;
  long long start, cpu, elapsed, wait, max_wait = 0, sum = 0;
  int count = 0, peak = 0, xruns;
  double fps;

  if (frames < 1 || !block)
    fail ("allocate transfer buffer");
  alarm (o->seconds + 15);
  if (o->positions)
    get_position (fd, l->direction, &first); /* Arm USB timing before warmup. */
  start = now (CLOCK_MONOTONIC);
  do
    transfer (fd, o->capture, block, bytes);
  while (now (CLOCK_MONOTONIC) - start < 1000000000LL);
  if (ioctl (fd, SNDCTL_DSP_GETERROR, &errors) < 0)
    fail ("GETERROR");

  if (o->positions)
    get_position (fd, l->direction, &first);
  cpu = now (CLOCK_PROCESS_CPUTIME_ID);
  start = now (CLOCK_MONOTONIC);
  do
    {
      wait = now (CLOCK_MONOTONIC);
      transfer (fd, o->capture, block, bytes);
      wait = now (CLOCK_MONOTONIC) - wait;
      if (wait > max_wait)
        max_wait = wait;
      if (ioctl (fd, SNDCTL_DSP_GETLATENCY, l) < 0)
        fail ("GETLATENCY");
      count++;
      sum += l->queued_us;
      if (l->queued_us > peak)
        peak = l->queued_us;
      elapsed = now (CLOCK_MONOTONIC) - start;
    }
  while (elapsed < o->seconds * 1000000000LL);
  cpu = now (CLOCK_PROCESS_CPUTIME_ID) - cpu;
  if (o->positions)
    get_position (fd, l->direction, &last);
  if (ioctl (fd, SNDCTL_DSP_GETERROR, &errors) < 0)
    fail ("GETERROR");
  alarm (0);
  free (block);
  if (o->positions)
    report_positions (&first, &last);
  xruns = o->capture ? errors.rec_overruns : errors.play_underruns;
  fps = (double) count * frames * 1e9 / elapsed;
  printf ("mean_us=%lld peak_us=%d limit_us=%d max_wait_us=%lld "
          "xruns=%d frames_s=%.1f cpu_pct=%.3f\n", sum / count, peak,
          l->queue_limit_us, max_wait / 1000, xruns, fps, cpu * 100.0 / elapsed);
  if (xruns || fps < o->rate * 0.98 || fps > o->rate * 1.02)
    return -1;
  return (int) (sum / count);
}

static int
trial (struct options *o)
{
  char key[sizeof o->key];
  int mode = o->capture ? O_RDONLY : O_WRONLY;
  int fd = open (o->device, mode | (o->exclusive ? O_EXCL : 0));
  int fmt = AFMT_S16_NE, channels = o->channels, rate = o->rate, score = 0;
  oss_latency_t l = { 0 };
  oss_audioinfo ai = { 0 };
  if (fd < 0)
    fail (o->device);
  if (ioctl (fd, SNDCTL_DSP_SETFMT, &fmt) < 0 ||
      ioctl (fd, SNDCTL_DSP_CHANNELS, &channels) < 0 ||
      ioctl (fd, SNDCTL_DSP_SPEED, &rate) < 0)
    fail ("PCM format");
  if (fmt != AFMT_S16_NE || channels != o->channels || rate != o->rate)
    {
      fprintf (stderr, "Requested S16 format, rate or channels unavailable\n");
      exit (1);
    }
  l.direction = o->capture ? PCM_ENABLE_INPUT : PCM_ENABLE_OUTPUT;
  if (ioctl (fd, SNDCTL_DSP_GETLATENCY, &l) < 0)
    fail ("GETLATENCY (requires a supporting OSS driver)");
  ai.dev = -1;
  if (ioctl (fd, SNDCTL_ENGINEINFO, &ai) < 0)
    fail ("ENGINEINFO");
  snprintf (key, sizeof key, "profile_v1 %.*s %d %d %d %d %d %d %d %d %d %d target_us=",
            (int) sizeof ai.handle, ai.handle, l.direction, rate, channels,
            AFMT_S16_NE, o->adaptive, l.engine, l.rate, l.min_frames,
            l.max_frames, l.step_frames);
  if (o->key[0] && strcmp (key, o->key))
    {
      fprintf (stderr, "Audio engine changed during sweep\n");
      exit (1);
    }
  strcpy (o->key, key);
  if (o->profile)
    o->target = profile_target (o);
  l.requested_us = o->target;
  l.flags = o->adaptive ? OSS_LATENCY_ADAPTIVE : 0;
  if (ioctl (fd, SNDCTL_DSP_SETLATENCY, &l) < 0)
    fail ("SETLATENCY (requires a supporting OSS driver)");
  printf ("handle=%.*s ", (int) sizeof ai.handle, ai.handle);
  printf ("device=%s direction=%s rate=%d channels=%d format=S16_NE "
          "engine=%s engine_hz=%d min_frames=%d max_frames=%d step_frames=%d\n",
          o->device, o->capture ? "capture" : "playback", rate, channels,
          l.engine == OSS_LATENCY_VMIX ? "vmix" :
          l.engine == OSS_LATENCY_USB ? "USB" : "HDA", l.rate,
          l.min_frames, l.max_frames, l.step_frames);
  printf ("requested_us=%d negotiated_us=%d fragment_us=%d fragments=%d "
          "fragment_frames=%d fragment_bytes=%d adaptive=%d\n",
          o->target, l.negotiated_us, l.fragment_us, l.fragments,
          l.fragment_frames, l.fragment_bytes, o->adaptive);
  fflush (stdout);
  if (o->seconds)
    score = measure (fd, o, &l);
  if (close (fd) < 0)
    fail ("close");
  return score;
}

int
main (int argc, char **argv)
{
  struct options o = { .rate = 48000, .channels = 2 };
  int ch, sweep = 0, best = -1, target = 0;
  unsigned int i;
  static const int targets[] = {40000, 20000, 12000, 8000};

  while ((ch = getopt (argc, argv, "d:ixr:c:t:as:bp:P")) != -1)
    switch (ch)
      {
      case 'd': o.device = optarg; break;
      case 'i': o.capture = 1; break;
      case 'x': o.exclusive = 1; break;
      case 'r': o.rate = number (optarg, 1000, 768000); break;
      case 'c': o.channels = number (optarg, 1, 2); break;
      case 't': o.target = number (optarg, 0, 2000000); break;
      case 'a': o.adaptive = 1; break;
      case 's': o.seconds = number (optarg, 1, 600); break;
      case 'b': sweep = 1; break;
      case 'p': o.profile = optarg; break;
      case 'P': o.positions = 1; break;
      default: usage ();
      }
  if (!o.device || optind != argc || (o.capture && o.adaptive) ||
      (o.positions && !o.seconds) ||
      (sweep && (!o.seconds || o.target)) || (o.profile && (sweep || o.target)))
    usage ();
  if (!sweep)
    return trial (&o) < 0;
  for (i = 0; i < sizeof targets / sizeof targets[0]; i++)
    {
      int score;
      o.target = targets[i];
      score = trial (&o);
      if (score >= 0 && (best < 0 || score < best))
        {
          best = score;
          target = o.target;
        }
    }
  if (best < 0)
    {
      fprintf (stderr, "No trial met the timing and xrun criteria\n");
      return 1;
    }
  printf ("lowest_mean_request_us=%d mean_us=%d\n", target, best);
  printf ("%s%d\n", o.key, target);
  return 0;
}
