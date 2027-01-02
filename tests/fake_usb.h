/* SPDX-License-Identifier: MIT */
/*
 * Fake libusb with a single Carlinkit dongle, for tests that need a connection
 */

#ifndef CARLINKIT_FAKE_USB_H
#define CARLINKIT_FAKE_USB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Queue one device-side IN transfer, which becomes available delay_ms after
 * the previous one was read.  Opening a device discards queued transfers.
 */
void fake_usb_queue_read(const void *data, size_t len, unsigned int delay_ms);

/*
 * The same, but returns false when as many transfers wait to be read as the
 * device holds, where fake_usb_queue_read() ends the program
 */
bool fake_usb_try_queue_read(const void *data, size_t len,
			     unsigned int delay_ms);

/* Fail reads and writes with "no device" until the device is opened again */
void fake_usb_unplug(void);

/*
 * After the next reset, let the device be listed but fail to open, and then
 * leave the bus for gone_ms
 */
void fake_usb_drop_after_reset(int gone_ms);

/* Let the next write time out after sending part of its data */
void fake_usb_break_next_write(void);

/* Let the next write fail with an I/O error after sending part of its data */
void fake_usb_fail_next_write(void);

/* Let the next writes time out without sending any of their data */
void fake_usb_time_out_writes(int count);

/* Fail the next reads with a stalled endpoint, each until it is cleared */
void fake_usb_stall_reads(int count);

/*
 * Copy up to size bytes of the last write to data.  Returns the length of
 * that write.
 */
size_t fake_usb_last_write(void *data, size_t size);

/*
 * The same for the last write since the device was opened that starts with
 * the header of a message of this type.  Returns 0 if there is none.
 */
size_t fake_usb_find_write(uint32_t type, void *data, size_t size);

/* The number of writes since the device was opened */
size_t fake_usb_write_count(void);

/* The same for the write with this number, counted from 0 */
size_t fake_usb_write_at(size_t index, void *data, size_t size);

/* The same for the last message that writes the file with this path */
size_t fake_usb_find_file(const char *path, void *data, size_t size);

/* What the device's interfaces look like; the first is the default */
enum fake_usb_interfaces {
	FAKE_USB_ONE_INTERFACE,	  /* interface 0 with both bulk endpoints */
	FAKE_USB_SPLIT_ENDPOINTS, /* IN on interface 0, OUT on interface 1 */
	FAKE_USB_LATER_INTERFACE, /* IN on interface 0, both on interface 1 */
};

void fake_usb_set_interfaces(enum fake_usb_interfaces interfaces);

/* Number of times the device was opened */
int fake_usb_open_count(void);

/* Number of times a handle was closed while in use, or used after close */
int fake_usb_handle_misuse(void);

/* Report the device as left, or as arrived with a new address, to the thread
 * that handles events */
void fake_usb_hotplug_event(bool arrived);

/* Number of such events the library has been handed and has returned from */
int fake_usb_hotplug_dispatched(void);

/* Take the device off the bus, or put it back, and report that to a hotplug
 * callback.  Removed, it is not found, and a reset does not bring it back. */
void fake_usb_remove(bool remove);

/* Have a reset leave the device on the bus, with the address it had */
void fake_usb_stay_on_bus(bool stay);

/* Hand the library one hotplug event per call, not all that are waiting */
void fake_usb_hotplug_one_event(bool one);

/* Keep the device in its reset for as long as this is set.  A reset makes the
 * device leave and return with a new address, which a hotplug callback is
 * told. */
void fake_usb_hold_reset(bool hold);

/* How long after the close before it the last reset came, or -1 if no handle
 * had been closed */
int fake_usb_reset_after_close_ms(void);

/* Whether a reset is in progress */
bool fake_usb_in_reset(void);

/* Number of hotplug callbacks currently registered */
int fake_usb_hotplug_count(void);

#endif /* CARLINKIT_FAKE_USB_H */
