/* SPDX-License-Identifier: GPL-2.0-only */
/* Sample without preparing a stream, consuming interrupts, or changing the
 * byte counter. The same lock protects ring extension and USB packet time. */
static int
audio_position (adev_p adev, oss_position_t *arg)
{
  oss_position_t p;
  oss_native_word flags;
  oss_uint64_t before, after, bytes;
  audio_format_info_p fmt;
  dmap_p dmap;
  int (*cursor) (int, dmap_t *, int);
  int offset, err = 0;

  memset (&p, 0, sizeof (p));
  p.direction = arg->direction;
  if (p.direction == PCM_ENABLE_INPUT)
    {
      if (!(adev->dmask & DMASK_IN))
        return OSS_EACCES;
      dmap = adev->dmap_in;
      cursor = adev->d->adrv_get_input_pointer;
    }
  else if (p.direction == PCM_ENABLE_OUTPUT)
    {
      if (!(adev->dmask & DMASK_OUT))
        return OSS_EACCES;
      dmap = adev->dmap_out;
      cursor = adev->d->adrv_get_output_pointer;
    }
  else
    return OSS_EINVAL;

  switch (adev->latency_engine)
    {
    case OSS_LATENCY_HDA:  p.source = OSS_POSITION_HDA_LPIB; break;
    case OSS_LATENCY_VMIX: p.source = OSS_POSITION_VMIX; break;
    case OSS_LATENCY_USB:  p.source = OSS_POSITION_USB_PACKET; break;
    default: return OSS_ENOTSUP;
    }
  if (p.source != OSS_POSITION_USB_PACKET && !cursor)
    return OSS_ENOTSUP;

  MUTEX_ENTER_IRQDISABLE (dmap->mutex, flags);
  fmt = oss_find_format (adev->hw_parms.fmt);
  p.rate = adev->hw_parms.rate;
  if (!fmt || !fmt->is_linear || p.rate <= 0)
    {
      err = OSS_ENOTSUP;
      goto out;
    }
  p.generation = dmap->position_generation;
  if (p.source == OSS_POSITION_USB_PACKET)
    dmap->timestamp_packets = 1;
  if (!(dmap->flags & DMAP_STARTED) || dmap->dma_mode != p.direction ||
      !adev->go || !(adev->enable_bits & p.direction) ||
      dmap->bytes_in_use <= 0 || dmap->frame_size <= 0)
    goto out;

  if (p.source == OSS_POSITION_USB_PACKET)
    {
      /* No hardware pointer. Repeated polls of the same packet must
       * return the same time, even if the transfer chain stalls. */
      if (!dmap->packet_time_ns)
        goto out;
      p.monotonic_ns = dmap->packet_time_ns;
      bytes = dmap->byte_counter;
    }
  else
    {
      /* Read the raw cursor once. The legacy pointer helpers round down
       * to eight bytes, which can discard entire frames. */
      before = OSS_MONOTONIC_NS ();
      offset = cursor (adev->engine_num, dmap, p.direction);
      after = OSS_MONOTONIC_NS ();
      if (offset < 0 || offset >= dmap->bytes_in_use)
        {
          err = OSS_EIO;
          goto out;
        }
      p.span_ns = after - before;
      p.monotonic_ns = before + p.span_ns / 2;
      bytes = ring_position (dmap, offset);
    }
  p.frames = bytes / dmap->frame_size;
  p.flags = OSS_POSITION_VALID;
out:
  MUTEX_EXIT_IRQRESTORE (dmap->mutex, flags);
  if (!err)
    *arg = p;
  return err;
}
