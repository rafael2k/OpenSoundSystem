/*
 * Purpose: Low level USB wrapper routines for Linux (2.6.x and later)
 *
 * This file contains the Linux specific USB support routines defined in udi.h
 */
/*
 * Copyright (C) 4Front Technologies 2005-2007. Released under GPL2 license.
 */
#include "udi.h"
#include <linux/mutex.h>

#undef IO_DEBUG
static const udi_usb_devinfo *known_devices = NULL;

#define MAX_DEVICE_SLOTS 20

int udi_usb_trace = 0;

static udi_usb_driver *drv = NULL;
extern void *oss_pmalloc (size_t sz);

struct udi_usb_devc
{
  struct usb_device *usb_dev;
  const struct usb_device_id *id;
  const udi_usb_devinfo *udi_usb_dev;
  char *devpath;

  int enabled;

  int vendor, product, class, subclass;
  struct usb_interface *iface;
  int iface_number;
  char *dev_name;
  char *altsetting_labels;
  int default_altsetting;
  unsigned int altsetting_mask;
  udi_usb_driver *drv;
  void *client_devc;
  int num_altsettings;
  int usb_version;
  struct usb_host_interface *altsetting;

  oss_device_t *osdev;
  char devpath_buf[32];
  int group, busnum;
  struct mutex lock;		/* enabled vs. usb_set_interface() */
};

struct _udi_endpoint_handle_t
{
  unsigned char desc[32];
};

#define MAX_DEVC 32

static udi_usb_devc usb_devc_list[MAX_DEVC] = { {0} };
static int ndevs = 0;

udi_endpoint_handle_t *
udi_open_endpoint (udi_usb_devc * usbdev, void *ep_descr)
{
  return (udi_endpoint_handle_t *) ep_descr;
}

void
udi_close_endpoint (udi_endpoint_handle_t * eph)
{
  // NOP
}

int
udi_endpoint_get_num (udi_endpoint_handle_t * eph)
{
  return eph->desc[2] /* & 0x7f */;
}

#if 1
static void
dump_configs (struct usb_device *dev)
{
  int c;

  printk ("#configs %d\n", dev->descriptor.bNumConfigurations);

  for (c = 0; c < dev->descriptor.bNumConfigurations; c++)
    {
      int i, j, k;
      struct usb_host_config *config = &dev->config[c];

      printk ("\tConfig #%d - #interfaces=%d\n", c,
	      config->desc.bNumInterfaces);

      for (j = 0; j < config->desc.bNumInterfaces; j++)
	{
	  struct usb_interface *ifp = config->interface[j];
	  printk ("\t\tInterface #%d - altsettings=%d\n", j,
		  ifp->num_altsetting);

	  for (k = 0; k < ifp->num_altsetting; k++)
	    {
	      struct usb_host_interface *alt = &ifp->altsetting[k];
	      unsigned char *buf = alt->extra;

	      printk ("\t\t\tAlt setting #%d:\n", k);

	      for (i = 0; i < alt->extralen; i++)
		{
		  if (!(i % 8))
		    {
		      if (i)
			printk ("\n");
		      printk ("\t\t\t%04x: ", i);
		    }
		  printk ("%02x ", buf[i]);
		}

	      printk ("\n");
	    }
	}
    }
}
#endif

/*
 * Drop the references to the usb_device and usb_interface. They are kept
 * after a disconnect because the device may still be open at that time, and
 * closing it uses both of them.
 */
static void
udi_put_usbdev (udi_usb_devc * devc)
{
  if (devc->iface != NULL)
    usb_put_intf (devc->iface);
  if (devc->usb_dev != NULL)
    usb_put_dev (devc->usb_dev);
  devc->iface = NULL;
  devc->usb_dev = NULL;
}

/* Called after usb_deregister(), when there can't be any users left */
static void
udi_release_usbdevs (void)
{
  int i;

  for (i = 0; i < ndevs; i++)
    udi_put_usbdev (&usb_devc_list[i]);
}

/* All interfaces of one device share the index of its first slot. Keep
 * that key stable for find_devc() even if the physical path changes.
 * usb_get_dev() keeps the old device and its serial alive until reuse. */
static int
udi_device_group (struct usb_device *dev)
{
  int i, j, candidate = -1, matches = 0;

  for (i = 0; i < ndevs; i++)
    if (usb_devc_list[i].enabled && usb_devc_list[i].usb_dev == dev)
      return usb_devc_list[i].group;

  for (i = 0; i < ndevs; i++)
    {
      udi_usb_devc *first = &usb_devc_list[i];
      struct usb_device *old = first->usb_dev;
      int same_port, has_serial;

      if (first->group != i || first->vendor != dev->descriptor.idVendor ||
          first->product != dev->descriptor.idProduct)
        continue;

      same_port = first->busnum == dev->bus->busnum &&
                  strcmp (old->devpath, dev->devpath) == 0;
      has_serial = dev->serial && dev->serial[0];
      if (has_serial)
        {
          if (!old->serial || strcmp (old->serial, dev->serial) != 0)
            continue;
          matches++;
        }
      else if (!same_port || (old->serial && old->serial[0]))
        continue;

      /* Never take an interface from a second, still attached headset. */
      for (j = i; j < ndevs; j++)
        if (usb_devc_list[j].group == i && usb_devc_list[j].enabled)
          break;
      if (j != ndevs)
        continue;
      if (same_port)
        return i;
      candidate = i;
    }

  /* Some devices ship with identical serial numbers. In that case only
   * an exact port match above can disambiguate their saved settings. */
  return matches == 1 && candidate >= 0 ? candidate : ndevs;
}

static int
udi_interface_slot (int group, int number)
{
  int i;

  for (i = group; i < ndevs; i++)
    if (usb_devc_list[i].group == group &&
        usb_devc_list[i].iface_number == number && !usb_devc_list[i].enabled)
      return i;
  return ndevs;
}

static int
udi_attach_usbdev (udi_usb_devc * devc, int group,
		   struct usb_device *dev,
		   oss_device_t * osdev,
		   struct usb_interface *iface,
		   const struct usb_device_id *id,
		   const udi_usb_devinfo * udi_usb_dev)
{
  int cfg_num, ep;

  struct usb_host_interface *alts;

  if (devc == NULL)
    {
      if (ndevs >= MAX_DEVC)
	{
	  printk ("OSS: Too many USB audio/midi devices\n");
	  return -ENODEV;
	}
      devc = &usb_devc_list[ndevs];
      mutex_init (&devc->lock);
      ndevs++;
    }

  if (udi_usb_trace > 1)
    printk ("OSS: Attaching USB device %x:%x/%d, class=%x:%x, name=%s\n",
	    dev->descriptor.idVendor, dev->descriptor.idProduct,
	    iface->altsetting[0].desc.bInterfaceNumber,
	    iface->altsetting[0].desc.bInterfaceClass,
	    iface->altsetting[0].desc.bInterfaceSubClass, udi_usb_dev->name);

  usb_get_dev (dev);
  usb_get_intf (iface);
  mutex_lock (&devc->lock);
  udi_put_usbdev (devc);	/* Drop the unplugged one (if any) */

  devc->usb_dev = dev;
  devc->osdev = osdev;
  devc->id = id;
  devc->udi_usb_dev = udi_usb_dev;

  devc->vendor = dev->descriptor.idVendor;
  devc->product = dev->descriptor.idProduct;
  devc->usb_version = dev->descriptor.bcdUSB >> 8;
  devc->class = iface->altsetting[0].desc.bInterfaceClass;
  devc->subclass = iface->altsetting[0].desc.bInterfaceSubClass;
  devc->iface_number = iface->altsetting[0].desc.bInterfaceNumber;
  devc->iface = iface;
  devc->dev_name = udi_usb_dev->name;
  devc->group = group;
  devc->busnum = dev->bus->busnum;
  snprintf (devc->devpath_buf, sizeof (devc->devpath_buf), "usb%d", group);
  devc->devpath = devc->devpath_buf;
  devc->num_altsettings = iface->num_altsetting;
  devc->altsetting = iface->altsetting;

  alts = &iface->altsetting[devc->num_altsettings - 1];
  ep = 0;

  if (alts->desc.bNumEndpoints > 1)
    ep = 1;

  if (udi_usb_trace > 2)
    {
      int i;

      for (i = 0; i < alts->desc.bNumEndpoints; i++)
	{
	  printk ("Endpoint: %02x\n",
		  alts->endpoint[i].desc.bEndpointAddress);
	}
    }

  cfg_num = 0;

  devc->drv = drv;
  devc->enabled = 1;
  mutex_unlock (&devc->lock);

  if (udi_usb_trace > 2)
    dump_configs (dev);

  if ((devc->client_devc = drv->attach (devc, osdev)) == NULL)
    {
      devc->enabled = 0;
      return -EIO;
    }

  usb_set_intfdata (iface, devc);
  return 0;
}

static char *prev_devices[MAX_DEVC] = { NULL };
static int nprev_devices = 0;

static int
udi_probe_interface (struct usb_interface *iface, const struct usb_device_id *id)
{
  int i;
  static int ncalls = 0;
  oss_device_t *osdev = NULL;
  dev_info_t *dip = NULL;	// TODO

  char nick[32];
  int inst = 0;
  udi_usb_devc *slot;

  struct usb_device *dev = interface_to_usbdev (iface);

  int group = udi_device_group (dev);
  int index = udi_interface_slot (group, iface->altsetting[0].desc.bInterfaceNumber);

  slot = index == ndevs ? NULL : &usb_devc_list[index];
  if (slot != NULL)
    {
      /* Replugged. Use the same osdev so that the device names don't change */
      osdev = slot->osdev;
      goto known_osdev;
    }

  if (ncalls++ > 100 || nprev_devices >= MAX_DEVC || ndevs >= MAX_DEVC)
    {
      printk ("OSS: Too many USB audio/midi devices\n");
      return -EIO;
    }

  sprintf (nick, "usb%04x%04x-", dev->descriptor.idVendor,
	   dev->descriptor.idProduct);

/*
 * Find out how many instances of this device (ID) are already attached.
 */

  for (i = 0; i < nprev_devices; i++)
  {
    if (strcmp (nick, prev_devices[i]) == 0)
    {
      inst++;
    }
  }

  prev_devices[nprev_devices] = oss_pmalloc (strlen (nick) + 1);
  strcpy (prev_devices[nprev_devices], nick);
  nprev_devices++;

  if ((osdev = osdev_create (dip, DRV_USB, inst, nick, NULL)) == NULL)
    {
      return -ENOMEM;
    }
  osdev_set_owner (osdev, THIS_MODULE);
  osdev_set_major (osdev, usb_major);

known_osdev:
  i = 0;
  if (udi_usb_trace > 1)
    printk ("\n\nProbing dev=%s id=%x:%x/%d\n", dev->devpath,
	    dev->descriptor.idVendor,
	    dev->descriptor.idProduct,
	    iface->altsetting[0].desc.bInterfaceNumber);

  while (i >= 0 && known_devices[i].vendor >= 0)
    {
      if (dev->descriptor.idVendor == known_devices[i].vendor &&
	  dev->descriptor.idProduct == known_devices[i].product)
	{
	  int ret;
	  const udi_usb_devinfo *d = &known_devices[i];
	  ret = udi_attach_usbdev (slot, group, dev, osdev, iface, id, d);
	  return ret;
	}
      else
	i++;
    }

/* Try the "generic" device */
  {
    int ret;
    const udi_usb_devinfo *d = &known_devices[i];
    ret = udi_attach_usbdev (slot, group, dev, osdev, iface, id, d);
    return ret;
  }

  return -ENODEV;
}

/* Different USB devices may probe concurrently. Serialize group selection
 * with slot allocation and replacement of the retained usb_device. */
static DEFINE_MUTEX (udi_probe_lock);

static int
udi_usb_probe (struct usb_interface *iface, const struct usb_device_id *id)
{
  int ret;

  mutex_lock (&udi_probe_lock);
  ret = udi_probe_interface (iface, id);
  mutex_unlock (&udi_probe_lock);
  return ret;
}

static void
udi_usb_disconnect (struct usb_interface *iface)
{
  udi_usb_devc *devc = usb_get_intfdata (iface);
  //struct usb_device *dev = interface_to_usbdev (iface);

  if (devc == (udi_usb_devc *) - 1)
    return;

  if (!devc->enabled)
    return;

  if (udi_usb_trace > 0)
    printk ("OSS: Disconnect USB device %x:%x %s\n", devc->vendor,
	    devc->product, devc->udi_usb_dev->name);
  devc->drv->disconnect (devc->client_devc);

  /*
   * usbcore removes the interfaces after this. Wait until an open or close
   * that is just switching the altsetting is ready.
   */
  mutex_lock (&udi_probe_lock);
  mutex_lock (&devc->lock);
  devc->enabled = 0;
  mutex_unlock (&devc->lock);
  mutex_unlock (&udi_probe_lock);
}

static struct usb_driver oss_usb = {
#if LINUX_VERSION_CODE < KERNEL_VERSION(2,6,15)
owner:THIS_MODULE,
#endif
name:"oss_usb",
probe:udi_usb_probe,
disconnect:udi_usb_disconnect,
id_table:udi_usb_table
};

static int udi_usb_installed = 0;

int
udi_attach_usbdriver (oss_device_t * osdev, const udi_usb_devinfo * devlist,
		      udi_usb_driver * driver)
{
  drv = driver;
  known_devices = devlist;
  return 1;
}

void
udi_unload_usbdriver (oss_device_t * osdev)
{
}

/* 
 * Device access routines
 */

int
udi_usbdev_get_class (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->class;
}

int
udi_usbdev_get_subclass (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->subclass;
}

int
udi_usbdev_get_vendor (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->vendor;
}

int
udi_usbdev_get_product (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->product;
}

int
udi_usbdev_get_inum (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->iface_number;
}

int
udi_usbdev_set_interface (udi_usb_devc * usbdev, int inum, int altset)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  int err = -ENODEV;

  mutex_lock (&devc->lock);
  if (devc->enabled)
    err = usb_set_interface (devc->usb_dev, inum, altset);
  mutex_unlock (&devc->lock);

  return err;
}

unsigned char *
udi_usbdev_get_endpoint (udi_usb_devc * usbdev, int altsetting, int n,
			 int *len)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;
  int num_endpoints;
  struct usb_device *dev;
  struct usb_host_interface *alts;
  struct usb_interface *iface;

  dev = devc->usb_dev;
  iface = devc->iface;

  if (altsetting >= devc->num_altsettings)
    return NULL;

  alts = &iface->altsetting[altsetting];

  num_endpoints = alts->desc.bNumEndpoints;

  if (n >= num_endpoints)
    return NULL;

  *len = alts->endpoint[n].desc.bLength;
  return (unsigned char *) &alts->endpoint[n].desc;
}

int
udi_usbdev_get_num_altsettings (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->num_altsettings;
}

int
udi_usbdev_get_usb_version (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->usb_version;
}

unsigned char *
udi_usbdev_get_altsetting (udi_usb_devc * usbdev, int n, int *size)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;
  struct usb_host_interface *alt;

  if (n < 0 || n >= devc->num_altsettings)
    {
      /* printk("udi usb: Bad altsetting %d (%d)\n", n, n >= devc->num_altsettings); */
      return NULL;
    }

  alt = &devc->altsetting[n];

  *size = alt->extralen;
  return alt->extra;
}

char *
udi_usbdev_get_name (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->dev_name == NULL ? "Unknown" : devc->dev_name;
}


char *
udi_usbdev_get_altsetting_labels (udi_usb_devc * usbdev, int if_num, int *default_alt, unsigned int *mask)
{
  int i;

  *default_alt=1;
  *mask=0xffffffff;

  if (usbdev->udi_usb_dev == NULL) /* No device definitions available */
  {
     return NULL;
  }

  for (i=0;usbdev->udi_usb_dev->altsettings[i].altsetting_labels!=NULL;i++)
  if (i==if_num)
  {
     *default_alt = usbdev->udi_usb_dev->altsettings[i].default_altsetting;
     *mask = usbdev->udi_usb_dev->altsettings[i].altsetting_mask;
     if (*mask==0)
	*mask=0xffffffff;
     return usbdev->udi_usb_dev->altsettings[i].altsetting_labels;
  }

  return NULL; /* Not found */
}

char *
udi_usbdev_get_string (udi_usb_devc * usbdev, int ix)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;
  static char str[100];
  int err;

  if (ix == 0)
    return NULL;

  if ((err = usb_string (devc->usb_dev, ix, str, sizeof (str) - 1)) != 0)
    {
      return NULL;
    }

  return str;
}

char *
udi_usbdev_get_devpath (udi_usb_devc * usbdev)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  return devc->devpath;
}

int
udi_usb_snd_control_msg (udi_usb_devc * usbdev, unsigned int endpoint,
			 unsigned char rq,
			 unsigned char rqtype,
			 unsigned short value,
			 unsigned short index,
			 void *buf, int len, int timeout)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;
  int err;

  if (!devc->enabled)
    return -EPIPE;

  if (timeout < 0)
    timeout = 0;

#ifdef IO_DEBUG
  printk ("Snd %x (%x) rq=%x, rt=%x, v=%x, ix=%x, l=%d %02x %02x\n",
	  devc->usb_dev,
	  usb_sndctrlpipe (devc->usb_dev, endpoint),
	  rq, rqtype, value, index, len, b[0], b[1]);
#endif
  /*
   * Callers pass small stack buffers. USB transfer buffers must be
   * DMA-able, and the HCD rejects on-stack ones (-EAGAIN plus a "transfer
   * buffer is on stack" WARN with VMAP_STACK), so bounce through kmalloc.
   */
  if (len > 0)
    {
      void *kbuf = kmemdup (buf, len, GFP_KERNEL);

      if (kbuf == NULL)
	return -ENOMEM;
      err = usb_control_msg (devc->usb_dev,
			     usb_sndctrlpipe (devc->usb_dev, endpoint),
			     rq, rqtype, value, index, kbuf, len, timeout);
      kfree (kbuf);
    }
  else
    err = usb_control_msg (devc->usb_dev,
			   usb_sndctrlpipe (devc->usb_dev, endpoint),
			   rq, rqtype, value, index, NULL, 0, timeout);
#ifdef IO_DEBUG
  if (err < 0)
    printk ("Usb write error %d\n", err);
#endif

  return err;
}

int
udi_usb_rcv_control_msg (udi_usb_devc * usbdev, unsigned int endpoint,
			 unsigned char rq,
			 unsigned char rqtype,
			 unsigned short value,
			 unsigned short index,
			 void *buf, int len, int timeout)
{
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;
  int err;

  if (!devc->enabled)
    return -EPIPE;

  if (timeout < 0)
    timeout = 0;

#ifdef IO_DEBUG
  printk ("Rcv %x (%x) rq=%x, rt=%x, v=%x, ix=%x, l=%d\n",
	  devc->usb_dev,
	  (unsigned int) usb_rcvctrlpipe (devc->usb_dev, endpoint),
	  rq, rqtype | USB_DIR_IN, value, index, len);
#endif
  /* Bounce through a DMA-able buffer, see udi_usb_snd_control_msg() */
  if (len > 0)
    {
      void *kbuf = kzalloc (len, GFP_KERNEL);

      if (kbuf == NULL)
	return -ENOMEM;
      err = usb_control_msg (devc->usb_dev,
			     (unsigned int) usb_rcvctrlpipe (devc->usb_dev,
							     endpoint), rq,
			     rqtype | USB_DIR_IN, value, index, kbuf, len,
			     timeout);
      if (err > 0)
	memcpy (buf, kbuf, err);
      kfree (kbuf);
    }
  else
    err = usb_control_msg (devc->usb_dev,
			   (unsigned int) usb_rcvctrlpipe (devc->usb_dev,
							   endpoint), rq,
			   rqtype | USB_DIR_IN, value, index, NULL, 0,
			   timeout);
#ifdef IO_DEBUG
  if (err < 0)
    printk ("Usb read error %d\n", err);
  else
    printk ("Got %02x %02x\n", b[0], b[1]);
#endif

  return err;
}

/* Request stuff */

struct udi_usb_request
{
  struct urb *urb;
  udi_usb_complete_func_t callback;
  void *callback_arg;
  int active;			/* Submitted and not completed yet */
  int in_callback;		/* The completion callback is running */
  void *data;
};

udi_usb_request_t
  * udi_usb_alloc_request (udi_usb_devc * usbdev, udi_endpoint_handle_t * eph,
			   int nframes, int xfer_type)
{
  udi_usb_request_t *rq;
  udi_usb_devc *devc = (udi_usb_devc *) usbdev;

  if ((rq = kmalloc (sizeof (*rq), GFP_KERNEL)) == NULL)
    {
      printk ("udi_usb_alloc_request: Out of memory\n");
      return NULL;
    }

  memset (rq, 0, sizeof (*rq));

  if ((rq->urb = usb_alloc_urb (nframes, 0)) == NULL)
    {
      kfree (rq);
      printk ("udi_usb_alloc_request: Failed to allocate URB\n");
      return NULL;
    }

  /* The request may outlive the device (unplugged while open) */
  mutex_lock (&devc->lock);
  if (devc->enabled)
    rq->urb->dev = usb_get_dev (devc->usb_dev);
  mutex_unlock (&devc->lock);

  if (rq->urb->dev == NULL)	/* Just unplugged */
    {
      usb_free_urb (rq->urb);
      kfree (rq);
      return NULL;
    }
  rq->urb->number_of_packets = nframes;
  rq->active = 0;

  return rq;
}

void
udi_usb_free_request (udi_usb_request_t * request)
{
  if (request == NULL)
    return;

  udi_usb_cancel_request (request);

  usb_put_dev (request->urb->dev);
  usb_free_urb (request->urb);
  kfree (request);
}

unsigned char *
udi_usb_request_actdata (udi_usb_request_t * request)
{
  return request->data;
}

static void
complete_func (struct urb *urb)
{
  udi_usb_request_t *request = urb->context;
  int status = urb->status;

  request->in_callback = 1;
  smp_wmb ();			/* See udi_usb_cancel_request() */
  request->active = 0;

  /*
   * Don't call the driver if the request was cancelled or the device is
   * gone. The callbacks would just try to submit the next transfer.
   */
  if (status != -ENOENT && status != -ECONNRESET && status != -ESHUTDOWN &&
      status != -ENODEV)
    request->callback (request, request->callback_arg);

  smp_wmb ();
  request->in_callback = 0;
}

int
udi_usb_submit_request (udi_usb_request_t * request,
			udi_usb_complete_func_t callback, void *callback_arg,
			udi_endpoint_handle_t * eph, int xfer_type,
			void *data, int data_len)
{
  struct urb *urb;
  struct usb_device *d;
  int i, err;
  int endpoint;

  if (request == NULL || eph == NULL || data == NULL)
    return -EINVAL;

  /*
   * Never touch the URB of a transfer that is still in flight. Claim the
   * request before submitting because it may complete before
   * usb_submit_urb() returns.
   */
  if (cmpxchg (&request->active, 0, 1) != 0)
    return -EBUSY;

  endpoint = eph->desc[2] & 0x7f;
  urb = request->urb;
  d = urb->dev;
  request->callback = callback;
  request->callback_arg = callback_arg;
  request->data = data;
  urb->complete = (usb_complete_t) complete_func;
  urb->context = request;
  urb->transfer_buffer = data;

  for (i = 0; i < urb->number_of_packets; i++)
    {
      urb->iso_frame_desc[i].status = 0;
      urb->iso_frame_desc[i].length = data_len;
      urb->iso_frame_desc[i].offset = i * data_len;
    }

  urb->transfer_buffer_length = urb->actual_length = data_len;

  switch (xfer_type)
    {
    case UDI_USBXFER_ISO_WRITE:
      urb->pipe = usb_sndisocpipe (urb->dev, endpoint);
      urb->transfer_flags = URB_ISO_ASAP;
      urb->interval = 1;
      break;

    case UDI_USBXFER_ISO_READ:
      urb->pipe = usb_rcvisocpipe (urb->dev, endpoint);
      urb->transfer_flags = URB_ISO_ASAP;
      urb->interval = 1;
      break;

    case UDI_USBXFER_BULK_READ:
      usb_fill_bulk_urb (urb, d, usb_rcvbulkpipe (d, endpoint),
			 data, data_len,
			 (usb_complete_t) complete_func, request);
      break;

    case UDI_USBXFER_INTR_READ:
      usb_fill_int_urb (urb, d, usb_rcvintpipe (d, endpoint),
			data, data_len,
			(usb_complete_t) complete_func, request, 8);
      break;

    case UDI_USBXFER_BULK_WRITE:
      usb_fill_bulk_urb (urb, d, usb_sndbulkpipe (d, endpoint),
			 data, data_len,
			 (usb_complete_t) complete_func, request);
      break;

    default:
      printk ("udi usb: Bad xfer type %d\n", xfer_type);
      request->active = 0;
      return -EINVAL;
    }

#ifdef SLAB_ATOMIC
  err = usb_submit_urb (request->urb, SLAB_ATOMIC);
#else
  /*
   * Linux 2.6.20 and later don't have SLAB_ATOMIC
   */
  err = usb_submit_urb (request->urb, GFP_ATOMIC);
#endif
  if (err < 0)
    request->active = 0;
  return err;
}

int
udi_usb_request_actlen (udi_usb_request_t * request)
{
  return request->urb->actual_length;
}

void
udi_usb_cancel_request (udi_usb_request_t * request)
{
  if (request == NULL)
    return;

  if (!request->active)
    {
      /*
       * The transfer has completed but the callback may still be running on
       * another CPU. Wait for it, the caller is about to free the buffers.
       * Check active again in case the callback submitted the next transfer.
       */
      smp_rmb ();
      if (!request->in_callback)
	{
	  smp_rmb ();
	  if (!request->active)
	    return;
	}
    }

  usb_kill_urb (request->urb);

}
