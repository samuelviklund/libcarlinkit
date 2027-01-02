/* SPDX-License-Identifier: MIT */
/*
 * Fake libusb with a single Carlinkit dongle
 *
 * Defined in the test executable, so these take the place of the real libusb
 * functions.  Reads return queued data, and writes succeed unless a
 * test asks for something else.
 */

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libusb-1.0/libusb.h>

#include "fake_usb.h"
#include "internal.h"

#define MAX_CHUNKS	   64
#define PACKET_SIZE	   512
#define MAX_HANDLES	   256
#define MAX_HOTPLUG_EVENTS 8
#define WRITE_US	   2000
#define RELEASE_US	   10000
#define WRITE_KEPT	   256
#define MAX_WRITES	   256

struct libusb_device {
	int unused;
};

/* Handles are never reused, so use after close is always detected */
struct libusb_device_handle {
	atomic_bool open;
	atomic_int in_use;
};

struct chunk {
	unsigned char *data;
	size_t len;
	size_t pos;
	unsigned int delay_ms;
};

/* A ring: chunk_head and chunk_tail count up, and a chunk's slot is its
 * number modulo MAX_CHUNKS */
static struct chunk chunks[MAX_CHUNKS];
static size_t chunk_head;
static size_t chunk_tail;
static pthread_mutex_t chunk_lock = PTHREAD_MUTEX_INITIALIZER;

/* The start of each write since the device was opened, and its whole length */
static struct {
	unsigned char data[WRITE_KEPT];
	size_t len;
} writes[MAX_WRITES];
static size_t write_count;
static pthread_mutex_t write_lock = PTHREAD_MUTEX_INITIALIZER;

static struct libusb_device device;
static struct libusb_device_handle handles[MAX_HANDLES];
static atomic_int handle_count;
static atomic_bool unplugged;
/* The error the next write ends in after half its data, or 0 */
static atomic_int break_next_write;
static atomic_int write_timeouts;
static atomic_int read_stalls;
static atomic_bool halted;
static atomic_int drop_ms; /* set until the next reset */
static atomic_int gone_ms; /* set from the reset until the failed open */
static _Atomic uint64_t gone_until;
static _Atomic uint64_t closed_at; /* the last close, or 0 */
static atomic_int reset_after_close_ms = -1;
static atomic_int misuse;
static atomic_int hotplug_count;
static libusb_hotplug_callback_fn hotplug_fn;
/* Events not yet handed over: the address of a device, negative if it left */
static int hotplug_events[MAX_HOTPLUG_EVENTS];
static size_t hotplug_event_count;
static pthread_mutex_t hotplug_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int address = 1;		/* changes when the device returns */
static _Thread_local int event_address; /* of the event being handed over */
static atomic_bool removed;
static atomic_bool stay_on_bus;
static atomic_bool one_event;
static atomic_int hotplug_dispatched;
static atomic_bool hold_reset;
static atomic_bool in_reset;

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

static const struct libusb_endpoint_descriptor endpoint_in[] = {
	{ .bEndpointAddress = 0x81, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
};
static const struct libusb_endpoint_descriptor endpoint_out[] = {
	{ .bEndpointAddress = 0x01, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
};
static const struct libusb_endpoint_descriptor endpoints_later[] = {
	{ .bEndpointAddress = 0x82, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
	{ .bEndpointAddress = 0x02, .bmAttributes = LIBUSB_TRANSFER_TYPE_BULK },
};
static const struct libusb_interface_descriptor altsetting_in = {
	.bNumEndpoints = 1,
	.endpoint = endpoint_in,
};
static const struct libusb_interface_descriptor altsetting_out = {
	.bInterfaceNumber = 1,
	.bNumEndpoints = 1,
	.endpoint = endpoint_out,
};
static const struct libusb_interface_descriptor altsetting_later = {
	.bInterfaceNumber = 1,
	.bNumEndpoints = 2,
	.endpoint = endpoints_later,
};
static const struct libusb_interface interfaces_split[] = {
	{ .altsetting = &altsetting_in, .num_altsetting = 1 },
	{ .altsetting = &altsetting_out, .num_altsetting = 1 },
};
static const struct libusb_interface interfaces_later[] = {
	{ .altsetting = &altsetting_in, .num_altsetting = 1 },
	{ .altsetting = &altsetting_later, .num_altsetting = 1 },
};

void fake_usb_set_interfaces(enum fake_usb_interfaces interfaces)
{
	switch (interfaces) {
	case FAKE_USB_ONE_INTERFACE:
		config_desc.bNumInterfaces = 1;
		config_desc.interface = &interface;
		break;
	case FAKE_USB_SPLIT_ENDPOINTS:
		config_desc.bNumInterfaces = 2;
		config_desc.interface = interfaces_split;
		break;
	case FAKE_USB_LATER_INTERFACE:
		config_desc.bNumInterfaces = 2;
		config_desc.interface = interfaces_later;
		break;
	}
}

void fake_usb_unplug(void)
{
	atomic_store(&unplugged, true);
}

void fake_usb_drop_after_reset(int ms)
{
	atomic_store(&drop_ms, ms);
}

void fake_usb_break_next_write(void)
{
	atomic_store(&break_next_write, LIBUSB_ERROR_TIMEOUT);
}

void fake_usb_fail_next_write(void)
{
	atomic_store(&break_next_write, LIBUSB_ERROR_IO);
}

void fake_usb_time_out_writes(int count)
{
	atomic_store(&write_timeouts, count);
}

void fake_usb_stall_reads(int count)
{
	atomic_store(&read_stalls, count);
}

/* Copy the write at index i, with the lock held */
static size_t copy_write(size_t i, void *data, size_t size)
{
	memcpy(data, writes[i].data, MIN(MIN(writes[i].len, size), WRITE_KEPT));

	return writes[i].len;
}

size_t fake_usb_last_write(void *data, size_t size)
{
	size_t len = 0;

	pthread_mutex_lock(&write_lock);
	if (write_count > 0)
		len = copy_write((write_count - 1) % MAX_WRITES, data, size);
	pthread_mutex_unlock(&write_lock);

	return len;
}

size_t fake_usb_write_count(void)
{
	size_t count;

	pthread_mutex_lock(&write_lock);
	count = write_count;
	pthread_mutex_unlock(&write_lock);

	return count;
}

size_t fake_usb_write_at(size_t index, void *data, size_t size)
{
	size_t len = 0;

	pthread_mutex_lock(&write_lock);
	if (index < write_count && write_count - index <= MAX_WRITES)
		len = copy_write(index % MAX_WRITES, data, size);
	pthread_mutex_unlock(&write_lock);

	return len;
}

/* The last write of a message of this type; path picks among file messages */
static size_t find_write(uint32_t type, const char *path, void *data,
			 size_t size)
{
	size_t path_at = sizeof(struct carlinkit_header) + sizeof(uint32_t);
	struct carlinkit_header hdr;
	size_t len = 0;
	size_t i;

	pthread_mutex_lock(&write_lock);
	for (i = MIN(write_count, MAX_WRITES); i > 0 && len == 0; i--) {
		size_t slot =
			(write_count - MIN(write_count, MAX_WRITES) + i - 1) %
			MAX_WRITES;

		if (writes[slot].len < sizeof(hdr))
			continue;
		memcpy(&hdr, writes[slot].data, sizeof(hdr));
		if (carlinkit_get_magic(&hdr) != CARLINKIT_MAGIC ||
		    carlinkit_get_type(&hdr) != type)
			continue;
		if (path && (MIN(writes[slot].len, WRITE_KEPT) <=
				     path_at + strlen(path) ||
			     memcmp(writes[slot].data + path_at, path,
				    strlen(path) + 1) != 0))
			continue;
		len = copy_write(slot, data, size);
	}
	pthread_mutex_unlock(&write_lock);

	return len;
}

size_t fake_usb_find_write(uint32_t type, void *data, size_t size)
{
	return find_write(type, NULL, data, size);
}

size_t fake_usb_find_file(const char *path, void *data, size_t size)
{
	return find_write(CARLINKIT_WIRE_FILE, path, data, size);
}

int fake_usb_open_count(void)
{
	return atomic_load(&handle_count);
}

int fake_usb_handle_misuse(void)
{
	return atomic_load(&misuse);
}

void fake_usb_hotplug_event(bool arrived)
{
	pthread_mutex_lock(&hotplug_lock);
	if (hotplug_event_count < MAX_HOTPLUG_EVENTS)
		hotplug_events[hotplug_event_count++] =
			arrived ? atomic_fetch_add(&address, 1) + 1 :
				  -atomic_load(&address);
	pthread_mutex_unlock(&hotplug_lock);
}

void fake_usb_remove(bool remove)
{
	if (atomic_exchange(&removed, remove) != remove &&
	    atomic_load(&hotplug_count) > 0)
		fake_usb_hotplug_event(!remove);
}

void fake_usb_stay_on_bus(bool stay)
{
	atomic_store(&stay_on_bus, stay);
}

void fake_usb_hotplug_one_event(bool one)
{
	atomic_store(&one_event, one);
}

int fake_usb_hotplug_dispatched(void)
{
	return atomic_load(&hotplug_dispatched);
}

int fake_usb_reset_after_close_ms(void)
{
	return atomic_load(&reset_after_close_ms);
}

void fake_usb_hold_reset(bool hold)
{
	atomic_store(&hold_reset, hold);
}

bool fake_usb_in_reset(void)
{
	return atomic_load(&in_reset);
}

int fake_usb_hotplug_count(void)
{
	return atomic_load(&hotplug_count);
}

bool fake_usb_try_queue_read(const void *data, size_t len,
			     unsigned int delay_ms)
{
	struct chunk *chunk;

	pthread_mutex_lock(&chunk_lock);
	if (chunk_tail - chunk_head == MAX_CHUNKS) {
		pthread_mutex_unlock(&chunk_lock);
		return false;
	}
	chunk = &chunks[chunk_tail % MAX_CHUNKS];
	chunk->data = malloc(len);
	if (!chunk->data)
		abort();
	memcpy(chunk->data, data, len);
	chunk->len = len;
	chunk->pos = 0;
	chunk->delay_ms = delay_ms;
	chunk_tail++;
	pthread_mutex_unlock(&chunk_lock);

	return true;
}

void fake_usb_queue_read(const void *data, size_t len, unsigned int delay_ms)
{
	if (!fake_usb_try_queue_read(data, len, delay_ms))
		abort();
}

static void discard_reads(void)
{
	pthread_mutex_lock(&chunk_lock);
	while (chunk_head < chunk_tail)
		free(chunks[chunk_head++ % MAX_CHUNKS].data);
	chunk_head = 0;
	chunk_tail = 0;
	pthread_mutex_unlock(&chunk_lock);
}

/*
 * Bulk IN semantics: a request completes on a short packet or when it is full.
 * Otherwise it waits for more data and may time out with a partial result.  A
 * packet that does not fit in the rest of the request is an overflow.
 */
static int read_chunks(unsigned char *data, size_t length, int *transferred,
		       unsigned int timeout)
{
	unsigned int waited_ms = 0;
	struct chunk *chunk;
	size_t done = 0;
	size_t packet;
	int ret = 1;

	while (ret > 0) {
		pthread_mutex_lock(&chunk_lock);
		chunk = &chunks[chunk_head % MAX_CHUNKS];
		if (chunk_head == chunk_tail || chunk->delay_ms > 0) {
			if (chunk_head != chunk_tail)
				chunk->delay_ms--;
			pthread_mutex_unlock(&chunk_lock);
			if (waited_ms++ >= timeout)
				ret = LIBUSB_ERROR_TIMEOUT;
			else
				usleep(1000);
			continue;
		}

		packet = chunk->len - chunk->pos;
		if (packet > PACKET_SIZE)
			packet = PACKET_SIZE;
		if (packet > length - done) {
			ret = LIBUSB_ERROR_OVERFLOW;
		} else {
			memcpy(data + done, chunk->data + chunk->pos, packet);
			chunk->pos += packet;
			done += packet;
			if (packet < PACKET_SIZE || done == length)
				ret = 0;
		}
		if (chunk->pos == chunk->len) {
			free(chunk->data);
			chunk_head++;
		}
		pthread_mutex_unlock(&chunk_lock);
	}

	*transferred = (int)done;
	return ret;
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
	pthread_mutex_lock(&hotplug_lock);
	hotplug_event_count = 0;
	pthread_mutex_unlock(&hotplug_lock);
	hotplug_fn = cb_fn;
	if ((flags & LIBUSB_HOTPLUG_ENUMERATE) && !atomic_load(&removed))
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

int libusb_handle_events_timeout_completed(libusb_context *ctx,
					   struct timeval *tv, int *completed)
{
	int events[MAX_HOTPLUG_EVENTS];
	size_t count, i;

	pthread_mutex_lock(&hotplug_lock);
	count = hotplug_event_count;
	if (count > 1 && atomic_load(&one_event))
		count = 1;
	memcpy(events, hotplug_events, count * sizeof(events[0]));
	hotplug_event_count -= count;
	memmove(hotplug_events, hotplug_events + count,
		hotplug_event_count * sizeof(events[0]));
	pthread_mutex_unlock(&hotplug_lock);

	for (i = 0; i < count; i++) {
		event_address = abs(events[i]);
		hotplug_fn(ctx, &device,
			   events[i] > 0 ? LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED :
					   LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT,
			   NULL);
		event_address = 0;
		atomic_fetch_add(&hotplug_dispatched, 1);
	}
	if (count == 0)
		usleep(1000);

	return 0;
}

uint8_t libusb_get_bus_number(libusb_device *dev)
{
	return 1;
}

/* The address a device has, or had when the event being handed over came */
uint8_t libusb_get_device_address(libusb_device *dev)
{
	return (uint8_t)(event_address ? event_address : atomic_load(&address));
}

ssize_t libusb_get_device_list(libusb_context *ctx, libusb_device ***list)
{
	*list = calloc(2, sizeof(**list));
	if (!*list)
		return LIBUSB_ERROR_NO_MEM;
	if (carlinkit_get_time_ms() < atomic_load(&gone_until) ||
	    atomic_load(&removed))
		return 0;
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
	int gone = atomic_exchange(&gone_ms, 0);
	int i;

	if (gone > 0) {
		atomic_store(&gone_until,
			     carlinkit_get_time_ms() + (uint64_t)gone);
		return LIBUSB_ERROR_NO_DEVICE;
	}

	i = atomic_fetch_add(&handle_count, 1);
	if (i >= MAX_HANDLES)
		return LIBUSB_ERROR_NO_MEM;
	discard_reads();
	pthread_mutex_lock(&write_lock);
	write_count = 0;
	pthread_mutex_unlock(&write_lock);
	atomic_store(&unplugged, false);
	atomic_store(&break_next_write, 0);
	atomic_store(&write_timeouts, 0);
	atomic_store(&read_stalls, 0);
	atomic_store(&handles[i].open, true);
	*handle = &handles[i];
	return 0;
}

void libusb_close(libusb_device_handle *handle)
{
	if (!atomic_exchange(&handle->open, false) ||
	    atomic_load(&handle->in_use) > 0)
		atomic_fetch_add(&misuse, 1);
	atomic_store(&closed_at, carlinkit_get_time_ms());
}

int libusb_reset_device(libusb_device_handle *handle)
{
	uint64_t closed = atomic_load(&closed_at);

	atomic_store(&reset_after_close_ms,
		     closed ? (int)(carlinkit_get_time_ms() - closed) : -1);
	atomic_store(&in_reset, true);
	while (atomic_load(&hold_reset))
		usleep(1000);
	atomic_store(&in_reset, false);

	/* Removed meanwhile, it does not return */
	if (atomic_load(&removed))
		return LIBUSB_ERROR_NOT_FOUND;

	/* It leaves the bus and returns with a new address, unless told to
	 * stay */
	if (!atomic_load(&stay_on_bus)) {
		if (atomic_load(&hotplug_count) > 0) {
			fake_usb_hotplug_event(false);
			fake_usb_hotplug_event(true);
		} else {
			atomic_fetch_add(&address, 1);
		}
	}

	atomic_store(&gone_ms, atomic_exchange(&drop_ms, 0));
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
	atomic_store(&halted, false);
	return 0;
}

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	int ret = 0;

	atomic_fetch_add(&handle->in_use, 1);
	if (atomic_load(&unplugged)) {
		ret = LIBUSB_ERROR_NO_DEVICE;
	} else if (endpoint & LIBUSB_ENDPOINT_IN) {
		if (atomic_load(&read_stalls) > 0) {
			atomic_fetch_sub(&read_stalls, 1);
			atomic_store(&halted, true);
		}
		if (atomic_load(&halted))
			ret = LIBUSB_ERROR_PIPE;
		else
			ret = read_chunks(data, (size_t)length, transferred,
					  timeout);
	} else if (atomic_load(&write_timeouts) > 0) {
		atomic_fetch_sub(&write_timeouts, 1);
		usleep(timeout * 1000);
		ret = LIBUSB_ERROR_TIMEOUT;
	} else {
		usleep(WRITE_US);
		pthread_mutex_lock(&write_lock);
		writes[write_count % MAX_WRITES].len = (size_t)length;
		memcpy(writes[write_count % MAX_WRITES].data, data,
		       MIN((size_t)length, WRITE_KEPT));
		write_count++;
		pthread_mutex_unlock(&write_lock);
		*transferred = length;
		ret = atomic_exchange(&break_next_write, 0);
		if (ret)
			*transferred = length / 2;
	}
	if (!atomic_load(&handle->open))
		atomic_fetch_add(&misuse, 1);
	atomic_fetch_sub(&handle->in_use, 1);

	return ret;
}
