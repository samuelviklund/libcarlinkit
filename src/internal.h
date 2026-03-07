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
#define CARLINKIT_DEFAULT_CONNECT_TIMEOUT    10000
#define CARLINKIT_DEFAULT_HEARTBEAT_INTERVAL 2000

/*
 * Configuration limits
 */
#define CARLINKIT_MIN_WIDTH  320
#define CARLINKIT_MAX_WIDTH  1920
#define CARLINKIT_MIN_HEIGHT 240
#define CARLINKIT_MAX_HEIGHT 1080
#define CARLINKIT_MIN_FPS    1
#define CARLINKIT_MAX_FPS    60

/*
 * Buffer pool configuration
 */
#define CARLINKIT_BUFFER_POOL_SIZE 16
#define CARLINKIT_BUFFER_SIZE	   (64 * 1024)

/*
 * FPS calculation window
 */
#define CARLINKIT_FPS_WINDOW_MS 1000

/*
 * Logging macros
 */
#define log_error(fmt, ...)                                        \
	carlinkit_log_internal(CARLINKIT_LOG_ERROR, __func__, fmt, \
			       ##__VA_ARGS__)
#define log_warn(fmt, ...) \
	carlinkit_log_internal(CARLINKIT_LOG_WARN, __func__, fmt, ##__VA_ARGS__)
#define log_info(fmt, ...) \
	carlinkit_log_internal(CARLINKIT_LOG_INFO, __func__, fmt, ##__VA_ARGS__)
#define log_debug(fmt, ...)                                        \
	carlinkit_log_internal(CARLINKIT_LOG_DEBUG, __func__, fmt, \
			       ##__VA_ARGS__)
#define log_trace(fmt, ...)                                        \
	carlinkit_log_internal(CARLINKIT_LOG_TRACE, __func__, fmt, \
			       ##__VA_ARGS__)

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
 * Ring buffer for incoming data
 */
struct carlinkit_ring {
	uint8_t *data;
	size_t size;
	size_t head;
	size_t tail;
	pthread_mutex_t lock;
	pthread_cond_t not_empty;
	pthread_cond_t not_full;
};

int carlinkit_ring_init(struct carlinkit_ring *ring, size_t size);
void carlinkit_ring_free(struct carlinkit_ring *ring);
size_t carlinkit_ring_write(struct carlinkit_ring *ring, const uint8_t *data,
			    size_t len);
size_t carlinkit_ring_read(struct carlinkit_ring *ring, uint8_t *data,
			   size_t len);
size_t carlinkit_ring_peek(struct carlinkit_ring *ring, uint8_t *data,
			   size_t len);
size_t carlinkit_ring_skip(struct carlinkit_ring *ring, size_t len);
size_t carlinkit_ring_available(struct carlinkit_ring *ring);
size_t carlinkit_ring_space(struct carlinkit_ring *ring);
int carlinkit_ring_wait_data(struct carlinkit_ring *ring, int timeout_ms);

/*
 * Buffer pool for zero-copy message passing
 */
struct carlinkit_buffer {
	uint8_t *data;
	size_t size;
	size_t len;
	atomic_int refcount;
	bool is_pooled;
};

struct carlinkit_buffer_pool {
	struct carlinkit_buffer buffers[CARLINKIT_BUFFER_POOL_SIZE];
	pthread_mutex_t lock;
	int free_count;
};

int carlinkit_buffer_pool_init(struct carlinkit_buffer_pool *pool);
void carlinkit_buffer_pool_free(struct carlinkit_buffer_pool *pool);
struct carlinkit_buffer *
carlinkit_buffer_alloc(struct carlinkit_buffer_pool *pool, size_t min_size);
void carlinkit_buffer_ref(struct carlinkit_buffer *buf);
void carlinkit_buffer_unref(struct carlinkit_buffer *buf);

/*
 * USB context
 */
struct carlinkit_usb {
	libusb_device_handle *handle;
	uint8_t ep_in;
	uint8_t ep_out;
	int interface;
	pthread_mutex_t write_lock;
	int read_timeout_ms;
	int write_timeout_ms;
};

int carlinkit_usb_open(struct carlinkit_usb *usb);
void carlinkit_usb_close(struct carlinkit_usb *usb);
int carlinkit_usb_read(struct carlinkit_usb *usb, uint8_t *data, size_t len,
		       int timeout_ms);
int carlinkit_usb_write(struct carlinkit_usb *usb, const uint8_t *data,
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
	pthread_mutex_t lock;
	pthread_cond_t not_empty;
};

int carlinkit_queue_init(struct carlinkit_msg_queue *queue);
void carlinkit_queue_free(struct carlinkit_msg_queue *queue);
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

void carlinkit_stats_init(struct carlinkit_stats_internal *stats);
void carlinkit_stats_reset(struct carlinkit_stats_internal *stats);
void carlinkit_stats_video_frame(struct carlinkit_stats_internal *stats,
				 size_t bytes);
void carlinkit_stats_audio_packet(struct carlinkit_stats_internal *stats,
				  size_t bytes);
void carlinkit_stats_usb_read_error(struct carlinkit_stats_internal *stats);
void carlinkit_stats_usb_write_error(struct carlinkit_stats_internal *stats);
void carlinkit_stats_protocol_error(struct carlinkit_stats_internal *stats);

/*
 * NAL unit parser state
 */
struct carlinkit_nal_parser {
	uint8_t *buffer;
	size_t buffer_size;
	size_t buffer_len;
	size_t scan_pos;
};

int carlinkit_nal_parser_init(struct carlinkit_nal_parser *parser);
void carlinkit_nal_parser_free(struct carlinkit_nal_parser *parser);
void carlinkit_nal_parser_reset(struct carlinkit_nal_parser *parser);
int carlinkit_nal_parser_feed(struct carlinkit_nal_parser *parser,
			      const uint8_t *data, size_t len);
int carlinkit_nal_parser_get_unit(struct carlinkit_nal_parser *parser,
				  const uint8_t **nal_data, size_t *nal_len,
				  uint8_t *nal_type);

/*
 * Main context structure
 */
struct carlinkit_ctx {
	/* Configuration */
	struct carlinkit_config config;
	char *box_name;

	/* State */
	enum carlinkit_state state;
	enum carlinkit_phone_type phone_type;
	enum carlinkit_disconnect_reason disconnect_reason;
	pthread_mutex_t state_lock;

	/* USB */
	struct carlinkit_usb usb;

	/* Threading */
	pthread_t reader_thread;
	pthread_t heartbeat_thread;
	atomic_bool reader_running;
	atomic_bool heartbeat_running;
	bool heartbeat_created;
	int stop_pipe[2];

	/* Async mode */
	bool async_mode;
	struct carlinkit_callbacks callbacks;

	/* Sync mode */
	struct carlinkit_msg_queue msg_queue;

	/* Buffers */
	struct carlinkit_buffer_pool buffer_pool;
	uint8_t *read_buf;
	uint8_t *send_buf;
	size_t send_buf_size;
	struct carlinkit_nal_parser nal_parser;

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
int carlinkit_recv_header(struct carlinkit_ctx *ctx,
			  struct carlinkit_header *hdr, int timeout_ms);
int carlinkit_recv_payload(struct carlinkit_ctx *ctx, uint8_t *data, size_t len,
			   int timeout_ms);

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
 * Global state
 */
extern libusb_context *g_usb_ctx;
extern libusb_hotplug_callback_handle g_hotplug_handle;
extern carlinkit_hotplug_cb g_hotplug_callback;
extern void *g_hotplug_user;
extern pthread_mutex_t g_init_lock;
extern int g_init_count;

/*
 * Utility macros
 */
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define MAX(a, b)     ((a) > (b) ? (a) : (b))

#endif /* CARLINKIT_INTERNAL_H */
