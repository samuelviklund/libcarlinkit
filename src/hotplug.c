/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Hotplug detection
 *
 * libusb only reports hotplug events while some thread handles its events, so
 * a watcher thread does that while a callback is registered.  It also makes the
 * callbacks: libusb may report events on any thread that is in a transfer, and
 * from within its event handling, where the application could not connect.
 */

#include <stdlib.h>
#include <sys/time.h>

#include "internal.h"

#define EVENT_WAIT_US 100000

struct watcher {
	pthread_t thread;
	atomic_bool stop;
	bool detached; /* only used by the watcher thread itself */
	bool reported; /* what the application was last told, likewise */
	libusb_context *usb_ctx;
	libusb_hotplug_callback_handle handle;
	carlinkit_hotplug_cb callback;
	void *user;
};

static struct watcher *g_watcher; /* protected by g_init_lock */

/* Whether a dongle is attached, going by the latest event */
static atomic_bool g_present;

atomic_int g_hotplug_suppress;

/*
 * libusb hotplug callback
 */
static int on_event(libusb_context *ctx, libusb_device *dev,
		    libusb_hotplug_event event, void *user_data)
{
	atomic_store(&g_present, event == LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED);

	return 0;
}

/*
 * Whether there is a change to tell the application of.  The reset in
 * carlinkit_usb_open() makes the dongle leave and return, which is not for
 * the application to know about: nothing is told while it runs, and after it
 * only if the dongle did not return.
 */
static bool next_change(struct watcher *w, bool *connected)
{
	if (atomic_load(&g_hotplug_suppress) > 0)
		return false;

	*connected = atomic_load(&g_present);
	if (*connected == w->reported)
		return false;

	w->reported = *connected;
	return true;
}

static void *watcher_thread(void *arg)
{
	struct watcher *w = arg;
	struct timeval tv;
	bool connected;

	while (!atomic_load(&w->stop)) {
		while (!atomic_load(&w->stop) && next_change(w, &connected)) {
			log_info("hotplug event: %s",
				 connected ? "connected" : "disconnected");
			w->callback(connected, w->user);
		}

		/* The callback may have shut the library down */
		if (atomic_load(&w->stop))
			break;

		tv.tv_sec = 0;
		tv.tv_usec = EVENT_WAIT_US;
		libusb_handle_events_timeout_completed(w->usb_ctx, &tv, NULL);
	}

	if (w->detached)
		free(w);

	return NULL;
}

/*
 * Stop reporting events (caller must hold g_init_lock).  The result must be
 * passed to carlinkit_hotplug_finish() after releasing the lock.
 */
struct watcher *carlinkit_hotplug_stop_locked(void)
{
	struct watcher *w = g_watcher;

	if (!w)
		return NULL;

	g_watcher = NULL;
	libusb_hotplug_deregister_callback(w->usb_ctx, w->handle);

	/* From the callback: the thread cannot join itself, so it cleans up
	 * after the callback returns */
	if (pthread_equal(pthread_self(), w->thread)) {
		pthread_detach(w->thread);
		w->detached = true;
		atomic_store(&w->stop, true);
		return NULL;
	}

	atomic_store(&w->stop, true);

	return w;
}

/*
 * Wait for the watcher thread, including a callback in progress
 */
void carlinkit_hotplug_finish(struct watcher *w)
{
	if (!w)
		return;

	pthread_join(w->thread, NULL);
	free(w);
	log_info("hotplug callback unregistered");
}

/*
 * Hotplug registration
 */
int carlinkit_hotplug_register(carlinkit_hotplug_cb callback, void *user)
{
	struct watcher *w;
	int ret;

	if (!callback)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG)) {
		log_warn("hotplug not supported on this platform");
		return CARLINKIT_ERR_USB;
	}

	w = calloc(1, sizeof(*w));
	if (!w)
		return CARLINKIT_ERR_NOMEM;
	w->callback = callback;
	w->user = user;

	pthread_mutex_lock(&g_init_lock);

	if (!g_usb_ctx) {
		ret = CARLINKIT_ERR_NOT_CONNECTED;
		goto err_free;
	}

	if (g_watcher) {
		ret = CARLINKIT_ERR_BUSY;
		goto err_free;
	}

	atomic_store(&g_present, false);

	w->usb_ctx = g_usb_ctx;
	ret = libusb_hotplug_register_callback(
		w->usb_ctx,
		LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED |
			LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT,
		LIBUSB_HOTPLUG_ENUMERATE, CARLINKIT_USB_VENDOR_ID,
		LIBUSB_HOTPLUG_MATCH_ANY, LIBUSB_HOTPLUG_MATCH_ANY, on_event,
		NULL, &w->handle);
	if (ret != LIBUSB_SUCCESS) {
		log_error("hotplug registration failed: %s",
			  libusb_strerror(ret));
		ret = CARLINKIT_ERR_USB;
		goto err_free;
	}

	ret = pthread_create(&w->thread, NULL, watcher_thread, w);
	if (ret != 0) {
		log_error("failed to create hotplug thread: %s",
			  carlinkit_strerror(-ret));
		libusb_hotplug_deregister_callback(w->usb_ctx, w->handle);
		ret = CARLINKIT_ERR_THREAD;
		goto err_free;
	}

	g_watcher = w;
	pthread_mutex_unlock(&g_init_lock);

	log_info("hotplug callback registered");
	return CARLINKIT_OK;

err_free:
	pthread_mutex_unlock(&g_init_lock);
	free(w);
	return ret;
}

/*
 * Hotplug unregistration
 */
void carlinkit_hotplug_unregister(void)
{
	struct watcher *w;

	pthread_mutex_lock(&g_init_lock);
	w = carlinkit_hotplug_stop_locked();
	pthread_mutex_unlock(&g_init_lock);

	carlinkit_hotplug_finish(w);
}
