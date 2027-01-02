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
pthread_mutex_t g_init_lock = PTHREAD_MUTEX_INITIALIZER;
int g_init_count;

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
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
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
 * strerror_r() comes in two kinds.  glibc's returns the text, which need not
 * be in the buffer; the standard one, as in musl, returns 0 and fills the
 * buffer.  _Generic picks the function for the kind that was declared.
 */
static inline const char *errno_text_gnu(const char *text, const char *buf)
{
	(void)buf;
	return text;
}

static inline const char *errno_text_posix(int ret, const char *buf)
{
	return ret == 0 ? buf : "Unknown error";
}

#define errno_text(err, buf, size)         \
	_Generic(strerror_r(0, buf, size), \
		char *: errno_text_gnu,    \
		int: errno_text_posix)(strerror_r(err, buf, size), buf)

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

		return errno_text(-error, errbuf, sizeof(errbuf));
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
	config->bt_name = NULL;
	config->wifi_name = NULL;
	config->screen_dpi = 200;
	config->night_mode = false;
	config->left_hand_drive = true;
	config->phone_retries = CARLINKIT_DEFAULT_PHONE_RETRIES;
}

/*
 * The dongle puts a Bluetooth or WiFi name into its own configuration, so
 * only take what is harmless there
 */
static bool device_name_valid(const char *name)
{
	size_t len = strlen(name);
	size_t i;

	if (len == 0 || len > CARLINKIT_MAX_DEVICE_NAME_LEN)
		return false;

	for (i = 0; i < len; i++) {
		char c = name[i];

		if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
		    !(c >= '0' && c <= '9') && c != ' ' && c != '-' && c != '_')
			return false;
	}

	return true;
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

	if (config->phone_retries < 0) {
		log_error("phone_retries must not be negative (got %d)",
			  config->phone_retries);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->box_name) {
		if (strlen(config->box_name) > CARLINKIT_MAX_BOX_NAME_LEN) {
			log_error("box_name is longer than %d bytes",
				  CARLINKIT_MAX_BOX_NAME_LEN);
			return CARLINKIT_ERR_CONFIG;
		}
		for (const char *p = config->box_name; *p; p++) {
			if (*p == '\n' || *p == '\r') {
				log_error(
					"box_name contains control characters");
				return CARLINKIT_ERR_CONFIG;
			}
		}
	}

	if (config->bt_name && !device_name_valid(config->bt_name)) {
		log_error("bt_name must be 1 to %d letters, digits, spaces, "
			  "'-' or '_'",
			  CARLINKIT_MAX_DEVICE_NAME_LEN);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->wifi_name && !device_name_valid(config->wifi_name)) {
		log_error("wifi_name must be 1 to %d letters, digits, spaces, "
			  "'-' or '_'",
			  CARLINKIT_MAX_DEVICE_NAME_LEN);
		return CARLINKIT_ERR_CONFIG;
	}

	if (config->oem_icon.label) {
		if (strlen(config->oem_icon.label) > CARLINKIT_MAX_NAME_LEN) {
			log_error("oem_icon label is longer than %d bytes",
				  CARLINKIT_MAX_NAME_LEN);
			return CARLINKIT_ERR_CONFIG;
		}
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

	log_info("library initialized, version %s", carlinkit_version());

	pthread_mutex_unlock(&g_init_lock);
	return CARLINKIT_OK;
}

/*
 * Library cleanup
 */
void carlinkit_exit(void)
{
	struct watcher *watcher;
	libusb_context *usb_ctx;

	pthread_mutex_lock(&g_init_lock);

	if (g_init_count <= 0 || --g_init_count > 0) {
		pthread_mutex_unlock(&g_init_lock);
		return;
	}

	watcher = carlinkit_hotplug_stop_locked();
	usb_ctx = g_usb_ctx;
	g_usb_ctx = NULL;
	pthread_mutex_unlock(&g_init_lock);

	/* Not under the lock, as a hotplug callback may be waiting for it */
	carlinkit_hotplug_finish(watcher);
	libusb_exit(usb_ctx);

	log_info("library shutdown");
}

/*
 * Set state and notify the application if it changed during a session
 * (caller must hold notify_lock and state_lock; state_lock is released)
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
	pthread_mutex_lock(&ctx->notify_lock);
	pthread_mutex_lock(&ctx->state_lock);
	set_state_unlock(ctx, state);
	pthread_mutex_unlock(&ctx->notify_lock);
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
		usleep((useconds_t)MIN(ms, 50) * 1000);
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
	ctx->config.bt_name = NULL;
	ctx->config.wifi_name = NULL;
	if (config->bt_name)
		snprintf(ctx->bt_name, sizeof(ctx->bt_name), "%s",
			 config->bt_name);
	if (config->wifi_name)
		snprintf(ctx->wifi_name, sizeof(ctx->wifi_name), "%s",
			 config->wifi_name);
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

	ret = pthread_mutex_init(&ctx->notify_lock, NULL);
	if (ret != 0) {
		log_error("failed to init notify_lock");
		goto err_destroy_state_lock;
	}

	/* Initialize USB */
	ret = pthread_mutex_init(&ctx->usb.write_lock, NULL);
	if (ret != 0) {
		log_error("failed to init write_lock");
		goto err_destroy_notify_lock;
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
err_destroy_notify_lock:
	pthread_mutex_destroy(&ctx->notify_lock);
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
	carlinkit_info_connection_reset(ctx);
	carlinkit_media_reset(ctx);
	free((void *)ctx->config.oem_icon.data);
	free((void *)ctx->config.oem_icon.label);
	carlinkit_queue_free(&ctx->msg_queue);
	pthread_mutex_destroy(&ctx->stats.fps_lock);
	pthread_mutex_destroy(&ctx->lifecycle_lock);
	pthread_mutex_destroy(&ctx->usb.write_lock);
	pthread_mutex_destroy(&ctx->notify_lock);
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
 * Set the trace callback
 */
int carlinkit_set_trace_callback(struct carlinkit_ctx *ctx,
				 carlinkit_trace_cb callback, void *user)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	pthread_mutex_lock(&ctx->state_lock);
	ctx->trace_cb = callback;
	ctx->trace_user = user;
	pthread_mutex_unlock(&ctx->state_lock);

	return CARLINKIT_OK;
}

/*
 * Get dongle info
 */
int carlinkit_get_dongle_info(struct carlinkit_ctx *ctx,
			      struct carlinkit_dongle_info *info)
{
	if (!ctx || !info)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (!carlinkit_info_dongle_snapshot(ctx, info)) {
		carlinkit_dongle_info_free(info);
		return CARLINKIT_ERR_NOMEM;
	}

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
	free((void *)info->bt_address);
	free((void *)info->bt_name);
	free((void *)info->wifi_name);
	free((void *)info->box_type);
	free((void *)info->product_type);
	free((void *)info->hw_version);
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
	carlinkit_info_connection_reset(ctx);
	ctx->connection_used = false;

	pthread_mutex_lock(&ctx->notify_lock);
	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	ctx->phone_plugged = false;
	ctx->phone_connecting = false;
	set_state_unlock(ctx, CARLINKIT_STATE_DISCONNECTED);
	pthread_mutex_unlock(&ctx->notify_lock);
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

	/*
	 * Neither an attempt nor a phone seen in this session says anything
	 * about the next one: the dongle does not announce the phone again
	 */
	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_connecting = false;
	ctx->phone_plugged = false;
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	pthread_mutex_unlock(&ctx->state_lock);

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

	/* The reason follows the state it belongs to, with nothing between */
	pthread_mutex_lock(&ctx->notify_lock);
	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	cb = async ? ctx->callbacks.on_disconnect : NULL;
	cb_user = ctx->callbacks.user_data;
	atomic_store(&ctx->reader_running, false);
	ctx->phone_type = CARLINKIT_PHONE_NONE;
	ctx->phone_plugged = false;
	ctx->phone_connecting = false;
	set_state_unlock(ctx, CARLINKIT_STATE_DISCONNECTED);

	if (cb) {
		cb(ctx, reason, cb_user);
	} else if (!async) {
		msg.type = CARLINKIT_MSG_DISCONNECT;
		msg.disconnect = reason;
		carlinkit_queue_push(&ctx->msg_queue, &msg);
	}
	pthread_mutex_unlock(&ctx->notify_lock);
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
		log_error("failed to create stop pipe: %s",
			  carlinkit_strerror(-errno));
		return CARLINKIT_ERR_PIPE;
	}

	ctx->connection_used = true;

	/* Reset statistics and what the last session left behind */
	carlinkit_stats_reset(&ctx->stats);
	carlinkit_media_reset(ctx);
	carlinkit_info_reset(ctx);

	/* Start heartbeat thread FIRST (like reference code) */
	if (ctx->config.timeouts.heartbeat_ms > 0) {
		atomic_store(&ctx->heartbeat_running, true);
		ret = pthread_create(&ctx->heartbeat_thread, NULL,
				     carlinkit_heartbeat_thread, ctx);
		if (ret != 0) {
			log_warn("failed to create heartbeat thread: %s",
				 carlinkit_strerror(-ret));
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
		log_error("failed to create reader thread: %s",
			  carlinkit_strerror(-ret));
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
	pthread_mutex_lock(&ctx->notify_lock);
	pthread_mutex_lock(&ctx->state_lock);
	if (!atomic_load(&ctx->reader_running)) {
		pthread_mutex_unlock(&ctx->state_lock);
		pthread_mutex_unlock(&ctx->notify_lock);
		log_error("connection lost during initialization");
		return CARLINKIT_ERR_USB_DISCONNECTED;
	}
	set_state_unlock(ctx, CARLINKIT_STATE_STREAMING);
	pthread_mutex_unlock(&ctx->notify_lock);
	log_info("streaming started");

	return CARLINKIT_OK;
}

/*
 * Wait for a phone to connect within the given timeout, and longer while the
 * dongle reports a wireless connection attempt: a reset would break it off.
 * Returns true if a phone connected, false on timeout, cancellation or loss
 * of the connection.
 */
static bool wait_for_phone(struct carlinkit_ctx *ctx, int timeout_ms)
{
	int64_t elapsed_ms = 0;
	int64_t limit_ms;
	bool plugged;
	bool connecting;
	bool extended = false;

	for (;;) {
		if (!atomic_load(&ctx->reader_running))
			return false;

		pthread_mutex_lock(&ctx->state_lock);
		plugged = ctx->phone_plugged;
		connecting = ctx->phone_connecting;
		pthread_mutex_unlock(&ctx->state_lock);
		if (plugged)
			return true;

		limit_ms = timeout_ms;
		if (connecting)
			limit_ms += CARLINKIT_PHONE_CONNECTING_MS;
		if (elapsed_ms >= limit_ms)
			return false;
		if (elapsed_ms >= timeout_ms && !extended) {
			log_info("a phone is connecting, waiting longer");
			extended = true;
		}

		if (!sleep_cancellable(ctx, 100))
			return false;
		elapsed_ms += 100;
	}
}

/*
 * Full disconnect cycle — mirrors what an application would do between
 * connection attempts.
 */
static int restart_streaming(struct carlinkit_ctx *ctx)
{
	int ret;

	close_connection(ctx);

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
	int retries = ctx->config.phone_retries;
	int attempt;
	int ret;

	/*
	 * To a session that is started on a connection that had one before,
	 * the dongle does not announce its phone.  Waiting for it would be in
	 * vain, so the reset that the first retry would make comes first.
	 */
	if (ctx->connection_used && phone_ready_ms > 0 && retries > 0) {
		log_info("resetting the dongle for a new session");
		ret = restart_streaming(ctx);
	} else {
		ret = start_streaming(ctx);
	}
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

	for (attempt = 0; attempt < retries; attempt++) {
		if (wait_for_phone(ctx, phone_ready_ms))
			return CARLINKIT_OK;
		if (atomic_load(&ctx->cancel) > 0)
			return CARLINKIT_ERR_INTERRUPTED;

		if (atomic_load(&ctx->reader_running))
			log_warn("phone not connected, retrying (%d/%d)",
				 attempt + 1, retries);
		else
			log_warn("connection lost, reconnecting (%d/%d)",
				 attempt + 1, retries);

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
		log_error("failed to reconnect after %d attempts", retries + 1);
		return CARLINKIT_ERR_NOT_CONNECTED;
	}

	log_warn("phone did not connect after %d attempts; still streaming",
		 retries + 1);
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
		free((void *)msg->media.app_name);
		break;
	case CARLINKIT_MSG_DONGLE_INFO:
		carlinkit_dongle_info_free(&msg->dongle_info);
		break;
	case CARLINKIT_MSG_PHONE_INFO:
		free((void *)msg->phone_info.link_type);
		free((void *)msg->phone_info.model);
		free((void *)msg->phone_info.os_version);
		free((void *)msg->phone_info.bt_address);
		free((void *)msg->phone_info.bt_name);
		break;
	case CARLINKIT_MSG_PAIRED_PHONES:
		carlinkit_info_paired_free(msg->paired_phones.phones,
					   msg->paired_phones.count);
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

	stats->video_bytes = atomic_load(&ctx->stats.video_bytes);
	stats->audio_bytes = atomic_load(&ctx->stats.audio_bytes);
	stats->video_frames = atomic_load(&ctx->stats.video_frames);
	stats->audio_packets = atomic_load(&ctx->stats.audio_packets);
	stats->usb_read_errors =
		(uint32_t)atomic_load(&ctx->stats.usb_read_errors);
	stats->usb_write_errors =
		(uint32_t)atomic_load(&ctx->stats.usb_write_errors);
	stats->protocol_errors =
		(uint32_t)atomic_load(&ctx->stats.protocol_errors);

	pthread_mutex_lock(&ctx->msg_queue.lock);
	stats->queue_drops = (uint32_t)ctx->msg_queue.drops;
	pthread_mutex_unlock(&ctx->msg_queue.lock);

	pthread_mutex_lock(&ctx->stats.fps_lock);
	/* Read under the lock, so a concurrent reset cannot be later */
	now = carlinkit_get_time_ms();
	start_time = ctx->stats.start_time_ms;
	stats->fps_average = 0;
	stats->fps_current = carlinkit_stats_fps_current(&ctx->stats, now);
	if (start_time > 0 && now > start_time) {
		uint64_t elapsed = now - start_time;
		if (elapsed > 0) {
			stats->fps_average =
				(uint32_t)((ctx->stats.fps_total_frames *
					    1000) /
					   elapsed);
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
	carlinkit_queue_reset_drops(&ctx->msg_queue);
}
