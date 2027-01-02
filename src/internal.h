/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Internal definitions
 *
 * Internal header - not part of public API
 */

#ifndef CARLINKIT_INTERNAL_H
#define CARLINKIT_INTERNAL_H

#include <pthread.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <libusb-1.0/libusb.h>

#include "carlinkit/carlinkit.h"
#include "protocol.h"

/*
 * Default timeout values (milliseconds)
 */
#define CARLINKIT_DEFAULT_USB_READ_TIMEOUT   100
#define CARLINKIT_DEFAULT_USB_WRITE_TIMEOUT  1000
#define CARLINKIT_DEFAULT_CONNECT_TIMEOUT    30000
#define CARLINKIT_DEFAULT_HEARTBEAT_INTERVAL 2000
#define CARLINKIT_DEFAULT_PHONE_READY_MS     8000
#define CARLINKIT_DEFAULT_PHONE_RETRIES	     5

/* How much longer carlinkit_start() waits for a phone that is connecting */
#define CARLINKIT_PHONE_CONNECTING_MS 30000

/*
 * How long the dongle is left alone after it has come back from a reset.  The
 * tests build the library with a shorter wait.
 */
#ifndef CARLINKIT_RESET_SETTLE_MS
#define CARLINKIT_RESET_SETTLE_MS 500
#endif

/*
 * How long the dongle is left alone after it was closed, before it is reset.
 * A reset that comes sooner does not restart the tested dongle: it stays on
 * the bus and does not announce its phone again.  The tests build the library
 * with a shorter wait.
 */
#ifndef CARLINKIT_CLOSE_SETTLE_MS
#define CARLINKIT_CLOSE_SETTLE_MS 1000
#endif

/*
 * Configuration limits
 */
#define CARLINKIT_MIN_WIDTH  320
#define CARLINKIT_MAX_WIDTH  3840
#define CARLINKIT_MIN_HEIGHT 240
#define CARLINKIT_MAX_HEIGHT 2160
#define CARLINKIT_MIN_FPS    1
#define CARLINKIT_MAX_FPS    60

/* Longest box name and icon label; both must fit in airplay.conf */
#define CARLINKIT_MAX_NAME_LEN 200
/* What the dongle's own application sends at most */
#define CARLINKIT_MAX_BOX_NAME_LEN    16
#define CARLINKIT_MAX_DEVICE_NAME_LEN 15

/*
 * FPS calculation window
 */
#define CARLINKIT_FPS_WINDOW_MS 1000

/*
 * Longest volume ramp accepted from the dongle, in seconds
 */
#define CARLINKIT_MAX_VOLUME_RAMP_S 10.0f

/*
 * Give up on the connection after this many writes in a row have timed out: a
 * dongle that hangs stays on the bus, and reads from it look like those from
 * one that has nothing to send
 */
#define CARLINKIT_MAX_WRITE_TIMEOUTS 3

/*
 * Maximum payload size (16 MiB) - reject messages claiming more than this
 */
#define CARLINKIT_MAX_PAYLOAD_SIZE (16 * 1024 * 1024)

/*
 * Logging macros
 */
#define log_at(level, ...) carlinkit_log_internal(level, __func__, __VA_ARGS__)
#define log_error(...)	   log_at(CARLINKIT_LOG_ERROR, __VA_ARGS__)
#define log_warn(...)	   log_at(CARLINKIT_LOG_WARN, __VA_ARGS__)
#define log_info(...)	   log_at(CARLINKIT_LOG_INFO, __VA_ARGS__)
#define log_debug(...)	   log_at(CARLINKIT_LOG_DEBUG, __VA_ARGS__)
#define log_trace(...)	   log_at(CARLINKIT_LOG_TRACE, __VA_ARGS__)

void carlinkit_log_internal(enum carlinkit_log_level level, const char *func,
			    const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));

/*
 * Global logging state
 */
extern _Atomic enum carlinkit_log_level g_log_level;
extern carlinkit_log_cb g_log_callback;
extern void *g_log_user;
extern pthread_mutex_t g_log_lock;

/*
 * USB context
 */
struct carlinkit_usb {
	libusb_device_handle *handle;
	uint8_t ep_in;
	uint8_t ep_out;
	int interface;
	pthread_mutex_t write_lock;
	atomic_bool write_broken; /* a message was only partly sent */
	int read_stalls;	  /* in a row; only used by the reader thread */
	atomic_int write_timeouts; /* in a row */
};

int carlinkit_usb_open(struct carlinkit_usb *usb, int timeout_ms,
		       atomic_int *cancel);
void carlinkit_usb_close(struct carlinkit_usb *usb);
int carlinkit_usb_read(struct carlinkit_usb *usb, uint8_t *data, size_t len,
		       int timeout_ms);
int carlinkit_usb_write_locked(struct carlinkit_usb *usb, const uint8_t *data,
			       size_t len, int timeout_ms);

/*
 * Message queue for sync API
 */
struct carlinkit_msg_node {
	struct carlinkit_msg msg;
	struct carlinkit_msg_node *next;
};

#define CARLINKIT_QUEUE_MAX_SIZE 256

struct carlinkit_msg_queue {
	struct carlinkit_msg_node *head;
	struct carlinkit_msg_node *tail;
	size_t count;
	size_t drops;
	bool overflowing; /* dropped messages since it was last empty */
	bool closed;
	pthread_mutex_t lock;
	pthread_cond_t not_empty;
};

int carlinkit_queue_init(struct carlinkit_msg_queue *queue);
void carlinkit_queue_free(struct carlinkit_msg_queue *queue);
void carlinkit_queue_close(struct carlinkit_msg_queue *queue);
void carlinkit_queue_reset(struct carlinkit_msg_queue *queue);
void carlinkit_queue_reset_drops(struct carlinkit_msg_queue *queue);
int carlinkit_queue_push(struct carlinkit_msg_queue *queue,
			 const struct carlinkit_msg *msg);
int carlinkit_queue_pop(struct carlinkit_msg_queue *queue,
			struct carlinkit_msg *msg, int timeout_ms);

/*
 * Statistics tracking
 */
struct carlinkit_stats_internal {
	atomic_uint_fast64_t video_bytes;
	atomic_uint_fast64_t audio_bytes;
	atomic_uint_fast64_t video_frames;
	atomic_uint_fast64_t audio_packets;
	atomic_uint_fast32_t usb_read_errors;
	atomic_uint_fast32_t usb_write_errors;
	atomic_uint_fast32_t protocol_errors;
	uint64_t start_time_ms;

	/* FPS tracking */
	uint32_t fps_frame_count;
	uint64_t fps_last_time_ms;
	uint32_t fps_current;
	uint64_t fps_total_frames;
	pthread_mutex_t fps_lock;
};

int carlinkit_stats_init(struct carlinkit_stats_internal *stats);
void carlinkit_stats_reset(struct carlinkit_stats_internal *stats);
void carlinkit_stats_video_frame(struct carlinkit_stats_internal *stats,
				 size_t bytes);
uint32_t
carlinkit_stats_fps_current(const struct carlinkit_stats_internal *stats,
			    uint64_t now);
void carlinkit_stats_audio_packet(struct carlinkit_stats_internal *stats,
				  size_t bytes);
void carlinkit_stats_usb_read_error(struct carlinkit_stats_internal *stats);
void carlinkit_stats_usb_write_error(struct carlinkit_stats_internal *stats);
void carlinkit_stats_protocol_error(struct carlinkit_stats_internal *stats);

/* Phones kept of a list; what a dongle lists beyond them is left out */
#define CARLINKIT_MAX_PAIRED 32

/*
 * What the dongle says about itself and its phones, see info.c.  A string
 * is NULL until the dongle has sent it.  Protected by state_lock.
 */
struct carlinkit_info {
	/* The dongle, until the connection to it ends */
	char *box_type;
	char *product_type;
	char *hw_version;
	uint8_t wifi_channel; /* 0 if not known */

	/* The phones it is paired with, for as long */
	struct carlinkit_paired_phone *paired;
	size_t paired_count;

	/* The phone that is connected, until it leaves or is replaced */
	char *phone_link_type;
	char *phone_model;
	char *phone_os_version;
	char *phone_address; /* NULL on a cable */
	char *phone_name;    /* NULL on a cable */
	enum carlinkit_phone_link phone_link;
};

/*
 * Main context structure
 */
struct carlinkit_ctx {
	/* Configuration */
	struct carlinkit_config config;
	char *box_name;
	/* Empty if the dongle keeps its own */
	char bt_name[CARLINKIT_MAX_DEVICE_NAME_LEN + 1];
	char wifi_name[CARLINKIT_MAX_DEVICE_NAME_LEN + 1];

	/* State */
	enum carlinkit_state state;
	enum carlinkit_phone_type phone_type;
	bool phone_plugged; /* whatever the type, CARLINKIT_PHONE_OTHER too */
	bool phone_connecting; /* a wireless connection attempt is open */
	pthread_mutex_t state_lock;
	/*
	 * Held from before a change of state until the application has been
	 * told of it, so that two threads cannot tell their changes in the
	 * wrong order.  Taken before state_lock, which is released for the
	 * callback while this one is not.
	 */
	pthread_mutex_t notify_lock;

	/* USB */
	struct carlinkit_usb usb;

	/*
	 * Lifecycle: connect, start, stop, disconnect and free hold
	 * lifecycle_lock.  The last three first raise 'cancel', which makes a
	 * connect or start in progress give up and release the lock.
	 */
	pthread_mutex_t lifecycle_lock;
	const struct carlinkit_ctx *outer_ctx; /* see g_current_ctx */
	atomic_int cancel;

	/* Threading */
	pthread_t reader_thread;
	pthread_t heartbeat_thread;
	atomic_bool reader_running;
	atomic_bool heartbeat_running;
	bool reader_created;
	bool heartbeat_created;
	int stop_pipe[2];

	/* Whether a session was started on this connection, after which the
	 * dongle must be reset to announce its phone again; protected by
	 * lifecycle_lock */
	bool connection_used;

	/* Session, from start until stop; protected by state_lock */
	bool session_active;
	bool async_mode;
	struct carlinkit_callbacks callbacks;

	/* Trace; protected by state_lock */
	carlinkit_trace_cb trace_cb;
	void *trace_user;

	/* Sync mode */
	struct carlinkit_msg_queue msg_queue;

	/* Buffers */
	uint8_t *send_buf;
	size_t send_buf_size;

	/* Dongle info (cached from wire messages) */
	char *dongle_firmware_version;
	char *dongle_bt_address;
	char *dongle_bt_name;
	char *dongle_wifi_name;
	struct carlinkit_info info;

	/*
	 * Media info, merged from the dongle's updates.  Owns its strings.
	 * Only used by the reader thread, or while it is not running.
	 */
	struct carlinkit_media_info media;

	/* Statistics */
	struct carlinkit_stats_internal stats;
};

/*
 * Protocol functions
 */
int carlinkit_send_header(struct carlinkit_ctx *ctx, uint32_t type,
			  uint32_t length);
int carlinkit_send_message(struct carlinkit_ctx *ctx, uint32_t type,
			   const uint8_t *data, size_t len);
void carlinkit_trace(struct carlinkit_ctx *ctx, bool to_dongle, uint32_t type,
		     const uint8_t *payload, size_t len);

/*
 * Initialization sequence
 */
int carlinkit_init_sequence(struct carlinkit_ctx *ctx);
int carlinkit_send_config(struct carlinkit_ctx *ctx);
int carlinkit_send_heartbeat(struct carlinkit_ctx *ctx);

/*
 * Message processing
 */
int carlinkit_process_message(struct carlinkit_ctx *ctx,
			      const struct carlinkit_header *hdr,
			      const uint8_t *payload);
int carlinkit_process_video(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len);
int carlinkit_process_audio(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len);
void carlinkit_media_reset(struct carlinkit_ctx *ctx);
/* What a settings message was about, for carlinkit_info_settings() */
#define CARLINKIT_INFO_DONGLE 0x1u
#define CARLINKIT_INFO_PAIRED 0x2u
#define CARLINKIT_INFO_PHONE  0x4u

unsigned int carlinkit_info_settings(struct carlinkit_ctx *ctx,
				     const uint8_t *data, size_t len);
void carlinkit_info_paired(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t len);
bool carlinkit_info_dongle_snapshot(struct carlinkit_ctx *ctx,
				    struct carlinkit_dongle_info *out);
bool carlinkit_info_phone_snapshot(struct carlinkit_ctx *ctx,
				   struct carlinkit_phone_info *out);
bool carlinkit_info_paired_snapshot(struct carlinkit_ctx *ctx,
				    struct carlinkit_paired_phone **phones,
				    size_t *count);
void carlinkit_info_paired_free(struct carlinkit_paired_phone *paired,
				size_t count);
void carlinkit_info_phone_reset(struct carlinkit_ctx *ctx);
void carlinkit_info_phone_link(struct carlinkit_ctx *ctx,
			       enum carlinkit_phone_link link);
void carlinkit_info_reset(struct carlinkit_ctx *ctx);
void carlinkit_info_connection_reset(struct carlinkit_ctx *ctx);

/*
 * Internal helpers (non-static for testability)
 */
enum carlinkit_audio_channel map_audio_channel(uint32_t wire_type);
int map_audio_command(uint8_t wire_cmd);
uint32_t normalize_coord(uint32_t coord, uint32_t display_dim);

/*
 * Disconnect handling
 */
void carlinkit_handle_disconnect(struct carlinkit_ctx *ctx,
				 enum carlinkit_disconnect_reason reason);

/*
 * Thread functions
 */
void *carlinkit_reader_thread(void *arg);
void *carlinkit_heartbeat_thread(void *arg);

/*
 * State helpers
 */
void carlinkit_set_state(struct carlinkit_ctx *ctx, enum carlinkit_state state);

/*
 * Time utilities
 */
uint64_t carlinkit_get_time_ms(void);

/*
 * Context whose thread this is, or whose lifecycle_lock this thread holds.
 * User callbacks run in both situations, and waiting for that context's
 * threads or lock from there would deadlock.
 */
extern _Thread_local const struct carlinkit_ctx *g_current_ctx;

/*
 * Global state
 */
extern libusb_context *g_usb_ctx;
extern pthread_mutex_t g_init_lock;
extern int g_init_count;

/*
 * Hotplug.  The events of a reset between the two calls are not reported.
 */
struct watcher;

struct watcher *carlinkit_hotplug_stop_locked(void);
void carlinkit_hotplug_finish(struct watcher *w);
void carlinkit_hotplug_reset_begin(libusb_device *dev);
void carlinkit_hotplug_reset_end(libusb_device *dev);

/*
 * Utility macros
 */
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define MAX(a, b)     ((a) > (b) ? (a) : (b))

#endif /* CARLINKIT_INTERNAL_H */
