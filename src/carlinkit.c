/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Main library implementation
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>

#include "internal.h"

/*
 * Global state
 */
libusb_context *g_usb_ctx;
libusb_hotplug_callback_handle g_hotplug_handle;
carlinkit_hotplug_cb g_hotplug_callback;
void *g_hotplug_user;
static bool g_hotplug_registering; /* protected by g_init_lock */
pthread_mutex_t g_init_lock = PTHREAD_MUTEX_INITIALIZER;
int g_init_count;

/* Hotplug suppression - ignore events until this time (ms) */
_Atomic uint64_t g_hotplug_suppress_until;

_Thread_local const struct carlinkit_ctx *g_current_ctx;

/* Logging state */
_Atomic enum carlinkit_log_level g_log_level = CARLINKIT_LOG_LEVEL;
carlinkit_log_cb g_log_callback;
void *g_log_user;
pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 * Error strings
 */
static const struct {
	int code;
	const char *msg;
} error_table[] = {
	{ CARLINKIT_OK, "Success" },
	{ CARLINKIT_ERR_NOMEM, "Out of memory" },
	{ CARLINKIT_ERR_INVALID_PARAM, "Invalid parameter" },
	{ CARLINKIT_ERR_NOT_FOUND, "Dongle not found" },
	{ CARLINKIT_ERR_BUSY, "Device busy" },
	{ CARLINKIT_ERR_TIMEOUT, "Operation timed out" },
	{ CARLINKIT_ERR_IO, "I/O error" },
	{ CARLINKIT_ERR_PROTOCOL, "Protocol error" },
	{ CARLINKIT_ERR_NOT_CONNECTED, "Not connected" },
	{ CARLINKIT_ERR_ALREADY_CONNECTED, "Already connected" },
	{ CARLINKIT_ERR_USB, "USB error" },
	{ CARLINKIT_ERR_ASSET_MISSING, "Asset file missing" },
	{ CARLINKIT_ERR_ASSET_READ, "Failed to read asset" },
	{ CARLINKIT_ERR_THREAD, "Thread error" },
	{ CARLINKIT_ERR_PIPE, "Pipe error" },
	{ CARLINKIT_ERR_INTERRUPTED, "Operation interrupted" },
	{ CARLINKIT_ERR_USB_DISCONNECTED, "USB device disconnected" },
	{ CARLINKIT_ERR_CONFIG, "Invalid configuration" },
};

/*
 * Get current time in milliseconds
 */
uint64_t carlinkit_get_time_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/*
 * Internal logging function
 */
void carlinkit_log_internal(enum carlinkit_log_level level, const char *func,
			    const char *fmt, ...)
{
	va_list ap;
	char message[1024];
	struct timespec ts;
	struct tm tm;
	const char *level_str;

	if (level > g_log_level)
		return;

	va_start(ap, fmt);
	vsnprintf(message, sizeof(message), fmt, ap);
	va_end(ap);

	carlinkit_log_cb cb;
	void *cb_user;

	/* Snapshot callback under lock to avoid use-after-free */
	pthread_mutex_lock(&g_log_lock);
	cb = g_log_callback;
	cb_user = g_log_user;
	pthread_mutex_unlock(&g_log_lock);

	if (cb) {
		cb(level, func, message, cb_user);
	} else {
		static const char *level_strings[] = {
			"NONE", "ERROR", "WARN", "INFO", "DEBUG", "TRACE"
		};
		level_str = (level <= CARLINKIT_LOG_TRACE) ?
				    level_strings[level] :
				    "?";

		clock_gettime(CLOCK_REALTIME, &ts);
		localtime_r(&ts.tv_sec, &tm);

		fprintf(stderr, "[%02d:%02d:%02d.%03ld] %5s %s: %s\n",
			tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000,
			level_str, func, message);
	}
}

/*
 * Set log level
 */
void carlinkit_set_log_level(enum carlinkit_log_level level)
{
	g_log_level = level;
}

/*
 * Get log level
 */
enum carlinkit_log_level carlinkit_get_log_level(void)
{
	return g_log_level;
}

/*
 * Set log callback
 */
void carlinkit_set_log_callback(carlinkit_log_cb callback, void *user)
{
	pthread_mutex_lock(&g_log_lock);
	g_log_callback = callback;
	g_log_user = user;
	pthread_mutex_unlock(&g_log_lock);
}

/*
 * Error string lookup
 */
const char *carlinkit_strerror(int error)
{
	size_t i;

	if (error >= 0)
		return "Success";

	/* Check for system errno (thread-safe) */
	if (error > -1000) {
		static _Thread_local char errbuf[128];

		return strerror_r(-error, errbuf, sizeof(errbuf));
	}

	/* Check library errors */
	for (i = 0; i < ARRAY_SIZE(error_table); i++) {
		if (error_table[i].code == error)
			return error_table[i].msg;
	}

	return "Unknown error";
}

/*
 * Version string
 */
#define STRINGIFY_(x) #x
#define STRINGIFY(x)  STRINGIFY_(x)

static const char version_string[] =
	STRINGIFY(CARLINKIT_VERSION_MAJOR) "." STRINGIFY(
		CARLINKIT_VERSION_MINOR) "." STRINGIFY(CARLINKIT_VERSION_PATCH);

const char *carlinkit_version(void)
{
	return version_string;
}

/*
 * Initialize configuration with defaults
 */
void carlinkit_config_init(struct carlinkit_config *config)
{
	if (!config)
		return;

	memset(config, 0, sizeof(*config));

	config->display.width = 800;
	config->display.height = 480;
	config->display.fps = 30;

	config->timeouts.usb_read_ms = CARLINKIT_DEFAULT_USB_READ_TIMEOUT;
	config->timeouts.usb_write_ms = CARLINKIT_DEFAULT_USB_WRITE_TIMEOUT;
	config->timeouts.connect_ms = CARLINKIT_DEFAULT_CONNECT_TIMEOUT;
	config->timeouts.heartbeat_ms = CARLINKIT_DEFAULT_HEARTBEAT_INTERVAL;
	config->timeouts.phone_ready_ms = CARLINKIT_DEFAULT_PHONE_READY_MS;

	config->box_name = NULL; /* Will use default "CarlinKit" */
	config->screen_dpi = 200;
	config->night_mode = false;
	config->left_hand_drive = true;
}

/*
 * Validate configuration
 */
int carlinkit_config_validate(const struct carlinkit_config *config)
{
	if (!config)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (config->display.width < CARLINKIT_MIN_WIDTH ||
	    config->display.width > CARLINKIT_MAX_WIDTH) {
		log_error("width must be %d-%d (got %u)", CARLINKIT_MIN_WIDTH,
			  CARLINKIT_MAX_WIDTH, config->display.width);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->display.height < CARLINKIT_MIN_HEIGHT ||
	    config->display.height > CARLINKIT_MAX_HEIGHT) {
		log_error("height must be %d-%d (got %u)", CARLINKIT_MIN_HEIGHT,
			  CARLINKIT_MAX_HEIGHT, config->display.height);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->display.fps < CARLINKIT_MIN_FPS ||
	    config->display.fps > CARLINKIT_MAX_FPS) {
		log_error("fps must be %d-%d (got %u)", CARLINKIT_MIN_FPS,
			  CARLINKIT_MAX_FPS, config->display.fps);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->timeouts.usb_read_ms <= 0)
		log_warn("usb_read_ms should be positive");

	if (config->timeouts.usb_write_ms <= 0)
		log_warn("usb_write_ms should be positive");

	if (config->box_name) {
		for (const char *p = config->box_name; *p; p++) {
			if (*p == '\n' || *p == '\r') {
				log_error(
					"box_name contains control characters");
				return CARLINKIT_ERR_CONFIG;
			}
		}
	}

	if (config->oem_icon.label) {
		for (const char *p = config->oem_icon.label; *p; p++) {
			if (*p == '\n' || *p == '\r') {
				log_error("oem_icon label contains control "
					  "characters");
				return CARLINKIT_ERR_CONFIG;
			}
		}
	}

	return CARLINKIT_OK;
}

/*
 * Hotplug callback wrapper
 */
static int hotplug_callback(libusb_context *ctx, libusb_device *dev,
			    libusb_hotplug_event event, void *user_data)
{
	carlinkit_hotplug_cb cb;
	void *cb_user;
	bool connected;
	uint64_t suppress_until;

	(void)ctx;
	(void)dev;
	(void)user_data;

	connected = (event == LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED);

	/* Ignore events caused by internal USB reset */
	suppress_until = atomic_load(&g_hotplug_suppress_until);
	if (suppress_until > 0 && carlinkit_get_time_ms() < suppress_until) {
		log_debug("hotplug event suppressed: %s",
			  connected ? "connected" : "disconnected");
		return 0;
	}

	log_info("hotplug event: %s", connected ? "connected" : "disconnected");

	/* Snapshot under lock to avoid racing with unregister */
	pthread_mutex_lock(&g_init_lock);
	cb = g_hotplug_callback;
	cb_user = g_hotplug_user;
	pthread_mutex_unlock(&g_init_lock);

	if (cb)
		cb(connected, cb_user);

	return 0;
}

/*
 * Library initialization
 */
int carlinkit_init(void)
{
	int ret;

	pthread_mutex_lock(&g_init_lock);

	if (g_init_count > 0) {
		g_init_count++;
		pthread_mutex_unlock(&g_init_lock);
		return CARLINKIT_OK;
	}

	ret = libusb_init(&g_usb_ctx);
	if (ret < 0) {
		log_error("libusb_init failed: %s", libusb_strerror(ret));
		pthread_mutex_unlock(&g_init_lock);
		return CARLINKIT_ERR_USB;
	}

	g_init_count = 1;
	g_hotplug_handle = 0;
	g_hotplug_callback = NULL;
	g_hotplug_user = NULL;

	log_info("library initialized, version %s", carlinkit_version());

	pthread_mutex_unlock(&g_init_lock);
	return CARLINKIT_OK;
}

/*
 * Internal hotplug unregistration (caller must hold g_init_lock)
 */
static void hotplug_unregister_unlocked(void)
{
	/* Cleared even without a handle: this tells a registration still in
	 * progress that it was cancelled from its own callback */
	g_hotplug_callback = NULL;
	g_hotplug_user = NULL;

	if (g_hotplug_handle && g_usb_ctx) {
		libusb_hotplug_deregister_callback(g_usb_ctx, g_hotplug_handle);
		g_hotplug_handle = 0;
		log_info("hotplug callback unregistered");
	}
}

/*
 * Library cleanup
 */
void carlinkit_exit(void)
{
	pthread_mutex_lock(&g_init_lock);

	if (g_init_count <= 0) {
		pthread_mutex_unlock(&g_init_lock);
		return;
	}

	g_init_count--;

	if (g_init_count == 0) {
		hotplug_unregister_unlocked();

		if (g_usb_ctx) {
			libusb_exit(g_usb_ctx);
			g_usb_ctx = NULL;
		}

		log_info("library shutdown");
	}

	pthread_mutex_unlock(&g_init_lock);
}

/*
 * Hotplug registration
 *
 * libusb reports devices that are already present by calling
 * hotplug_callback() from inside the registration call.  That takes
 * g_init_lock, so the lock must not be held across it.
 */
int carlinkit_hotplug_register(carlinkit_hotplug_cb callback, void *user)
{
	libusb_hotplug_callback_handle handle = 0;
	libusb_context *usb_ctx;
	int ret;

	if (!callback)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG)) {
		log_warn("hotplug not supported on this platform");
		return CARLINKIT_ERR_USB;
	}

	pthread_mutex_lock(&g_init_lock);

	if (!g_usb_ctx) {
		pthread_mutex_unlock(&g_init_lock);
		return CARLINKIT_ERR_NOT_CONNECTED;
	}

	if (g_hotplug_handle || g_hotplug_registering) {
		pthread_mutex_unlock(&g_init_lock);
		return CARLINKIT_ERR_BUSY;
	}

	g_hotplug_registering = true;
	g_hotplug_callback = callback;
	g_hotplug_user = user;
	usb_ctx = g_usb_ctx;
	pthread_mutex_unlock(&g_init_lock);

	ret = libusb_hotplug_register_callback(
		usb_ctx,
		LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED |
			LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT,
		LIBUSB_HOTPLUG_ENUMERATE, CARLINKIT_USB_VENDOR_ID,
		LIBUSB_HOTPLUG_MATCH_ANY, LIBUSB_HOTPLUG_MATCH_ANY,
		hotplug_callback, NULL, &handle);

	pthread_mutex_lock(&g_init_lock);
	g_hotplug_registering = false;
	if (ret != LIBUSB_SUCCESS) {
		g_hotplug_callback = NULL;
		g_hotplug_user = NULL;
	} else if (!g_hotplug_callback) {
		/* The callback unregistered itself during enumeration */
		libusb_hotplug_deregister_callback(usb_ctx, handle);
	} else {
		g_hotplug_handle = handle;
	}
	pthread_mutex_unlock(&g_init_lock);

	if (ret != LIBUSB_SUCCESS) {
		log_error("hotplug registration failed: %s",
			  libusb_strerror(ret));
		return CARLINKIT_ERR_USB;
	}

	log_info("hotplug callback registered");
	return CARLINKIT_OK;
}

/*
 * Hotplug unregistration
 */
void carlinkit_hotplug_unregister(void)
{
	pthread_mutex_lock(&g_init_lock);
	hotplug_unregister_unlocked();
	pthread_mutex_unlock(&g_init_lock);
}

/*
 * Set state and notify the application if it changed during a session
 * (caller must hold state_lock, which is released)
 */
static void set_state_unlock(struct carlinkit_ctx *ctx,
			     enum carlinkit_state state)
{
	bool notify = ctx->session_active && ctx->state != state;
	bool async = ctx->async_mode;
	carlinkit_state_cb cb = ctx->callbacks.on_state;
	void *cb_user = ctx->callbacks.user_data;
	struct carlinkit_msg msg = { 0 };

	ctx->state = state;
	pthread_mutex_unlock(&ctx->state_lock);

	if (!notify)
		return;

	if (!async) {
		msg.type = CARLINKIT_MSG_STATE;
		msg.state = state;
		carlinkit_queue_push(&ctx->msg_queue, &msg);
	} else if (cb) {
		cb(ctx, state, cb_user);
	}
}

/*
 * Set state (internal helper)
 */
void carlinkit_set_state(struct carlinkit_ctx *ctx, enum carlinkit_state state)
{
	pthread_mutex_lock(&ctx->state_lock);
	set_state_unlock(ctx, state);
}

/*
 * Lifecycle locking.  g_current_ctx is saved and restored because a callback
 * of one context may operate on another.
 */
static void lifecycle_enter(struct carlinkit_ctx *ctx)
{
	ctx->outer_ctx = g_current_ctx;
	g_current_ctx = ctx;
}

static bool lifecycle_trylock(struct carlinkit_ctx *ctx)
{
	if (g_current_ctx == ctx ||
	    pthread_mutex_trylock(&ctx->lifecycle_lock) != 0)
		return false;

	lifecycle_enter(ctx);
	return true;
}

static bool lifecycle_lock_cancel(struct carlinkit_ctx *ctx)
{
	if (g_current_ctx == ctx)
		return false;

	atomic_fetch_add(&ctx->cancel, 1);
	pthread_mutex_lock(&ctx->lifecycle_lock);
	atomic_fetch_sub(&ctx->cancel, 1);

	lifecycle_enter(ctx);
	return true;
}

/* The context may be freed by another thread as soon as this returns */
static void lifecycle_unlock(struct carlinkit_ctx *ctx)
{
	g_current_ctx = ctx->outer_ctx;
	pthread_mutex_unlock(&ctx->lifecycle_lock);
}

/*
 * Sleep in short steps.  Returns false if cancelled.
 */
static bool sleep_cancellable(struct carlinkit_ctx *ctx, int ms)
{
	while (ms > 0) {
		if (atomic_load(&ctx->cancel) > 0)
			return false;
		usleep(MIN(ms, 50) * 1000);
		ms -= 50;
	}

	return atomic_load(&ctx->cancel) == 0;
}

/*
 * Create context
 */
struct carlinkit_ctx *carlinkit_ctx_new(const struct carlinkit_config *config)
{
	struct carlinkit_ctx *ctx;
	int ret;

	if (!config) {
		log_error("config is required");
		return NULL;
	}

	ret = carlinkit_config_validate(config);
	if (ret != CARLINKIT_OK)
		return NULL;

	ctx = calloc(1, sizeof(*ctx));
	if (!ctx) {
		log_error("failed to allocate context");
		return NULL;
	}

	/* Copy configuration.  The icon pointers still belong to the caller,
	 * so drop them until they are replaced by our own copies below. */
	ctx->config = *config;
	ctx->config.oem_icon.data = NULL;
	ctx->config.oem_icon.label = NULL;
	if (config->box_name) {
		ctx->box_name = strdup(config->box_name);
		if (!ctx->box_name) {
			log_error("failed to allocate box_name");
			goto err_free_ctx;
		}
	}

	/* Deep-copy OEM icon data so caller can free their buffers */
	if (config->oem_icon.data && config->oem_icon.size > 0) {
		uint8_t *icon_copy = malloc(config->oem_icon.size);

		if (!icon_copy) {
			log_error("failed to allocate oem_icon data");
			goto err_free_box_name;
		}
		memcpy(icon_copy, config->oem_icon.data, config->oem_icon.size);
		ctx->config.oem_icon.data = icon_copy;
	}
	if (config->oem_icon.label) {
		char *label_copy = strdup(config->oem_icon.label);

		if (!label_copy) {
			log_error("failed to allocate oem_icon label");
			goto err_free_oem_icon;
		}
		ctx->config.oem_icon.label = label_copy;
	}

	/* Apply timeout defaults if not set */
	if (ctx->config.timeouts.usb_read_ms <= 0)
		ctx->config.timeouts.usb_read_ms =
			CARLINKIT_DEFAULT_USB_READ_TIMEOUT;
	if (ctx->config.timeouts.usb_write_ms <= 0)
		ctx->config.timeouts.usb_write_ms =
			CARLINKIT_DEFAULT_USB_WRITE_TIMEOUT;
	if (ctx->config.timeouts.connect_ms <= 0)
		ctx->config.timeouts.connect_ms =
			CARLINKIT_DEFAULT_CONNECT_TIMEOUT;

	/* Initialize state */
	ctx->state = CARLINKIT_STATE_DISCONNECTED;
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	ret = pthread_mutex_init(&ctx->state_lock, NULL);
	if (ret != 0) {
		log_error("failed to init state_lock");
		goto err_free_oem_icon;
	}

	/* Initialize USB */
	ret = pthread_mutex_init(&ctx->usb.write_lock, NULL);
	if (ret != 0) {
		log_error("failed to init write_lock");
		goto err_destroy_state_lock;
	}

	ret = pthread_mutex_init(&ctx->lifecycle_lock, NULL);
	if (ret != 0) {
		log_error("failed to init lifecycle_lock");
		goto err_destroy_write_lock;
	}

	/* Initialize message queue */
	ret = carlinkit_queue_init(&ctx->msg_queue);
	if (ret != CARLINKIT_OK) {
		log_error("failed to init message queue");
		goto err_destroy_lifecycle_lock;
	}

	/* Allocate send buffer */
	ctx->send_buf_size = CARLINKIT_USB_BUFFER_SIZE;
	ctx->send_buf = malloc(ctx->send_buf_size);
	if (!ctx->send_buf) {
		log_error("failed to allocate send buffer");
		goto err_free_queue;
	}

	/* Initialize statistics */
	ret = carlinkit_stats_init(&ctx->stats);
	if (ret != CARLINKIT_OK) {
		log_error("failed to init stats");
		goto err_free_send_buf;
	}

	/* Initialize pipe for stop signaling */
	ctx->stop_pipe[0] = -1;
	ctx->stop_pipe[1] = -1;

	log_info("context created: %ux%u@%u", ctx->config.display.width,
		 ctx->config.display.height, ctx->config.display.fps);

	return ctx;

err_free_send_buf:
	free(ctx->send_buf);
err_free_queue:
	carlinkit_queue_free(&ctx->msg_queue);
err_destroy_lifecycle_lock:
	pthread_mutex_destroy(&ctx->lifecycle_lock);
err_destroy_write_lock:
	pthread_mutex_destroy(&ctx->usb.write_lock);
err_destroy_state_lock:
	pthread_mutex_destroy(&ctx->state_lock);
err_free_oem_icon:
	free((void *)ctx->config.oem_icon.data);
	free((void *)ctx->config.oem_icon.label);
err_free_box_name:
	free(ctx->box_name);
err_free_ctx:
	free(ctx);
	return NULL;
}

/*
 * Free context
 */
void carlinkit_ctx_free(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return;

	if (g_current_ctx == ctx) {
		log_error("context cannot be freed from its own callback");
		return;
	}

	/* Clear callbacks before teardown so disconnect won't invoke user
	 * callbacks after the caller has freed user_data */
	pthread_mutex_lock(&ctx->state_lock);
	memset(&ctx->callbacks, 0, sizeof(ctx->callbacks));
	ctx->session_active = false;
	ctx->async_mode = false;
	pthread_mutex_unlock(&ctx->state_lock);

	carlinkit_disconnect(ctx);

	/* Free resources */
	free(ctx->send_buf);
	free(ctx->dongle_firmware_version);
	free(ctx->dongle_manufacturer);
	free(ctx->dongle_bt_address);
	free(ctx->dongle_bt_name);
	free(ctx->dongle_wifi_name);
	free((void *)ctx->config.oem_icon.data);
	free((void *)ctx->config.oem_icon.label);
	carlinkit_queue_free(&ctx->msg_queue);
	pthread_mutex_destroy(&ctx->stats.fps_lock);
	pthread_mutex_destroy(&ctx->lifecycle_lock);
	pthread_mutex_destroy(&ctx->usb.write_lock);
	pthread_mutex_destroy(&ctx->state_lock);
	free(ctx->box_name);

	log_info("context freed");

	free(ctx);
}

/*
 * Get current state
 */
enum carlinkit_state carlinkit_get_state(struct carlinkit_ctx *ctx)
{
	enum carlinkit_state state;

	if (!ctx)
		return CARLINKIT_STATE_DISCONNECTED;

	pthread_mutex_lock(&ctx->state_lock);
	state = ctx->state;
	pthread_mutex_unlock(&ctx->state_lock);

	return state;
}

/*
 * Get phone type
 */
enum carlinkit_phone_type carlinkit_get_phone_type(struct carlinkit_ctx *ctx)
{
	enum carlinkit_phone_type type;

	if (!ctx)
		return CARLINKIT_PHONE_NONE;

	pthread_mutex_lock(&ctx->state_lock);
	type = ctx->phone_type;
	pthread_mutex_unlock(&ctx->state_lock);

	return type;
}

/*
 * Get dongle info
 */
int carlinkit_get_dongle_info(struct carlinkit_ctx *ctx,
			      struct carlinkit_dongle_info *info)
{
	if (!ctx || !info)
		return CARLINKIT_ERR_INVALID_PARAM;

	memset(info, 0, sizeof(*info));

	pthread_mutex_lock(&ctx->state_lock);
	info->firmware_version = ctx->dongle_firmware_version ?
					 strdup(ctx->dongle_firmware_version) :
					 NULL;
	info->manufacturer = ctx->dongle_manufacturer ?
				     strdup(ctx->dongle_manufacturer) :
				     NULL;
	info->bt_address =
		ctx->dongle_bt_address ? strdup(ctx->dongle_bt_address) : NULL;
	info->bt_name =
		ctx->dongle_bt_name ? strdup(ctx->dongle_bt_name) : NULL;
	info->wifi_name =
		ctx->dongle_wifi_name ? strdup(ctx->dongle_wifi_name) : NULL;

	if ((ctx->dongle_firmware_version && !info->firmware_version) ||
	    (ctx->dongle_manufacturer && !info->manufacturer) ||
	    (ctx->dongle_bt_address && !info->bt_address) ||
	    (ctx->dongle_bt_name && !info->bt_name) ||
	    (ctx->dongle_wifi_name && !info->wifi_name)) {
		pthread_mutex_unlock(&ctx->state_lock);
		carlinkit_dongle_info_free(info);
		return CARLINKIT_ERR_NOMEM;
	}
	pthread_mutex_unlock(&ctx->state_lock);

	return CARLINKIT_OK;
}

/*
 * Free dongle info
 */
void carlinkit_dongle_info_free(struct carlinkit_dongle_info *info)
{
	if (!info)
		return;

	free((void *)info->firmware_version);
	free((void *)info->manufacturer);
	free((void *)info->bt_address);
	free((void *)info->bt_name);
	free((void *)info->wifi_name);
	memset(info, 0, sizeof(*info));
}

/*
 * Stop and join the threads (caller must hold lifecycle_lock)
 */
static void stop_threads(struct carlinkit_ctx *ctx)
{
	uint8_t dummy = 1;
	int i;

	atomic_store(&ctx->reader_running, false);
	atomic_store(&ctx->heartbeat_running, false);

	if (ctx->stop_pipe[1] >= 0) {
		if (write(ctx->stop_pipe[1], &dummy, 1) < 0)
			log_warn("failed to write to stop pipe");
	}

	if (ctx->reader_created) {
		pthread_join(ctx->reader_thread, NULL);
		ctx->reader_created = false;
	}

	if (ctx->heartbeat_created) {
		pthread_join(ctx->heartbeat_thread, NULL);
		ctx->heartbeat_created = false;
	}

	for (i = 0; i < 2; i++) {
		if (ctx->stop_pipe[i] >= 0) {
			close(ctx->stop_pipe[i]);
			ctx->stop_pipe[i] = -1;
		}
	}
}

/*
 * Stop the threads and close the device, whatever state it is in
 * (caller must hold lifecycle_lock)
 */
static void close_connection(struct carlinkit_ctx *ctx)
{
	/* End phone session so dongle is ready for a new connection */
	carlinkit_disconnect_phone(ctx);

	stop_threads(ctx);
	carlinkit_usb_close(&ctx->usb);

	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	set_state_unlock(ctx, CARLINKIT_STATE_DISCONNECTED);
}

/*
 * End the session: no callbacks or messages after this
 * (caller must hold lifecycle_lock and have stopped the threads)
 */
static void end_session(struct carlinkit_ctx *ctx)
{
	pthread_mutex_lock(&ctx->state_lock);
	ctx->session_active = false;
	ctx->async_mode = false;
	pthread_mutex_unlock(&ctx->state_lock);

	carlinkit_queue_close(&ctx->msg_queue);
}

/*
 * Stop streaming but keep the device open (caller must hold lifecycle_lock)
 */
static void stop_streaming(struct carlinkit_ctx *ctx)
{
	stop_threads(ctx);

	if (carlinkit_get_state(ctx) == CARLINKIT_STATE_STREAMING)
		carlinkit_set_state(ctx, CARLINKIT_STATE_CONNECTED);

	end_session(ctx);
}

/*
 * Connect to dongle
 */
int carlinkit_connect(struct carlinkit_ctx *ctx)
{
	int ret;

	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!g_usb_ctx)
		return CARLINKIT_ERR_NOT_CONNECTED;

	if (!lifecycle_trylock(ctx))
		return CARLINKIT_ERR_BUSY;

	if (carlinkit_get_state(ctx) != CARLINKIT_STATE_DISCONNECTED) {
		lifecycle_unlock(ctx);
		return CARLINKIT_ERR_ALREADY_CONNECTED;
	}

	/* Clean up after a connection that was lost */
	close_connection(ctx);
	end_session(ctx);

	carlinkit_set_state(ctx, CARLINKIT_STATE_CONNECTING);

	/* Open USB device */
	ret = carlinkit_usb_open(&ctx->usb, ctx->config.timeouts.connect_ms,
				 &ctx->cancel);
	if (ret != CARLINKIT_OK) {
		log_error("failed to open USB device");
		carlinkit_set_state(ctx, CARLINKIT_STATE_DISCONNECTED);
	} else {
		carlinkit_queue_reset(&ctx->msg_queue);
		carlinkit_set_state(ctx, CARLINKIT_STATE_CONNECTED);
		log_info("connected to dongle");
	}

	lifecycle_unlock(ctx);

	return ret;
}

/*
 * Disconnect from dongle
 */
int carlinkit_disconnect(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!lifecycle_lock_cancel(ctx))
		return CARLINKIT_ERR_BUSY;

	close_connection(ctx);
	end_session(ctx);
	log_info("disconnected from dongle");

	lifecycle_unlock(ctx);

	return CARLINKIT_OK;
}

/*
 * Handle loss of the connection.  Called by the reader thread, which must exit
 * afterwards; the device stays open until the next disconnect or connect.
 */
void carlinkit_handle_disconnect(struct carlinkit_ctx *ctx,
				 enum carlinkit_disconnect_reason reason)
{
	carlinkit_disconnect_cb cb;
	void *cb_user;
	bool async;
	struct carlinkit_msg msg = { 0 };

	log_warn("disconnect: reason=%d", reason);

	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	cb = async ? ctx->callbacks.on_disconnect : NULL;
	cb_user = ctx->callbacks.user_data;
	atomic_store(&ctx->reader_running, false);
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	set_state_unlock(ctx, CARLINKIT_STATE_DISCONNECTED);

	if (cb) {
		cb(ctx, reason, cb_user);
	} else if (!async) {
		msg.type = CARLINKIT_MSG_DISCONNECT;
		msg.disconnect = reason;
		carlinkit_queue_push(&ctx->msg_queue, &msg);
	}
}

/*
 * Start threads, run the init sequence, and enter streaming state.
 * Returns CARLINKIT_OK on success.  On failure the caller must stop the
 * threads.
 */
static int start_streaming(struct carlinkit_ctx *ctx)
{
	int ret;

	/* Create stop pipe */
	if (pipe(ctx->stop_pipe) < 0) {
		log_error("failed to create stop pipe: %s", strerror(errno));
		return CARLINKIT_ERR_PIPE;
	}

	/* Reset statistics */
	carlinkit_stats_reset(&ctx->stats);

	/* Start heartbeat thread FIRST (like reference code) */
	if (ctx->config.timeouts.heartbeat_ms > 0) {
		atomic_store(&ctx->heartbeat_running, true);
		ret = pthread_create(&ctx->heartbeat_thread, NULL,
				     carlinkit_heartbeat_thread, ctx);
		if (ret != 0) {
			log_warn("failed to create heartbeat thread: %s",
				 strerror(ret));
			atomic_store(&ctx->heartbeat_running, false);
			/* Continue without heartbeat */
		} else {
			ctx->heartbeat_created = true;
		}
	}

	/* Start reader thread */
	atomic_store(&ctx->reader_running, true);
	ret = pthread_create(&ctx->reader_thread, NULL, carlinkit_reader_thread,
			     ctx);
	if (ret != 0) {
		log_error("failed to create reader thread: %s", strerror(ret));
		return CARLINKIT_ERR_THREAD;
	}
	ctx->reader_created = true;

	/* Give threads time to start */
	usleep(50000); /* 50ms */

	/* NOW run initialization sequence (after threads are running) */
	ret = carlinkit_init_sequence(ctx);
	if (ret != CARLINKIT_OK) {
		log_error("initialization sequence failed");
		return ret;
	}

	/* Send wifiConnect after 1 second delay (wireless mode only) */
	if (ctx->config.wireless) {
		if (!sleep_cancellable(ctx, 1000))
			return CARLINKIT_ERR_INTERRUPTED;
		ret = carlinkit_send_command(ctx, CARLINKIT_CMD_WIFI_CONNECT);
		if (ret != CARLINKIT_OK)
			log_warn("failed to send wifiConnect command");
	}

	/* The reader may have lost the connection already */
	pthread_mutex_lock(&ctx->state_lock);
	if (!atomic_load(&ctx->reader_running)) {
		pthread_mutex_unlock(&ctx->state_lock);
		log_error("connection lost during initialization");
		return CARLINKIT_ERR_USB_DISCONNECTED;
	}
	set_state_unlock(ctx, CARLINKIT_STATE_STREAMING);
	log_info("streaming started");

	return CARLINKIT_OK;
}

/*
 * Wait for a phone to connect within the given timeout.
 * Returns true if a phone connected, false on timeout, cancellation or loss
 * of the connection.
 */
static bool wait_for_phone(struct carlinkit_ctx *ctx, int timeout_ms)
{
	int elapsed_ms = 0;

	while (elapsed_ms < timeout_ms) {
		if (!atomic_load(&ctx->reader_running))
			return false;

		if (carlinkit_get_phone_type(ctx) != CARLINKIT_PHONE_NONE)
			return true;

		if (!sleep_cancellable(ctx, 100))
			return false;
		elapsed_ms += 100;
	}

	return false;
}

/*
 * Full disconnect cycle — mirrors what an application would do between
 * connection attempts.
 */
static int restart_streaming(struct carlinkit_ctx *ctx)
{
	int ret;

	close_connection(ctx);
	if (!sleep_cancellable(ctx, 1000)) /* 1 second settle time */
		return CARLINKIT_ERR_INTERRUPTED;

	ret = carlinkit_usb_open(&ctx->usb, ctx->config.timeouts.connect_ms,
				 &ctx->cancel);
	if (ret != CARLINKIT_OK) {
		log_error("reconnect failed: %s", carlinkit_strerror(ret));
		return ret;
	}

	carlinkit_set_state(ctx, CARLINKIT_STATE_CONNECTED);

	ret = start_streaming(ctx);
	if (ret != CARLINKIT_OK) {
		log_error("restart failed: %s", carlinkit_strerror(ret));
		close_connection(ctx);
	}

	return ret;
}

/*
 * Start streaming and wait for a phone, retrying as needed
 */
static int start_with_retries(struct carlinkit_ctx *ctx)
{
	int phone_ready_ms = ctx->config.timeouts.phone_ready_ms;
	int attempt;
	int ret;

	ret = start_streaming(ctx);
	if (ret != CARLINKIT_OK)
		return ret;

	/*
	 * The dongle's internal state after USB reset is
	 * non-deterministic — sometimes it initializes correctly
	 * and the phone connects within a few seconds, sometimes
	 * it doesn't.  If a phone_ready timeout is set, wait for
	 * the phone and retry the full connect cycle on failure.
	 */
	if (phone_ready_ms <= 0)
		return CARLINKIT_OK;

	for (attempt = 0; attempt < CARLINKIT_MAX_PHONE_RETRIES; attempt++) {
		if (wait_for_phone(ctx, phone_ready_ms))
			return CARLINKIT_OK;
		if (atomic_load(&ctx->cancel) > 0)
			return CARLINKIT_ERR_INTERRUPTED;

		log_warn("phone not connected after %d ms, retrying (%d/%d)",
			 phone_ready_ms, attempt + 1,
			 CARLINKIT_MAX_PHONE_RETRIES);

		if (restart_streaming(ctx) == CARLINKIT_ERR_INTERRUPTED)
			return CARLINKIT_ERR_INTERRUPTED;
	}

	/* Final attempt — wait one more time */
	if (wait_for_phone(ctx, phone_ready_ms))
		return CARLINKIT_OK;
	if (atomic_load(&ctx->cancel) > 0)
		return CARLINKIT_ERR_INTERRUPTED;

	/*
	 * Exhausted retries.  If the last reconnect failed we are no longer
	 * streaming — report that.  Otherwise the stream is up and a phone may
	 * still connect later, so this is not an error.
	 */
	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_STREAMING) {
		log_error("failed to reconnect after %d attempts",
			  CARLINKIT_MAX_PHONE_RETRIES + 1);
		return CARLINKIT_ERR_NOT_CONNECTED;
	}

	log_warn("phone did not connect after %d attempts; still streaming",
		 CARLINKIT_MAX_PHONE_RETRIES + 1);
	return CARLINKIT_OK;
}

/*
 * Start async mode
 */
int carlinkit_start(struct carlinkit_ctx *ctx,
		    const struct carlinkit_callbacks *callbacks)
{
	int ret;

	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!lifecycle_trylock(ctx))
		return CARLINKIT_ERR_BUSY;

	if (carlinkit_get_state(ctx) == CARLINKIT_STATE_DISCONNECTED) {
		lifecycle_unlock(ctx);
		return CARLINKIT_ERR_NOT_CONNECTED;
	}

	if (ctx->reader_created) {
		lifecycle_unlock(ctx);
		return CARLINKIT_ERR_BUSY;
	}

	carlinkit_queue_reset(&ctx->msg_queue);

	/* Set up callbacks */
	pthread_mutex_lock(&ctx->state_lock);
	if (callbacks)
		ctx->callbacks = *callbacks;
	else
		memset(&ctx->callbacks, 0, sizeof(ctx->callbacks));
	ctx->async_mode = (callbacks != NULL);
	ctx->session_active = true;
	pthread_mutex_unlock(&ctx->state_lock);

	ret = start_with_retries(ctx);
	if (ret != CARLINKIT_OK)
		stop_streaming(ctx);

	lifecycle_unlock(ctx);

	return ret;
}

/*
 * Stop async mode
 */
int carlinkit_stop(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!lifecycle_lock_cancel(ctx))
		return CARLINKIT_ERR_BUSY;

	stop_streaming(ctx);
	log_info("streaming stopped");

	lifecycle_unlock(ctx);

	return CARLINKIT_OK;
}

/*
 * Receive message (sync mode)
 */
int carlinkit_recv_message(struct carlinkit_ctx *ctx, struct carlinkit_msg *msg,
			   int timeout_ms)
{
	bool async;

	if (!ctx || !msg)
		return CARLINKIT_ERR_INVALID_PARAM;

	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	pthread_mutex_unlock(&ctx->state_lock);
	if (async)
		return CARLINKIT_ERR_BUSY;

	return carlinkit_queue_pop(&ctx->msg_queue, msg, timeout_ms);
}

/*
 * Free message
 */
void carlinkit_msg_free(struct carlinkit_msg *msg)
{
	if (!msg)
		return;

	switch (msg->type) {
	case CARLINKIT_MSG_VIDEO:
		free(msg->video.nal_data);
		break;
	case CARLINKIT_MSG_AUDIO:
		free(msg->audio.pcm_data);
		break;
	case CARLINKIT_MSG_MEDIA:
		free((void *)msg->media.title);
		free((void *)msg->media.artist);
		free((void *)msg->media.album);
		break;
	case CARLINKIT_MSG_DONGLE_INFO:
		free((void *)msg->dongle_info.firmware_version);
		free((void *)msg->dongle_info.manufacturer);
		free((void *)msg->dongle_info.bt_address);
		free((void *)msg->dongle_info.bt_name);
		free((void *)msg->dongle_info.wifi_name);
		break;
	case CARLINKIT_MSG_ALBUM_COVER:
		free(msg->album_cover.data);
		break;
	default:
		break;
	}

	memset(msg, 0, sizeof(*msg));
}

/*
 * Get statistics
 */
int carlinkit_get_stats(struct carlinkit_ctx *ctx,
			struct carlinkit_stats *stats)
{
	uint64_t now;
	uint64_t start_time;

	if (!ctx || !stats)
		return CARLINKIT_ERR_INVALID_PARAM;

	now = carlinkit_get_time_ms();

	stats->video_bytes = atomic_load(&ctx->stats.video_bytes);
	stats->audio_bytes = atomic_load(&ctx->stats.audio_bytes);
	stats->video_frames = atomic_load(&ctx->stats.video_frames);
	stats->audio_packets = atomic_load(&ctx->stats.audio_packets);
	stats->usb_read_errors = atomic_load(&ctx->stats.usb_read_errors);
	stats->usb_write_errors = atomic_load(&ctx->stats.usb_write_errors);
	stats->protocol_errors = atomic_load(&ctx->stats.protocol_errors);

	pthread_mutex_lock(&ctx->msg_queue.lock);
	stats->queue_drops = ctx->msg_queue.drops;
	pthread_mutex_unlock(&ctx->msg_queue.lock);

	pthread_mutex_lock(&ctx->stats.fps_lock);
	start_time = ctx->stats.start_time_ms;
	stats->fps_current = ctx->stats.fps_current;
	if (start_time > 0 && now > start_time) {
		uint64_t elapsed = now - start_time;
		if (elapsed > 0) {
			stats->fps_average =
				(ctx->stats.fps_total_frames * 1000) / elapsed;
		}
	}
	pthread_mutex_unlock(&ctx->stats.fps_lock);

	if (start_time > 0)
		stats->uptime_ms = now - start_time;
	else
		stats->uptime_ms = 0;

	return CARLINKIT_OK;
}

/*
 * Reset statistics
 */
void carlinkit_reset_stats(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return;

	carlinkit_stats_reset(&ctx->stats);
}
