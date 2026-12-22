/* SPDX-License-Identifier: MIT */
/*
 * Fake libusb with a single Carlinkit dongle
 *
 * Defined in the test executable, so these take the place of the real libusb
 * functions.  Reads always time out and writes always succeed.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libusb-1.0/libusb.h>

#include "fake_usb.h"
#include "protocol.h"

#define MAX_HANDLES 64
#define WRITE_US    2000
#define RELEASE_US  10000

struct libusb_device {
	int unused;
};

/* Handles are never reused, so use after close is always detected */
struct libusb_device_handle {
	atomic_bool open;
	atomic_int in_use;
};

static struct libusb_device device;
static struct libusb_device_handle handles[MAX_HANDLES];
static atomic_int handle_count;
static atomic_int misuse;
static atomic_int hotplug_count;

static const struct libusb_endpoint_descriptor endpoints[] = {
	{ .bEndpointAddress = 0x81, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
	{ .bEndpointAddress = 0x01, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
};
static const struct libusb_interface_descriptor altsetting = {
	.bNumEndpoints = 2,
	.endpoint = endpoints,
};
static const struct libusb_interface interface = {
	.altsetting = &altsetting,
	.num_altsetting = 1,
};
static struct libusb_config_descriptor config_desc = {
	.bNumInterfaces = 1,
	.interface = &interface,
};

int fake_usb_handle_misuse(void)
{
	return atomic_load(&misuse);
}

int fake_usb_hotplug_count(void)
{
	return atomic_load(&hotplug_count);
}

int libusb_init(libusb_context **ctx)
{
	/* Opaque to the library; only needs to be non-NULL */
	*ctx = (libusb_context *)&device;
	return 0;
}

void libusb_exit(libusb_context *ctx)
{
}

const char *libusb_strerror(int errcode)
{
	return "fake libusb error";
}

int libusb_has_capability(uint32_t capability)
{
	return 1;
}

/* Like libusb, reports present devices before returning */
int libusb_hotplug_register_callback(libusb_context *ctx, int events, int flags,
				     int vendor_id, int product_id,
				     int dev_class,
				     libusb_hotplug_callback_fn cb_fn,
				     void *user_data,
				     libusb_hotplug_callback_handle *handle)
{
	atomic_fetch_add(&hotplug_count, 1);
	if (flags & LIBUSB_HOTPLUG_ENUMERATE)
		cb_fn(ctx, &device, LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED,
		      user_data);
	*handle = 1;
	return LIBUSB_SUCCESS;
}

void libusb_hotplug_deregister_callback(libusb_context *ctx,
					libusb_hotplug_callback_handle handle)
{
	atomic_fetch_sub(&hotplug_count, 1);
}

ssize_t libusb_get_device_list(libusb_context *ctx, libusb_device ***list)
{
	*list = calloc(2, sizeof(**list));
	if (!*list)
		return LIBUSB_ERROR_NO_MEM;
	(*list)[0] = &device;
	return 1;
}

void libusb_free_device_list(libusb_device **list, int unref_devices)
{
	free(list);
}

int libusb_get_device_descriptor(libusb_device *dev,
				 struct libusb_device_descriptor *desc)
{
	memset(desc, 0, sizeof(*desc));
	desc->idVendor = CARLINKIT_USB_VENDOR_ID;
	desc->idProduct = CARLINKIT_USB_PRODUCT_ID_MIN;
	return 0;
}

int libusb_get_active_config_descriptor(
	libusb_device *dev, struct libusb_config_descriptor **config)
{
	*config = &config_desc;
	return 0;
}

void libusb_free_config_descriptor(struct libusb_config_descriptor *config)
{
}

libusb_device *libusb_ref_device(libusb_device *dev)
{
	return dev;
}

void libusb_unref_device(libusb_device *dev)
{
}

libusb_device *libusb_get_device(libusb_device_handle *handle)
{
	return &device;
}

int libusb_open(libusb_device *dev, libusb_device_handle **handle)
{
	int i = atomic_fetch_add(&handle_count, 1);

	if (i >= MAX_HANDLES)
		return LIBUSB_ERROR_NO_MEM;
	atomic_store(&handles[i].open, true);
	*handle = &handles[i];
	return 0;
}

void libusb_close(libusb_device_handle *handle)
{
	if (!atomic_exchange(&handle->open, false) ||
	    atomic_load(&handle->in_use) > 0)
		atomic_fetch_add(&misuse, 1);
}

int libusb_reset_device(libusb_device_handle *handle)
{
	return 0;
}

int libusb_kernel_driver_active(libusb_device_handle *handle, int iface)
{
	return 0;
}

int libusb_detach_kernel_driver(libusb_device_handle *handle, int iface)
{
	return 0;
}

int libusb_claim_interface(libusb_device_handle *handle, int iface)
{
	return 0;
}

/* Slow enough for a sender to get in before the close that follows */
int libusb_release_interface(libusb_device_handle *handle, int iface)
{
	usleep(RELEASE_US);
	return 0;
}

int libusb_clear_halt(libusb_device_handle *handle, unsigned char endpoint)
{
	return 0;
}

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	bool in = endpoint & LIBUSB_ENDPOINT_IN;

	atomic_fetch_add(&handle->in_use, 1);
	usleep(in ? timeout * 1000 : WRITE_US);
	if (!atomic_load(&handle->open))
		atomic_fetch_add(&misuse, 1);
	atomic_fetch_sub(&handle->in_use, 1);

	*transferred = in ? 0 : length;
	return in ? LIBUSB_ERROR_TIMEOUT : 0;
}
