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
#include <string.h>
#include <sys/time.h>

#include "internal.h"

#define EVENT_WAIT_US 100000
#define MAX_EVENTS    16

/* How long an event of a reset is still expected after the reset is over */
#define RESET_EVENT_MS 10000

struct watcher {
	pthread_t thread;
	atomic_bool stop;
	bool detached; /* only used by the watcher thread itself */
	int reported;  /* what the application was last told, or -1; likewise */
	libusb_context *usb_ctx;
	libusb_hotplug_callback_handle handle;
	carlinkit_hotplug_cb callback;
	void *user;
};

static struct watcher *g_watcher; /* protected by g_init_lock */

/* Events not yet delivered, and the reset below; protected by g_event_lock */
static bool g_events[MAX_EVENTS];
static size_t g_event_count;
static pthread_mutex_t g_event_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * The reset in carlinkit_usb_open().  A dongle that restarts for it leaves the
 * bus and returns with a new address, which is not for the application to
 * know about.  The two events are told from others by the device they are
 * about, as they may be handled long after the reset is over.  One reset is
 * followed at a time.
 */
static struct {
	int running;
	bool left;	     /* the device that was reset has left */
	bool returned;	     /* and a device has arrived since */
	unsigned int before; /* the device that was reset */
	unsigned int after;  /* the device that was opened after it */
	unsigned int arrived;
	bool expect_left;    /* before has yet to leave */
	bool expect_arrived; /* after has yet to arrive */
	uint64_t expect_until;
} g_reset;

static unsigned int device_id(libusb_device *dev)
{
	return (unsigned int)libusb_get_bus_number(dev) << 8 |
	       libusb_get_device_address(dev);
}

/* Caller must hold g_event_lock */
static void push_event(bool arrived)
{
	if (g_event_count == MAX_EVENTS) {
		g_event_count--;
		memmove(g_events, g_events + 1,
			g_event_count * sizeof(g_events[0]));
	}
	g_events[g_event_count++] = arrived;
}

/*
 * Whether an event belongs to the reset and is not to be reported (caller
 * must hold g_event_lock)
 */
static bool reset_event(unsigned int id, bool arrived)
{
	bool expected = g_reset.running > 0 ||
			carlinkit_get_time_ms() < g_reset.expect_until;

	if (!arrived) {
		if (!expected || !g_reset.expect_left || id != g_reset.before)
			return false;
		g_reset.expect_left = false;
		g_reset.left = true;
		g_reset.returned = false;
		return true;
	}

	/* During the reset any arrival is taken for the dongle's; what is
	 * there at its end is reported then */
	if (g_reset.running > 0) {
		g_reset.returned = true;
		g_reset.arrived = id;
		return true;
	}

	if (!expected || !g_reset.expect_arrived || id != g_reset.after)
		return false;
	g_reset.expect_arrived = false;
	return true;
}

/*
 * libusb hotplug callback
 */
static int on_event(libusb_context *ctx, libusb_device *dev,
		    libusb_hotplug_event event, void *user_data)
{
	bool arrived = event == LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED;

	pthread_mutex_lock(&g_event_lock);
	if (!reset_event(device_id(dev), arrived))
		push_event(arrived);
	pthread_mutex_unlock(&g_event_lock);

	return 0;
}

/*
 * A reset of dev begins
 */
void carlinkit_hotplug_reset_begin(libusb_device *dev)
{
	pthread_mutex_lock(&g_event_lock);
	if (g_reset.running++ == 0) {
		g_reset.before = device_id(dev);
		g_reset.left = false;
		g_reset.returned = false;
		g_reset.expect_left = true;
		g_reset.expect_arrived = false;
	}
	pthread_mutex_unlock(&g_event_lock);
}

/*
 * The reset is over: dev is the device that was opened after it, or NULL if
 * none was.  What is known of the dongle now is reported, which the watcher
 * leaves out if the application was told the same before.
 */
void carlinkit_hotplug_reset_end(libusb_device *dev)
{
	pthread_mutex_lock(&g_event_lock);
	if (--g_reset.running > 0) {
		pthread_mutex_unlock(&g_event_lock);
		return;
	}

	g_reset.expect_until = carlinkit_get_time_ms() + RESET_EVENT_MS;
	if (dev) {
		g_reset.after = device_id(dev);
		if (g_reset.after == g_reset.before) {
			/* It stayed on the bus: if it leaves, it is gone */
			g_reset.expect_left = false;
		} else if (!g_reset.returned ||
			   g_reset.arrived != g_reset.after) {
			g_reset.expect_arrived = true;
		}
		push_event(true);
	} else {
		/* Nothing is open, so whatever the dongle does from here on
		 * is for the application to know */
		g_reset.expect_left = false;
		if (g_reset.left) {
			push_event(false);
			if (g_reset.returned)
				push_event(true);
		}
	}
	pthread_mutex_unlock(&g_event_lock);
}

/*
 * The next change to tell the application of, in the order the events came.
 * An event that says what the application was last told is left out.
 */
static bool next_change(struct watcher *w, bool *connected)
{
	bool found = false;

	pthread_mutex_lock(&g_event_lock);
	while (!found && g_event_count > 0) {
		*connected = g_events[0];
		g_event_count--;
		memmove(g_events, g_events + 1,
			g_event_count * sizeof(g_events[0]));
		found = (int)*connected != w->reported;
	}
	pthread_mutex_unlock(&g_event_lock);

	if (found)
		w->reported = *connected;

	return found;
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
	w->reported = -1;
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

	/* Events from before the registration are not delivered */
	pthread_mutex_lock(&g_event_lock);
	g_event_count = 0;
	g_reset.expect_left = g_reset.running > 0;
	g_reset.expect_arrived = false;
	pthread_mutex_unlock(&g_event_lock);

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
