/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - USB communication
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "internal.h"

/*
 * Check if device is a Carlinkit dongle
 */
static bool is_carlinkit_device(struct libusb_device_descriptor *desc)
{
	if (desc->idVendor != CARLINKIT_USB_VENDOR_ID)
		return false;

	if (desc->idProduct < CARLINKIT_USB_PRODUCT_ID_MIN ||
	    desc->idProduct > CARLINKIT_USB_PRODUCT_ID_MAX)
		return false;

	return true;
}

/*
 * Find and configure endpoints
 */
static int find_endpoints(struct carlinkit_usb *usb, libusb_device *dev)
{
	struct libusb_config_descriptor *config;
	const struct libusb_interface *iface;
	const struct libusb_interface_descriptor *iface_desc;
	const struct libusb_endpoint_descriptor *ep;
	int ret;
	int i;

	ret = libusb_get_active_config_descriptor(dev, &config);
	if (ret < 0) {
		log_error("failed to get config descriptor: %s",
			  libusb_strerror(ret));
		return CARLINKIT_ERR_USB;
	}

	usb->ep_in = 0;
	usb->ep_out = 0;
	usb->interface = -1;

	/* Find bulk endpoints */
	for (i = 0; i < config->bNumInterfaces; i++) {
		iface = &config->interface[i];
		if (iface->num_altsetting < 1)
			continue;

		iface_desc = &iface->altsetting[0];

		for (int j = 0; j < iface_desc->bNumEndpoints; j++) {
			ep = &iface_desc->endpoint[j];

			if ((ep->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
			    LIBUSB_TRANSFER_TYPE_BULK)
				continue;

			if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN) {
				if (!usb->ep_in)
					usb->ep_in = ep->bEndpointAddress;
			} else {
				if (!usb->ep_out)
					usb->ep_out = ep->bEndpointAddress;
			}
		}

		if (usb->ep_in && usb->ep_out) {
			usb->interface = iface_desc->bInterfaceNumber;
			break;
		}
	}

	libusb_free_config_descriptor(config);

	if (!usb->ep_in || !usb->ep_out) {
		log_error("bulk endpoints not found");
		return CARLINKIT_ERR_USB;
	}

	log_debug("found endpoints: in=0x%02x out=0x%02x interface=%d",
		  usb->ep_in, usb->ep_out, usb->interface);

	return CARLINKIT_OK;
}

/*
 * Find the first Carlinkit device on the USB bus
 */
static libusb_device *find_device(void)
{
	libusb_device **list;
	libusb_device *found = NULL;
	struct libusb_device_descriptor desc;
	ssize_t count;
	ssize_t i;

	count = libusb_get_device_list(g_usb_ctx, &list);
	if (count < 0) {
		log_error("failed to get device list: %s",
			  libusb_strerror((int)count));
		return NULL;
	}

	for (i = 0; i < count; i++) {
		if (libusb_get_device_descriptor(list[i], &desc) < 0)
			continue;

		if (is_carlinkit_device(&desc)) {
			found = list[i];
			libusb_ref_device(found);
			log_info("found Carlinkit device: %04x:%04x",
				 desc.idVendor, desc.idProduct);
			break;
		}
	}

	libusb_free_device_list(list, 1);

	return found;
}

/*
 * Open USB device
 *
 * Performs a USB device reset before initialization to ensure a clean state.
 * This allows reconnection without physically unplugging the dongle.
 */
/*
 * Retry interval when waiting for device to appear (milliseconds)
 */
#define FIND_RETRY_INTERVAL_MS	 100
#define USB_POST_RESET_SETTLE_MS 500

int carlinkit_usb_open(struct carlinkit_usb *usb, int timeout_ms,
		       atomic_int *cancel)
{
	libusb_device *dev;
	libusb_device_handle *handle;
	int elapsed_ms = 0;
	int ret;

	if (!g_usb_ctx)
		return CARLINKIT_ERR_NOT_CONNECTED;

	/* Find device, retrying until timeout */
	dev = find_device();
	while (!dev && elapsed_ms < timeout_ms) {
		if (atomic_load(cancel) > 0)
			return CARLINKIT_ERR_INTERRUPTED;
		usleep(FIND_RETRY_INTERVAL_MS * 1000);
		elapsed_ms += FIND_RETRY_INTERVAL_MS;
		dev = find_device();
	}
	if (!dev) {
		log_error("no Carlinkit device found");
		return CARLINKIT_ERR_NOT_FOUND;
	}

	/* Open, detach kernel driver, reset, close */
	ret = libusb_open(dev, &handle);
	libusb_unref_device(dev);
	if (ret < 0) {
		log_error("failed to open device: %s", libusb_strerror(ret));
		return CARLINKIT_ERR_USB;
	}

	if (libusb_kernel_driver_active(handle, 0) == 1) {
		ret = libusb_detach_kernel_driver(handle, 0);
		if (ret < 0)
			log_warn("failed to detach kernel driver: %s",
				 libusb_strerror(ret));
	}

	/*
	 * Suppress hotplug events during and after reset — the device
	 * will momentarily disappear from the bus and re-enumerate,
	 * which fires spurious disconnect/connect events. These events
	 * are queued by libusb and may be delivered much later (e.g.,
	 * when the reader thread starts), so we use a time-based
	 * cooldown rather than save/restore.
	 */
	atomic_store(&g_hotplug_suppress_until,
		     carlinkit_get_time_ms() + timeout_ms);

	log_info("resetting USB device");
	ret = libusb_reset_device(handle);
	libusb_close(handle);

	if (ret == LIBUSB_ERROR_NOT_FOUND) {
		/*
		 * Device re-enumerated with a new address after reset.
		 * This is expected - the old handle is invalid but the
		 * reset succeeded. We will re-find the device below.
		 */
		log_info("device re-enumerated after reset");
	} else if (ret < 0) {
		atomic_store(&g_hotplug_suppress_until, (uint64_t)0);
		log_error("failed to reset device: %s", libusb_strerror(ret));
		return CARLINKIT_ERR_USB;
	}

	/*
	 * Poll for device to reappear, let it stabilize, and re-open it.  The
	 * dongle may stay on the bus for a moment after the reset and only
	 * then drop off for a few seconds, so keep polling if it is gone.
	 *
	 * The handle stays local until it is fully set up, so concurrent
	 * senders never see a half-initialized device.
	 */
	ret = LIBUSB_ERROR_NO_DEVICE;
	while (ret == LIBUSB_ERROR_NO_DEVICE && elapsed_ms < timeout_ms) {
		if (atomic_load(cancel) > 0)
			return CARLINKIT_ERR_INTERRUPTED;
		usleep(FIND_RETRY_INTERVAL_MS * 1000);
		elapsed_ms += FIND_RETRY_INTERVAL_MS;
		dev = find_device();
		if (!dev)
			continue;

		usleep(USB_POST_RESET_SETTLE_MS * 1000);
		elapsed_ms += USB_POST_RESET_SETTLE_MS;
		ret = libusb_open(dev, &handle);
		libusb_unref_device(dev);
	}
	if (ret == LIBUSB_ERROR_NO_DEVICE) {
		atomic_store(&g_hotplug_suppress_until, (uint64_t)0);
		log_error("device not found after reset");
		return CARLINKIT_ERR_NOT_FOUND;
	}
	if (ret < 0) {
		log_error("failed to re-open device: %s", libusb_strerror(ret));
		return CARLINKIT_ERR_USB;
	}

	/* Detach kernel driver if active */
	if (libusb_kernel_driver_active(handle, 0) == 1) {
		ret = libusb_detach_kernel_driver(handle, 0);
		if (ret < 0) {
			log_warn("failed to detach kernel driver: %s",
				 libusb_strerror(ret));
		}
	}

	/* Find endpoints */
	ret = find_endpoints(usb, libusb_get_device(handle));
	if (ret != CARLINKIT_OK) {
		libusb_close(handle);
		return ret;
	}

	/* Claim interface */
	ret = libusb_claim_interface(handle, usb->interface);
	if (ret < 0) {
		log_error("failed to claim interface: %s",
			  libusb_strerror(ret));
		libusb_close(handle);
		return CARLINKIT_ERR_USB;
	}

	/* Clear endpoint halt conditions from any previous session */
	ret = libusb_clear_halt(handle, usb->ep_in);
	if (ret < 0)
		log_warn("failed to clear halt on ep_in: %s",
			 libusb_strerror(ret));

	ret = libusb_clear_halt(handle, usb->ep_out);
	if (ret < 0)
		log_warn("failed to clear halt on ep_out: %s",
			 libusb_strerror(ret));

	/* Drain stale data from the IN endpoint left over from a
	 * previous session.  Without this, a quick restart causes the
	 * reader thread to read leftover frames and hit "invalid magic"
	 * errors before the init sequence has even run. */
	{
		uint8_t flush_buf[CARLINKIT_USB_BUFFER_SIZE];
		int transferred;
		int flush_total = 0;

		while (libusb_bulk_transfer(handle, usb->ep_in, flush_buf,
					    sizeof(flush_buf), &transferred,
					    50) == 0 &&
		       transferred > 0) {
			flush_total += transferred;
		}
		if (flush_total > 0)
			log_info("flushed %d bytes of stale data", flush_total);
	}

	pthread_mutex_lock(&usb->write_lock);
	usb->handle = handle;
	atomic_store(&usb->write_broken, false);
	pthread_mutex_unlock(&usb->write_lock);

	log_info("USB device opened");

	return CARLINKIT_OK;
}

/*
 * Close USB device
 *
 * Detaches the handle under write_lock, which waits for any write in
 * progress; later writers see a NULL handle.  The reader thread does not take
 * write_lock and must be stopped first.
 */
void carlinkit_usb_close(struct carlinkit_usb *usb)
{
	libusb_device_handle *handle;
	int interface;

	if (!usb)
		return;

	pthread_mutex_lock(&usb->write_lock);
	handle = usb->handle;
	interface = usb->interface;
	usb->handle = NULL;
	usb->ep_in = 0;
	usb->ep_out = 0;
	usb->interface = -1;
	pthread_mutex_unlock(&usb->write_lock);

	if (!handle)
		return;

	if (interface >= 0)
		libusb_release_interface(handle, interface);

	libusb_close(handle);

	log_info("USB device closed");
}

/*
 * Map libusb error to our error codes
 */
static int map_libusb_error(int err)
{
	switch (err) {
	case LIBUSB_ERROR_TIMEOUT:
		return CARLINKIT_ERR_TIMEOUT;
	case LIBUSB_ERROR_NO_DEVICE:
	case LIBUSB_ERROR_NOT_FOUND:
		return CARLINKIT_ERR_USB_DISCONNECTED;
	case LIBUSB_ERROR_PIPE:
		return CARLINKIT_ERR_USB_DISCONNECTED;
	case LIBUSB_ERROR_BUSY:
		return CARLINKIT_ERR_BUSY;
	case LIBUSB_ERROR_IO:
		return CARLINKIT_ERR_IO;
	default:
		return CARLINKIT_ERR_USB;
	}
}

/*
 * Read from USB
 */
int carlinkit_usb_read(struct carlinkit_usb *usb, uint8_t *data, size_t len,
		       int timeout_ms)
{
	int transferred = 0;
	int ret;

	if (!usb || !usb->handle || !data)
		return CARLINKIT_ERR_INVALID_PARAM;

	ret = libusb_bulk_transfer(usb->handle, usb->ep_in, data,
				   (int)MIN(len, (size_t)INT_MAX), &transferred,
				   timeout_ms);

	/* A transfer that times out may still have received data */
	if (ret == LIBUSB_ERROR_TIMEOUT && transferred > 0)
		return transferred;

	if (ret < 0) {
		if (ret != LIBUSB_ERROR_TIMEOUT) {
			log_error("USB read error: %s", libusb_strerror(ret));
		}
		return map_libusb_error(ret);
	}

	/* Treat zero-length transfer as timeout to prevent callers from
	 * spinning in recv loops making no progress */
	if (transferred == 0)
		return CARLINKIT_ERR_TIMEOUT;

	return transferred;
}

/*
 * Write to USB (caller must hold write_lock)
 *
 * After a partial write the dongle takes the next message for the rest of
 * this one.  There is no way to resync it, so further writes are refused and
 * the reader thread ends the connection.
 */
int carlinkit_usb_write_locked(struct carlinkit_usb *usb, const uint8_t *data,
			       size_t len, int timeout_ms)
{
	int transferred = 0;
	int ret;

	if (!usb || !usb->handle || !data)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (atomic_load(&usb->write_broken))
		return CARLINKIT_ERR_IO;

	ret = libusb_bulk_transfer(usb->handle, usb->ep_out, (uint8_t *)data,
				   (int)MIN(len, (size_t)INT_MAX), &transferred,
				   timeout_ms);

	if ((ret == 0 || ret == LIBUSB_ERROR_TIMEOUT) && transferred > 0 &&
	    (size_t)transferred < len) {
		log_error("partial write: %d/%zu", transferred, len);
		atomic_store(&usb->write_broken, true);
		return CARLINKIT_ERR_IO;
	}

	if (ret < 0) {
		log_error("USB write error: %s", libusb_strerror(ret));
		return map_libusb_error(ret);
	}

	return transferred;
}

/*
 * Write to USB (thread-safe)
 */
int carlinkit_usb_write(struct carlinkit_usb *usb, const uint8_t *data,
			size_t len, int timeout_ms)
{
	int ret;

	pthread_mutex_lock(&usb->write_lock);
	ret = carlinkit_usb_write_locked(usb, data, len, timeout_ms);
	pthread_mutex_unlock(&usb->write_lock);

	return ret;
}
