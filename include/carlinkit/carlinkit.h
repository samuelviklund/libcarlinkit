/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Carlinkit dongle communication library
 *
 * Copyright (c) 2025 Samuel Viklund
 */

#ifndef CARLINKIT_H
#define CARLINKIT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * API visibility
 */
#if defined(CARLINKIT_BUILD)
#define CARLINKIT_API __attribute__((visibility("default")))
#else
#define CARLINKIT_API
#endif

/*
 * Version information
 */
#define CARLINKIT_VERSION_MAJOR 0
#define CARLINKIT_VERSION_MINOR 20
#define CARLINKIT_VERSION_PATCH 1

/*
 * Error codes
 *
 * Negative values indicate errors. Zero indicates success.
 */
enum carlinkit_error {
	CARLINKIT_OK = 0,
	CARLINKIT_ERR_NOMEM = -1000,
	CARLINKIT_ERR_INVALID_PARAM = -1001,
	CARLINKIT_ERR_NOT_FOUND = -1002,
	CARLINKIT_ERR_BUSY = -1003,
	CARLINKIT_ERR_TIMEOUT = -1004,
	CARLINKIT_ERR_IO = -1005,
	CARLINKIT_ERR_PROTOCOL = -1006,
	CARLINKIT_ERR_NOT_CONNECTED = -1007,
	CARLINKIT_ERR_ALREADY_CONNECTED = -1008,
	CARLINKIT_ERR_USB = -1009,
	CARLINKIT_ERR_ASSET_MISSING = -1010,
	CARLINKIT_ERR_ASSET_READ = -1011,
	CARLINKIT_ERR_THREAD = -1012,
	CARLINKIT_ERR_PIPE = -1013,
	CARLINKIT_ERR_INTERRUPTED = -1014,
	CARLINKIT_ERR_USB_DISCONNECTED = -1015,
	CARLINKIT_ERR_CONFIG = -1016,
};

/*
 * Disconnect reason codes
 *
 * CARLINKIT_DISCONNECT_USER and CARLINKIT_DISCONNECT_PROTOCOL are reserved:
 * the library reports neither.  A disconnect the application asked for is not
 * reported at all, and one caused by what the dongle sent is reported as
 * CARLINKIT_DISCONNECT_USB_ERROR.
 */
enum carlinkit_disconnect_reason {
	CARLINKIT_DISCONNECT_USER = 0,
	CARLINKIT_DISCONNECT_USB_ERROR = 1,
	CARLINKIT_DISCONNECT_TIMEOUT = 2,
	CARLINKIT_DISCONNECT_PROTOCOL = 3,
	CARLINKIT_DISCONNECT_UNPLUGGED = 4,
};

/*
 * Command values.  The first group is sent with carlinkit_send_command(),
 * which is also how hardware keys reach the phone.  The second is reported by
 * the dongle through on_command while a phone connects wirelessly; a dongle
 * may leave steps out.
 *
 * CARLINKIT_CMD_REJECT_PHONE also ends a call that is going on.  A dongle may
 * drop one of CARLINKIT_CMD_HOME to CARLINKIT_CMD_PREV that repeats the one
 * before it within 200 ms.
 */
enum carlinkit_command {
	CARLINKIT_CMD_SIRI = 5,
	CARLINKIT_CMD_SIRI_RELEASE = 6,
	CARLINKIT_CMD_MIC = 7,
	CARLINKIT_CMD_FRAME = 12,
	CARLINKIT_CMD_LEFT = 100,
	CARLINKIT_CMD_RIGHT = 101,
	CARLINKIT_CMD_UP = 102,
	CARLINKIT_CMD_DOWN = 103,
	CARLINKIT_CMD_SELECT_DOWN = 104,
	CARLINKIT_CMD_SELECT_UP = 105,
	CARLINKIT_CMD_BACK = 106,
	CARLINKIT_CMD_HOME = 200,
	CARLINKIT_CMD_PLAY = 201,
	CARLINKIT_CMD_PAUSE = 202,
	CARLINKIT_CMD_PLAY_PAUSE = 203,
	CARLINKIT_CMD_NEXT = 204,
	CARLINKIT_CMD_PREV = 205,
	CARLINKIT_CMD_ACCEPT_PHONE = 300,
	CARLINKIT_CMD_REJECT_PHONE = 301,

	CARLINKIT_CMD_SCANNING_DEVICE = 1003,
	CARLINKIT_CMD_DEVICE_FOUND = 1004,
	CARLINKIT_CMD_DEVICE_NOT_FOUND = 1005,
	CARLINKIT_CMD_CONNECT_DEVICE_FAILED = 1006,
	CARLINKIT_CMD_BT_CONNECTED = 1007,
	CARLINKIT_CMD_BT_DISCONNECTED = 1008,
	CARLINKIT_CMD_WIFI_CONNECTED = 1009,
	CARLINKIT_CMD_WIFI_DISCONNECTED = 1010,
};

/*
 * Audio channel types
 */
enum carlinkit_audio_channel {
	CARLINKIT_AUDIO_MEDIA = 0,
	CARLINKIT_AUDIO_NAVIGATION = 1,
	CARLINKIT_AUDIO_SIRI = 2,
	CARLINKIT_AUDIO_PHONE_CALL = 3,
};

/*
 * Audio stream commands (sent as 1-byte payloads in audio messages)
 */
enum carlinkit_audio_command {
	CARLINKIT_AUDIO_OUTPUT_START = 1,
	CARLINKIT_AUDIO_OUTPUT_STOP = 2,
	CARLINKIT_AUDIO_INPUT_CONFIG = 3,
	CARLINKIT_AUDIO_PHONECALL_START = 4,
	CARLINKIT_AUDIO_PHONECALL_STOP = 5,
	CARLINKIT_AUDIO_NAVI_START = 6,
	CARLINKIT_AUDIO_NAVI_STOP = 7,
	CARLINKIT_AUDIO_SIRI_START = 8,
	CARLINKIT_AUDIO_SIRI_STOP = 9,
	CARLINKIT_AUDIO_MEDIA_START = 10,
	CARLINKIT_AUDIO_MEDIA_STOP = 11,
	CARLINKIT_AUDIO_ALERT_START = 12,
	CARLINKIT_AUDIO_ALERT_STOP = 13,
};

/*
 * Touch action types
 */
enum carlinkit_touch_action {
	CARLINKIT_TOUCH_DOWN = 14,
	CARLINKIT_TOUCH_MOVE = 15,
	CARLINKIT_TOUCH_UP = 16,
};

/*
 * Connection state
 */
enum carlinkit_state {
	CARLINKIT_STATE_DISCONNECTED = 0,
	CARLINKIT_STATE_CONNECTING = 1,
	CARLINKIT_STATE_CONNECTED = 2,
	CARLINKIT_STATE_STREAMING = 3,
};

/*
 * Phone type connected to dongle
 *
 * CARLINKIT_PHONE_OTHER is a phone that is there in a mode the library does
 * not know, such as HiCar, ICCOA or screen mirroring.  Whether video and audio arrive from
 * one is not known.  More values may follow: do not take one for an index
 * without checking it.
 */
enum carlinkit_phone_type {
	CARLINKIT_PHONE_NONE = 0,
	CARLINKIT_PHONE_CARPLAY = 1,
	CARLINKIT_PHONE_ANDROID_AUTO = 2,
	CARLINKIT_PHONE_OTHER = 3,
};

/*
 * Log levels
 */
enum carlinkit_log_level {
	CARLINKIT_LOG_NONE = 0,
	CARLINKIT_LOG_ERROR = 1,
	CARLINKIT_LOG_WARN = 2,
	CARLINKIT_LOG_INFO = 3,
	CARLINKIT_LOG_DEBUG = 4,
	CARLINKIT_LOG_TRACE = 5,
};

/*
 * Audio format information
 */
struct carlinkit_audio_info {
	enum carlinkit_audio_channel channel;
	uint32_t sample_rate;
	uint8_t channels;
	uint8_t bits_per_sample;
	/* From the dongle's audio header.  It is 0 with normal audio, so it is
	 * not the volume to play at. */
	float volume;
};

/*
 * Dongle information
 *
 * A string is NULL until the dongle has sent it.  The box type, the product
 * type and the hardware version are the dongle's own words for what it is.
 * The tested firmware does not send its Bluetooth address, so bt_address
 * stays NULL with it.
 */
struct carlinkit_dongle_info {
	const char *firmware_version;
	const char *bt_address;
	const char *bt_name;
	const char *wifi_name;
	const char *box_type;
	const char *product_type;
	const char *hw_version;
	uint8_t wifi_channel; /* 0 if not known */
};

/*
 * How the phone that is connected reaches the dongle
 *
 * The dongle says so when it announces the phone, so the link is unknown in
 * what on_phone_info reports before on_phone.  The tested firmware marks a
 * phone on wireless and leaves a phone on a cable unmarked: a firmware that
 * marks neither has every phone reported as on a cable.
 */
enum carlinkit_phone_link {
	CARLINKIT_LINK_UNKNOWN = 0,
	CARLINKIT_LINK_CABLE = 1,
	CARLINKIT_LINK_WIRELESS = 2,
};

/*
 * What the dongle says about the phone that is connected
 *
 * It comes in parts, so this is what is known so far: at first often only
 * the link type.  A string is NULL when not known.  It is about the phone
 * that on_phone reported, and no longer holds once that phone is gone.
 */
struct carlinkit_phone_info {
	const char *link_type; /* such as "CarPlay", in the dongle's words */
	const char *model;
	const char *os_version;
	const char *bt_address; /* NULL for a phone on a cable */
	const char *bt_name;	/* NULL for a phone on a cable */
	enum carlinkit_phone_link link;
};

/*
 * A phone the dongle is paired with
 */
struct carlinkit_paired_phone {
	const char *bt_address;
	const char *name; /* NULL if it has none */
	const char *type; /* as link_type above, or NULL if not said */
};

/*
 * Media information (now playing)
 *
 * The dongle only sends what changed.  The library merges that, so this is
 * always the complete current state.  Strings are NULL when not known.
 */
struct carlinkit_media_info {
	const char *title;
	const char *artist;
	const char *album;
	const char *app_name; /* such as "Spotify" */
	uint32_t duration_ms;
	uint32_t position_ms;
	bool is_playing;
};

/*
 * Touch point for multi-touch
 */
struct carlinkit_touch_point {
	uint32_t id;
	uint32_t x;
	uint32_t y;
	enum carlinkit_touch_action action;
};

/*
 * Display configuration
 */
struct carlinkit_display_config {
	uint32_t width;
	uint32_t height;
	uint32_t fps;
};

/*
 * Timeout configuration
 */
struct carlinkit_timeout_config {
	int usb_read_ms;  /* USB read timeout (default: 100) */
	int usb_write_ms; /* USB write timeout (default: 1000) */
	int connect_ms;	  /* Connection timeout (default: 30000) */
	int heartbeat_ms; /* Heartbeat interval (default: 2000, 0=disable) */
	int phone_ready_ms; /* Phone connection timeout (default: 8000, 0=disable) */
};

/*
 * OEM icon configuration for the "back to car" button in CarPlay
 */
struct carlinkit_oem_icon {
	const uint8_t *data; /* PNG image data (NULL = no icon) */
	size_t size;	     /* Size of PNG data in bytes */
	const char *label;   /* Button label (NULL = no label) */
};

/*
 * Dongle configuration
 */
struct carlinkit_config {
	struct carlinkit_display_config display;
	struct carlinkit_timeout_config timeouts;
	struct carlinkit_oem_icon oem_icon;
	/* Name of the car on a phone that is on a cable, at most 16 bytes
	 * (default: "CarlinKit") */
	const char *box_name;
	uint32_t screen_dpi; /* Screen DPI (default: 200) */
	bool night_mode;
	/* false puts the CarPlay dock on the right, for a driver on the right;
	 * the dongle takes it when a session starts (default: true) */
	bool left_hand_drive;
	bool wireless; /* Enable wireless CarPlay/AA (default: false) */
	/* Dongle resets while carlinkit_start() waits for a phone (default: 5,
	 * 0=none) */
	int phone_retries;
	/*
	 * The names the dongle shows to phones on Bluetooth and WiFi, or NULL
	 * to leave them as they are (default).  The Bluetooth name is also the
	 * name of the car on a wireless phone.  At most 15 letters, digits,
	 * spaces, '-' and '_'.  The dongle stores a name it was given, so it
	 * stays when these are NULL again.
	 */
	const char *bt_name;
	const char *wifi_name;
};

/*
 * Statistics
 */
struct carlinkit_stats {
	uint64_t video_bytes;
	uint64_t audio_bytes;
	uint64_t video_frames;
	uint64_t audio_packets;
	uint32_t fps_current;
	uint32_t fps_average;
	uint32_t usb_read_errors;
	uint32_t usb_write_errors;
	uint32_t protocol_errors;
	uint32_t queue_drops;
	uint64_t uptime_ms;
};

/*
 * Callback function types
 */
struct carlinkit_ctx;

/*
 * Video is H.264 with start codes, passed on as the dongle sent it: one
 * message of the dongle, which may hold several NAL units.  The library does
 * not look into it, and nal_type is reserved and always 0.
 */
typedef void (*carlinkit_video_cb)(struct carlinkit_ctx *ctx,
				   const uint8_t *nal_data, size_t nal_len,
				   uint8_t nal_type, void *user);

typedef void (*carlinkit_audio_cb)(struct carlinkit_ctx *ctx,
				   const struct carlinkit_audio_info *info,
				   const uint8_t *pcm_data, size_t pcm_len,
				   void *user);

typedef void (*carlinkit_media_cb)(struct carlinkit_ctx *ctx,
				   const struct carlinkit_media_info *info,
				   void *user);

typedef void (*carlinkit_state_cb)(struct carlinkit_ctx *ctx,
				   enum carlinkit_state state, void *user);

typedef void (*carlinkit_phone_cb)(struct carlinkit_ctx *ctx,
				   enum carlinkit_phone_type type, void *user);

typedef void (*carlinkit_disconnect_cb)(struct carlinkit_ctx *ctx,
					enum carlinkit_disconnect_reason reason,
					void *user);

typedef void (*carlinkit_request_host_ui_cb)(struct carlinkit_ctx *ctx,
					     void *user);

typedef void (*carlinkit_dongle_info_cb)(
	struct carlinkit_ctx *ctx, const struct carlinkit_dongle_info *info,
	void *user);

typedef void (*carlinkit_phone_info_cb)(struct carlinkit_ctx *ctx,
					const struct carlinkit_phone_info *info,
					void *user);

/*
 * The phones the dongle is paired with, all of them each time.  The dongle
 * sends its list more than once, so the same phones may be reported again.
 * phones is NULL when count is 0.
 */
typedef void (*carlinkit_paired_phones_cb)(
	struct carlinkit_ctx *ctx, const struct carlinkit_paired_phone *phones,
	size_t count, void *user);

typedef void (*carlinkit_audio_command_cb)(struct carlinkit_ctx *ctx,
					   enum carlinkit_audio_command command,
					   enum carlinkit_audio_channel channel,
					   void *user);

/*
 * The dongle asks to change the volume of a channel, such as lowering media
 * while a navigation prompt plays and restoring it afterwards.  volume is
 * 0.0 to 1.0 of the channel's normal level, to be reached over duration_ms.
 */
typedef void (*carlinkit_audio_volume_cb)(struct carlinkit_ctx *ctx,
					  enum carlinkit_audio_channel channel,
					  float volume, uint32_t duration_ms,
					  void *user);

typedef void (*carlinkit_album_cover_cb)(struct carlinkit_ctx *ctx,
					 const uint8_t *data, size_t size,
					 void *user);

/*
 * A command from the dongle, as its number: see enum carlinkit_command for
 * the ones with a name.  The request for the host UI is not reported here but
 * through on_request_host_ui.
 */
typedef void (*carlinkit_command_cb)(struct carlinkit_ctx *ctx,
				     uint32_t command, void *user);

typedef void (*carlinkit_hotplug_cb)(bool connected, void *user);

typedef void (*carlinkit_log_cb)(enum carlinkit_log_level level,
				 const char *func, const char *message,
				 void *user);

/*
 * Callback structure for async mode
 */
struct carlinkit_callbacks {
	carlinkit_video_cb on_video;
	carlinkit_audio_cb on_audio;
	carlinkit_media_cb on_media;
	carlinkit_state_cb on_state;
	carlinkit_phone_cb on_phone;
	carlinkit_disconnect_cb on_disconnect;
	carlinkit_request_host_ui_cb on_request_host_ui;
	carlinkit_audio_command_cb on_audio_command;
	carlinkit_dongle_info_cb on_dongle_info;
	carlinkit_album_cover_cb on_album_cover;
	carlinkit_audio_volume_cb on_audio_volume;
	carlinkit_command_cb on_command;
	carlinkit_phone_info_cb on_phone_info;
	carlinkit_paired_phones_cb on_paired_phones;
	void *user_data;
};

/*
 * Message types for sync API
 */
enum carlinkit_msg_type {
	CARLINKIT_MSG_VIDEO = 1,
	CARLINKIT_MSG_AUDIO = 2,
	CARLINKIT_MSG_MEDIA = 3,
	CARLINKIT_MSG_STATE = 4,
	CARLINKIT_MSG_PHONE = 5,
	CARLINKIT_MSG_DISCONNECT = 6,
	CARLINKIT_MSG_REQUEST_HOST_UI = 7,
	CARLINKIT_MSG_AUDIO_COMMAND = 8,
	CARLINKIT_MSG_DONGLE_INFO = 9,
	CARLINKIT_MSG_ALBUM_COVER = 10,
	CARLINKIT_MSG_AUDIO_VOLUME = 11,
	CARLINKIT_MSG_COMMAND = 12,
	CARLINKIT_MSG_PHONE_INFO = 13,
	CARLINKIT_MSG_PAIRED_PHONES = 14,
};

/*
 * Message structure for sync API
 */
struct carlinkit_msg {
	enum carlinkit_msg_type type;
	union {
		struct {
			uint8_t *nal_data;
			size_t nal_len;
			uint8_t nal_type;
		} video;
		struct {
			struct carlinkit_audio_info info;
			uint8_t *pcm_data;
			size_t pcm_len;
		} audio;
		struct carlinkit_media_info media;
		enum carlinkit_state state;
		enum carlinkit_phone_type phone;
		enum carlinkit_disconnect_reason disconnect;
		struct {
			enum carlinkit_audio_command command;
			enum carlinkit_audio_channel channel;
		} audio_cmd;
		struct carlinkit_dongle_info dongle_info;
		struct {
			uint8_t *data;
			size_t size;
		} album_cover;
		struct {
			enum carlinkit_audio_channel channel;
			float volume;
			uint32_t duration_ms;
		} audio_volume;
		uint32_t command;
		struct carlinkit_phone_info phone_info;
		struct {
			struct carlinkit_paired_phone *phones;
			size_t count;
		} paired_phones;
	};
};

/*
 * Library initialization/cleanup
 *
 * Free every context with carlinkit_ctx_free() before carlinkit_exit(): a
 * context that is still connected would close its device after the USB
 * library it belongs to has been shut down.
 */
CARLINKIT_API int carlinkit_init(void);
CARLINKIT_API void carlinkit_exit(void);

/*
 * Get error string
 */
CARLINKIT_API const char *carlinkit_strerror(int error);

/*
 * Get library version string
 */
CARLINKIT_API const char *carlinkit_version(void);

/*
 * Logging configuration
 */
CARLINKIT_API void carlinkit_set_log_level(enum carlinkit_log_level level);
CARLINKIT_API enum carlinkit_log_level carlinkit_get_log_level(void);
CARLINKIT_API void carlinkit_set_log_callback(carlinkit_log_cb callback,
					      void *user);

/*
 * Trace
 *
 * The callback gets every message that crosses USB: each one the library has
 * sent (to_dongle), and each one it reads, before it is handled.  payload is
 * NULL for a message without one, and only valid until the callback returns.
 * The callback runs on the thread that sent the message or on the thread that
 * reads, and must not call the library.  NULL turns it off.
 *
 * Payloads are not for sharing unread: they hold what the phone shows and
 * plays, and the names and addresses of phones.
 */
typedef void (*carlinkit_trace_cb)(struct carlinkit_ctx *ctx, bool to_dongle,
				   uint32_t type, const uint8_t *payload,
				   size_t len, void *user);
CARLINKIT_API int carlinkit_set_trace_callback(struct carlinkit_ctx *ctx,
					       carlinkit_trace_cb callback,
					       void *user);

/*
 * Hotplug detection
 *
 * The callback runs on its own thread, and first reports a dongle that is
 * already present.  Any function can be called from it, including
 * carlinkit_connect().  Outside of the callback, carlinkit_hotplug_unregister()
 * waits for a callback in progress.
 *
 * The callback is told of a change, so never the same thing twice in a row.
 * A dongle that leaves and returns while the callback runs is reported after
 * it, in that order.  The USB reset during carlinkit_connect() is not
 * reported, but a dongle that is unplugged during it is, once the connect has
 * failed.  A dongle that no
 * application has open restarts by itself, the tested one every 13 seconds,
 * which is reported as a disconnect and a connect.
 */
CARLINKIT_API int carlinkit_hotplug_register(carlinkit_hotplug_cb callback,
					     void *user);
CARLINKIT_API void carlinkit_hotplug_unregister(void);

/*
 * Configuration helpers
 */
CARLINKIT_API void carlinkit_config_init(struct carlinkit_config *config);
CARLINKIT_API int
carlinkit_config_validate(const struct carlinkit_config *config);

/*
 * Context management
 */
CARLINKIT_API struct carlinkit_ctx *
carlinkit_ctx_new(const struct carlinkit_config *config);
CARLINKIT_API void carlinkit_ctx_free(struct carlinkit_ctx *ctx);

/*
 * Connection management
 *
 * carlinkit_stop() and carlinkit_disconnect() may be called from any thread.
 * They cancel a carlinkit_connect() or carlinkit_start() in progress, which
 * then returns CARLINKIT_ERR_INTERRUPTED, and wait for it to finish.
 *
 * None of the connect, disconnect, start and stop functions can be called from
 * a callback of the same context: they return CARLINKIT_ERR_BUSY.  Likewise,
 * carlinkit_ctx_free() does nothing there.  Signal another thread instead,
 * and return from the callback without waiting for that thread: it cannot
 * finish before the callback has returned.
 *
 * Changes of state are reported one at a time and in the order they happened,
 * through on_state or as CARLINKIT_MSG_STATE.  While on_state runs the state
 * is the one it was called with: a connection lost meanwhile is reported
 * after it returns.  So on_state must not wait for data from the dongle
 * either.
 *
 * When the connection is lost the state becomes CARLINKIT_STATE_DISCONNECTED
 * before on_disconnect is called.  Call carlinkit_connect() to reconnect,
 * unless carlinkit_start() is still running: it retries by itself, and its
 * return value tells the outcome.
 *
 * carlinkit_connect() leaves a dongle that was just closed alone for a second
 * before it resets it, as a reset that comes sooner does not make the tested
 * dongle announce its phone again.
 *
 * After a connection is lost, carlinkit_get_dongle_info() gives what was last
 * known of the dongle until carlinkit_connect() or carlinkit_disconnect().
 */
CARLINKIT_API int carlinkit_connect(struct carlinkit_ctx *ctx);
CARLINKIT_API int carlinkit_disconnect(struct carlinkit_ctx *ctx);
CARLINKIT_API enum carlinkit_state
carlinkit_get_state(struct carlinkit_ctx *ctx);
CARLINKIT_API enum carlinkit_phone_type
carlinkit_get_phone_type(struct carlinkit_ctx *ctx);
CARLINKIT_API int carlinkit_get_dongle_info(struct carlinkit_ctx *ctx,
					    struct carlinkit_dongle_info *info);
CARLINKIT_API void
carlinkit_dongle_info_free(struct carlinkit_dongle_info *info);

/*
 * Async mode (library-managed threads)
 *
 * Callbacks are only invoked from carlinkit_start() until carlinkit_stop() or
 * carlinkit_disconnect() returns.  on_state reports changes in that period.
 *
 * carlinkit_start() waits up to timeouts.phone_ready_ms for a phone.  If none
 * connects it resets the dongle and waits again, up to phone_retries times, so
 * with the defaults it can block for about a minute, and longer with a phone
 * on wireless: while one is connecting, each wait is extended by up to 30
 * seconds, so that the attempt is not cut off.  It returns CARLINKIT_OK
 * when a phone connects, and also when none did but the dongle is streaming:
 * a phone that connects later is still reported through on_phone.
 *
 * carlinkit_stop() forgets the phone.  The dongle does not announce it again
 * to a session that is started anew, and sends it no video, so the next
 * carlinkit_start() first resets the dongle to get it back, and then waits
 * for a phone as the first did.  With phone_retries or timeouts.phone_ready_ms
 * at 0 it is not reset: call carlinkit_disconnect() and carlinkit_connect()
 * before starting again.
 *
 * Callbacks for data from the dongle run on the thread that reads from USB.
 * Nothing more is read until they return, so slow work such as video decoding
 * also delays audio and belongs on another thread.  Data passed to a callback
 * is only valid until it returns.
 */
CARLINKIT_API int carlinkit_start(struct carlinkit_ctx *ctx,
				  const struct carlinkit_callbacks *callbacks);
CARLINKIT_API int carlinkit_stop(struct carlinkit_ctx *ctx);

/*
 * Sync mode (user-managed)
 *
 * Pass NULL callbacks to carlinkit_start().  After carlinkit_stop() or
 * carlinkit_disconnect(), carlinkit_recv_message() returns the remaining
 * messages and then CARLINKIT_ERR_NOT_CONNECTED, also if it was waiting.
 *
 * The queue holds a limited number of messages.  When it is full the oldest
 * video or audio message is dropped first, so that notifications are kept.
 */
CARLINKIT_API int carlinkit_recv_message(struct carlinkit_ctx *ctx,
					 struct carlinkit_msg *msg,
					 int timeout_ms);
CARLINKIT_API void carlinkit_msg_free(struct carlinkit_msg *msg);

/*
 * Input functions (thread-safe)
 *
 * All functions that send to the dongle block until the data is written, for
 * up to timeouts.usb_write_ms, and wait for each other.  If the dongle stops
 * accepting data, each call may take that long.
 *
 * Send the moves of a touch no faster than the frame rate.  The picture does
 * not follow more of them, and the tested dongle falls behind: 108 moves a
 * second were fine, at about 300 the picture kept moving after the touch had
 * ended, and from 570 the dongle stopped taking data within seconds.
 */
CARLINKIT_API int carlinkit_send_touch(struct carlinkit_ctx *ctx, uint32_t x,
				       uint32_t y,
				       enum carlinkit_touch_action action);

/*
 * At most 5 fingers, each with its own id.  The dongle's own application
 * sends a finger that goes down or lifts alone, and every finger that is down
 * for a move.  The tested dongle also took fingers going down or lifting
 * together, and one doing so while another moved.
 */
CARLINKIT_API int
carlinkit_send_multitouch(struct carlinkit_ctx *ctx,
			  const struct carlinkit_touch_point *points,
			  size_t count);

CARLINKIT_API int carlinkit_send_command(struct carlinkit_ctx *ctx,
					 uint32_t command);

/*
 * Control functions (thread-safe)
 */
CARLINKIT_API int carlinkit_set_night_mode(struct carlinkit_ctx *ctx,
					   bool enabled);
CARLINKIT_API int carlinkit_request_siri(struct carlinkit_ctx *ctx);
CARLINKIT_API int carlinkit_disconnect_phone(struct carlinkit_ctx *ctx);

/*
 * Microphone input: 16-bit PCM, mono at 8000, 16000 or 24000 Hz, or stereo at
 * 44100 or 48000 Hz.  Other rates return CARLINKIT_ERR_INVALID_PARAM.
 */
CARLINKIT_API int carlinkit_send_audio(struct carlinkit_ctx *ctx,
				       const uint8_t *pcm_data, size_t pcm_len,
				       uint32_t sample_rate);

/*
 * Statistics
 */
CARLINKIT_API int carlinkit_get_stats(struct carlinkit_ctx *ctx,
				      struct carlinkit_stats *stats);
CARLINKIT_API void carlinkit_reset_stats(struct carlinkit_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* CARLINKIT_H */
