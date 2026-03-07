/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - USB communication
 */

#include <stdlib.h>
#include <string.h>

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
 * Open USB device
 */
int carlinkit_usb_open(struct carlinkit_usb *usb)
{
	libusb_device **list;
	libusb_device *found = NULL;
	struct libusb_device_descriptor desc;
	ssize_t count;
	ssize_t i;
	int ret;

	if (!g_usb_ctx)
		return CARLINKIT_ERR_NOT_CONNECTED;

	/* Find device */
	count = libusb_get_device_list(g_usb_ctx, &list);
	if (count < 0) {
		log_error("failed to get device list: %s",
			  libusb_strerror((int)count));
		return CARLINKIT_ERR_USB;
	}

	for (i = 0; i < count; i++) {
		ret = libusb_get_device_descriptor(list[i], &desc);
		if (ret < 0)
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

	if (!found) {
		log_error("no Carlinkit device found");
		return CARLINKIT_ERR_NOT_FOUND;
	}

	/* Open device */
	ret = libusb_open(found, &usb->handle);
	if (ret < 0) {
		log_error("failed to open device: %s", libusb_strerror(ret));
		libusb_unref_device(found);
		return CARLINKIT_ERR_USB;
	}

	/* Detach kernel driver if active */
	if (libusb_kernel_driver_active(usb->handle, 0) == 1) {
		ret = libusb_detach_kernel_driver(usb->handle, 0);
		if (ret < 0) {
			log_warn("failed to detach kernel driver: %s",
				 libusb_strerror(ret));
		}
	}

	/* Find endpoints */
	ret = find_endpoints(usb, libusb_get_device(usb->handle));
	libusb_unref_device(found);
	if (ret != CARLINKIT_OK) {
		libusb_close(usb->handle);
		usb->handle = NULL;
		return ret;
	}

	/* Claim interface */
	ret = libusb_claim_interface(usb->handle, usb->interface);
	if (ret < 0) {
		log_error("failed to claim interface: %s",
			  libusb_strerror(ret));
		libusb_close(usb->handle);
		usb->handle = NULL;
		return CARLINKIT_ERR_USB;
	}

	log_info("USB device opened");

	return CARLINKIT_OK;
}

/*
 * Close USB device
 */
void carlinkit_usb_close(struct carlinkit_usb *usb)
{
	if (!usb || !usb->handle)
		return;

	if (usb->interface >= 0)
		libusb_release_interface(usb->handle, usb->interface);

	libusb_close(usb->handle);
	usb->handle = NULL;
	usb->ep_in = 0;
	usb->ep_out = 0;
	usb->interface = -1;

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
	int transferred;
	int ret;

	if (!usb || !usb->handle || !data)
		return CARLINKIT_ERR_INVALID_PARAM;

	ret = libusb_bulk_transfer(usb->handle, usb->ep_in, data, len,
				   &transferred, timeout_ms);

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
 */
int carlinkit_usb_write_locked(struct carlinkit_usb *usb, const uint8_t *data,
			       size_t len, int timeout_ms)
{
	int transferred;
	int ret;

	if (!usb || !usb->handle || !data)
		return CARLINKIT_ERR_INVALID_PARAM;

	ret = libusb_bulk_transfer(usb->handle, usb->ep_out, (uint8_t *)data,
				   len, &transferred, timeout_ms);

	if (ret < 0) {
		log_error("USB write error: %s", libusb_strerror(ret));
		return map_libusb_error(ret);
	}

	if (transferred != (int)len) {
		log_warn("short write: %d/%zu", transferred, len);
		return CARLINKIT_ERR_IO;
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
