/*
 * Opt-in PCM latency negotiation. Keep the legacy SETFRAGMENT/POLICY path
 * separate: those interfaces describe powers of two in application bytes.
 * Here every size is in whole engine frames and every ring has four periods.
 */
#define LATENCY_PERIODS 4

static int
latency_us (int frames, int rate)
{
  return ((oss_uint64_t) frames * 1000000 + rate / 2) / rate;
}

static int
latency_limits (adev_p adev, dmap_p dmap, oss_latency_t *l)
{
  extern int max_intrate;
  audio_format_info_p fmt = oss_find_format (adev->hw_parms.fmt);
  int frame, min, max, step = 1, rate = adev->hw_parms.rate;

  if (!fmt || !fmt->is_linear || fmt->bits < 8 || fmt->bits > 32 ||
      adev->hw_parms.channels < 1 || adev->hw_parms.channels > 64 ||
      rate < 1000 || rate > 768000 || dmap->buffsize <= 0 ||
      adev->min_fragments > LATENCY_PERIODS ||
      (adev->max_fragments > 0 && adev->max_fragments < LATENCY_PERIODS))
    return OSS_ENOTSUP;

  frame = (fmt->bits / 8) * adev->hw_parms.channels;
  min = (adev->min_block + frame - 1) / frame;
  max = dmap->buffsize / LATENCY_PERIODS / frame;
  if (adev->max_block > 0 && max > adev->max_block / frame)
    max = adev->max_block / frame;

  switch (adev->latency_engine)
    {
    case OSS_LATENCY_HDA:
      {
        /* One completion interrupt per descriptor. As in setup_fragments,
         * four descriptors must fit even when vmix left a small DMA ring.
         * Never relax the driver's minimum block or alignment. */
        int hz = adev->max_intrate;
        int preferred;
        while ((step * frame) % 128)
          step++;
        if (max_intrate > 0 && (hz <= 0 || max_intrate < hz))
          hz = max_intrate;
        if (hz > 0)
          {
            preferred = (rate - 1) / hz + 1;
            if (preferred > max - max % step)
              preferred = max - max % step;
            if (min < preferred)
              min = preferred;
          }
        break;
      }
    case OSS_LATENCY_USB:
      /* oss_usb already services 1 ms packets independently of the ring.
       * At fractional rates a packet can contain one extra frame. */
      if (rate % 1000 == 0)
        step = rate / 1000;
      if (min < (rate + 999) / 1000)
        min = (rate + 999) / 1000;
      break;
    case OSS_LATENCY_VMIX:
      step = l->direction == PCM_ENABLE_OUTPUT ?
        adev->latency_play_frames : adev->latency_rec_frames;
      if (step <= 0 || step > max)
        return OSS_ENOTSUP;
      break;
    default:
      return OSS_ENOTSUP;
    }
  if (min < step)
    min = step;
  min = ((min + step - 1) / step) * step;
  max -= max % step;
  if (min > max)
    return OSS_ENOTSUP;

  l->engine = adev->latency_engine;
  l->rate = rate;
  l->frame_bytes = frame;
  l->min_frames = min;
  l->max_frames = max;
  l->step_frames = step;
  return 0;
}

/* Called with the stream lock held, before the ring has been prepared. */
static void
latency_commit (dmap_p dmap, const oss_latency_t *l)
{
  int us = l->requested_us ? l->requested_us : 20000;
  int frames = ((oss_uint64_t) us * l->rate + 500000 * LATENCY_PERIODS)
               / (1000000 * LATENCY_PERIODS);

  frames = ((frames + l->step_frames / 2) / l->step_frames) * l->step_frames;
  if (frames < l->min_frames)
    frames = l->min_frames;
  if (frames > l->max_frames)
    frames = l->max_frames;

  dmap->latency_set = 1;
  dmap->latency_request = l->requested_us;
  dmap->latency_adaptive = l->flags & OSS_LATENCY_ADAPTIVE;
  dmap->fragment_size = frames * l->frame_bytes;
  dmap->nfrags = LATENCY_PERIODS;
  dmap->bytes_in_use = dmap->nfrags * dmap->fragment_size;
  dmap->low_water_rq = dmap->fragment_size;
  dmap->low_water = -1;
  dmap->flags |= DMAP_FRAGFIXED;
}

static int
audio_latency (adev_p adev, int set, oss_latency_t *arg)
{
  oss_latency_t l;
  dmap_p dmap;
  oss_native_word flags;
  int err, bytes = 0;

  memset (&l, 0, sizeof (l));
  l.direction = arg->direction;
  if (l.direction != PCM_ENABLE_OUTPUT && l.direction != PCM_ENABLE_INPUT)
    return OSS_EINVAL;
  if (!(adev->dmask & (l.direction == PCM_ENABLE_OUTPUT ? DMASK_OUT : DMASK_IN)))
    return OSS_EACCES;
  dmap = l.direction == PCM_ENABLE_OUTPUT ? adev->dmap_out : adev->dmap_in;
  if (set)
    {
      l.requested_us = arg->requested_us;
      l.flags = arg->flags;
      if (l.requested_us < 0 || l.requested_us > 2000000 ||
          (l.flags & ~OSS_LATENCY_ADAPTIVE) ||
          (l.flags && l.direction != PCM_ENABLE_OUTPUT))
        return OSS_EINVAL;
    }

  MUTEX_ENTER_IRQDISABLE (dmap->mutex, flags);
  if ((dmap->mapping_flags & DMA_MAP_MAPPED) || (adev->open_flags & OF_MMAP))
    {
      err = OSS_ENOTSUP;
      goto out;
    }
  if (set && ((dmap->flags & (DMAP_FRAGFIXED | DMAP_PREPARED | DMAP_STARTED)) ||
              dmap->fragsize_rq || adev->policy >= 0))
    {
      err = OSS_EBUSY;
      goto out;
    }
  if ((err = latency_limits (adev, dmap, &l)) < 0)
    goto out;
  if (set)
    latency_commit (dmap, &l);
  if (dmap->flags & DMAP_FRAGFIXED)
    {
      l.flags = OSS_LATENCY_FIXED | dmap->latency_adaptive;
      l.requested_us = dmap->latency_request;
      l.fragment_bytes = dmap->fragment_size;
      l.fragment_frames = l.fragment_bytes / l.frame_bytes;
      l.fragment_us = latency_us (l.fragment_frames, l.rate);
      l.fragments = dmap->nfrags;
      l.negotiated_us = latency_us (dmap->bytes_in_use / l.frame_bytes, l.rate);
      l.queue_limit_us = latency_us ((dmap->bytes_in_use - dmap->latency_reserve)
                                     / l.frame_bytes, l.rate);
      if ((dmap->flags & DMAP_STARTED) && dmap->dma_mode == l.direction &&
          dmap->user_frame_size > 0 && adev->user_parms.rate > 0)
        {
          bytes = l.direction == PCM_ENABLE_OUTPUT ?
            playback_queued_bytes (adev, dmap) : capture_ready_bytes (dmap);
          l.queued_us = latency_us (bytes / dmap->user_frame_size,
                                    adev->user_parms.rate);
        }
    }
  *arg = l;
out:
  MUTEX_EXIT_IRQRESTORE (dmap->mutex, flags);
  return err;
}
