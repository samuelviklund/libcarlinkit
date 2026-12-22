/* SPDX-License-Identifier: MIT */
/*
 * Fake libusb with a single Carlinkit dongle, for tests that need a connection
 */

#ifndef CARLINKIT_FAKE_USB_H
#define CARLINKIT_FAKE_USB_H

/* Number of times a handle was closed while in use, or used after close */
int fake_usb_handle_misuse(void);

/* Number of hotplug callbacks currently registered */
int fake_usb_hotplug_count(void);

#endif /* CARLINKIT_FAKE_USB_H */
