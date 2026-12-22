/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Reader thread, heartbeat, and message processing
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <unistd.h>
#include <endian.h>

#include "internal.h"

/*
 * Process video data
 */
int carlinkit_process_video(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len)
{
	struct carlinkit_video_header *vhdr;
	const uint8_t *video_data;
	size_t video_len;
	struct carlinkit_msg msg = { 0 };
	int ret;

	/* Video payload has a header before the actual H.264 data */
	if (len < sizeof(*vhdr)) {
		log_warn("video packet too short: %zu", len);
		return CARLINKIT_ERR_PROTOCOL;
	}

	vhdr = (struct carlinkit_video_header *)data;
	video_len = le32toh(vhdr->length);
	video_data = data + sizeof(*vhdr);

	/* Sanity check — avoid size_t overflow; len >= sizeof(*vhdr) here */
	if (video_len > len - sizeof(*vhdr)) {
		log_warn("video length mismatch: header says %zu, have %zu",
			 video_len, len - sizeof(*vhdr));
		video_len = len - sizeof(*vhdr);
	}

	if (video_len == 0)
		return CARLINKIT_OK;

	log_trace("video: %ux%u flags=%u len=%zu", le32toh(vhdr->width),
		  le32toh(vhdr->height), le32toh(vhdr->flags), video_len);

	/* Update statistics */
	carlinkit_stats_video_frame(&ctx->stats, video_len);

	/* Pass raw H.264 data directly - it already contains NAL units with start codes */
	carlinkit_video_cb video_cb;
	void *cb_user;
	bool async;

	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	video_cb = async ? ctx->callbacks.on_video : NULL;
	cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (video_cb) {
		video_cb(ctx, video_data, video_len, 0, cb_user);
	} else if (!async) {
		msg.type = CARLINKIT_MSG_VIDEO;
		msg.video.nal_data = malloc(video_len);
		if (!msg.video.nal_data)
			return CARLINKIT_ERR_NOMEM;
		memcpy(msg.video.nal_data, video_data, video_len);
		msg.video.nal_len = video_len;
		msg.video.nal_type = 0;

		ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
		if (ret != CARLINKIT_OK) {
			free(msg.video.nal_data);
			return ret;
		}
	}

	return CARLINKIT_OK;
}

/*
 * Map wire audio_type to public channel enum
 */
enum carlinkit_audio_channel map_audio_channel(uint32_t wire_type)
{
	switch (wire_type) {
	case CARLINKIT_AUDIO_WIRE_NAV:
		return CARLINKIT_AUDIO_NAVIGATION;
	case CARLINKIT_AUDIO_WIRE_SIRI:
		return CARLINKIT_AUDIO_SIRI;
	case CARLINKIT_AUDIO_WIRE_PHONE:
		return CARLINKIT_AUDIO_PHONE_CALL;
	default:
		return CARLINKIT_AUDIO_MEDIA;
	}
}

/*
 * Map wire command byte to public audio command enum.
 * Returns -1 if the value is not a known command.
 */
int map_audio_command(uint8_t wire_cmd)
{
	if (wire_cmd >= CARLINKIT_AUDIO_CMD_OUTPUT_START &&
	    wire_cmd <= CARLINKIT_AUDIO_CMD_ALERT_STOP)
		return (int)wire_cmd;
	return -1;
}

/*
 * Deliver an audio command to the application
 */
static int deliver_audio_command(struct carlinkit_ctx *ctx,
				 enum carlinkit_audio_command cmd,
				 enum carlinkit_audio_channel channel)
{
	carlinkit_audio_command_cb cb;
	void *cb_user;
	bool async;
	struct carlinkit_msg msg = { 0 };

	log_debug("audio command: %d channel=%d", cmd, channel);

	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	cb = async ? ctx->callbacks.on_audio_command : NULL;
	cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (cb) {
		cb(ctx, cmd, channel, cb_user);
	} else if (!async) {
		msg.type = CARLINKIT_MSG_AUDIO_COMMAND;
		msg.audio_cmd.command = cmd;
		msg.audio_cmd.channel = channel;
		carlinkit_queue_push(&ctx->msg_queue, &msg);
	}

	return CARLINKIT_OK;
}

/*
 * Process audio data
 *
 * Audio packets have a 12-byte header (decode_type, volume, audio_type)
 * followed by either:
 *   - 1 byte: stream command (start/stop)
 *   - 4 bytes: volume duration (float)
 *   - N bytes: raw PCM data
 */
int carlinkit_process_audio(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len)
{
	struct carlinkit_audio_header *ahdr;
	struct carlinkit_audio_info info;
	struct carlinkit_msg msg = { 0 };
	const uint8_t *pcm_data;
	size_t pcm_len;
	uint32_t decode_type;
	int ret;

	if (len < sizeof(*ahdr)) {
		log_warn("audio packet too short: %zu", len);
		return CARLINKIT_OK;
	}

	ahdr = (struct carlinkit_audio_header *)data;
	decode_type = le32toh(ahdr->decode_type);
	pcm_data = data + sizeof(*ahdr);
	pcm_len = len - sizeof(*ahdr);

	switch (decode_type) {
	case 1:
	case 2:
		info.sample_rate = 44100;
		info.channels = 2;
		break;
	case 3:
		info.sample_rate = 8000;
		info.channels = 1;
		break;
	case 4:
		info.sample_rate = 48000;
		info.channels = 2;
		break;
	case 5:
		info.sample_rate = 16000;
		info.channels = 1;
		break;
	case 6:
		info.sample_rate = 24000;
		info.channels = 1;
		break;
	case 7:
		info.sample_rate = 16000;
		info.channels = 2;
		break;
	default:
		info.sample_rate = 48000;
		info.channels = 2;
		break;
	}
	info.bits_per_sample = 16;

	/* Byte-swap volume float from little-endian wire format */
	{
		uint32_t vol_bits;

		memcpy(&vol_bits, &ahdr->volume, sizeof(vol_bits));
		vol_bits = le32toh(vol_bits);
		memcpy(&info.volume, &vol_bits, sizeof(info.volume));
	}

	info.channel = map_audio_channel(le32toh(ahdr->audio_type));

	/* 1-byte payload: audio stream command */
	if (pcm_len == 1) {
		int cmd = map_audio_command(pcm_data[0]);

		if (cmd < 0) {
			log_debug("unknown audio command: %d", pcm_data[0]);
			return CARLINKIT_OK;
		}
		return deliver_audio_command(
			ctx, (enum carlinkit_audio_command)cmd, info.channel);
	}

	/* 4-byte payload: volume duration (float, unused for now) */
	if (pcm_len == 4) {
		float duration;

		memcpy(&duration, pcm_data, sizeof(duration));
		log_debug("audio volume duration: %.2f", duration);
		return CARLINKIT_OK;
	}

	if (pcm_len == 0)
		return CARLINKIT_OK;

	log_trace("audio: decode_type=%u rate=%u ch=%u len=%zu", decode_type,
		  info.sample_rate, info.channels, pcm_len);

	/* Update statistics */
	carlinkit_stats_audio_packet(&ctx->stats, pcm_len);

	carlinkit_audio_cb audio_cb;
	void *audio_cb_user;
	bool audio_async;

	pthread_mutex_lock(&ctx->state_lock);
	audio_async = ctx->async_mode;
	audio_cb = audio_async ? ctx->callbacks.on_audio : NULL;
	audio_cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (audio_cb) {
		audio_cb(ctx, &info, pcm_data, pcm_len, audio_cb_user);
	} else if (!audio_async) {
		msg.type = CARLINKIT_MSG_AUDIO;
		msg.audio.info = info;
		msg.audio.pcm_data = malloc(pcm_len);
		if (!msg.audio.pcm_data)
			return CARLINKIT_ERR_NOMEM;
		memcpy(msg.audio.pcm_data, pcm_data, pcm_len);
		msg.audio.pcm_len = pcm_len;

		ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
		if (ret != CARLINKIT_OK) {
			free(msg.audio.pcm_data);
			return ret;
		}
	}

	return CARLINKIT_OK;
}

/*
 * Process media info
 */
/*
 * Media sub-types (first uint32 of payload)
 */
#define MEDIA_SUBTYPE_DATA  1
#define MEDIA_SUBTYPE_COVER 3

/*
 * Extract a JSON string value for the given key.
 * Returns a strdup'd string or NULL if not found.
 * Handles optional whitespace after colon and escaped quotes.
 */
char *json_get_string(const char *json, const char *key)
{
	char pattern[128];
	const char *start, *end;
	int len;

	len = snprintf(pattern, sizeof(pattern), "\"%s\":", key);
	if (len < 0 || (size_t)len >= sizeof(pattern))
		return NULL;

	start = strstr(json, pattern);
	if (!start)
		return NULL;

	start += len;

	/* Skip optional whitespace between colon and opening quote */
	while (*start == ' ')
		start++;

	if (*start != '"')
		return NULL;
	start++; /* skip opening quote */

	/* Find closing quote, handling escaped characters correctly.
	 * A quote is escaped if preceded by an odd number of backslashes. */
	end = start;
	while (*end) {
		if (*end == '"') {
			int bs = 0;
			const char *p = end - 1;

			while (p >= start && *p == '\\') {
				bs++;
				p--;
			}
			if (bs % 2 == 0)
				break; /* unescaped quote */
		}
		end++;
	}

	if (*end != '"')
		return NULL;

	if (end == start)
		return NULL;

	return strndup(start, end - start);
}

/*
 * Extract a JSON integer value for the given key.
 * Returns the value, or fallback if not found.
 * Expects format: "key":123
 */
long json_get_int(const char *json, const char *key, long fallback)
{
	char pattern[128];
	const char *start;
	char *endptr;
	long value;
	int len;

	len = snprintf(pattern, sizeof(pattern), "\"%s\":", key);
	if (len < 0 || (size_t)len >= sizeof(pattern))
		return fallback;

	start = strstr(json, pattern);
	if (!start)
		return fallback;

	start += len;

	/* Skip whitespace */
	while (*start == ' ')
		start++;

	/* Must be a digit or minus */
	if (*start != '-' && (*start < '0' || *start > '9'))
		return fallback;

	value = strtol(start, &endptr, 10);
	if (endptr == start)
		return fallback;

	return value;
}

/*
 * Deliver media info to callback or sync queue
 */
static int deliver_media(struct carlinkit_ctx *ctx,
			 struct carlinkit_media_info *info, char *title,
			 char *artist, char *album)
{
	struct carlinkit_msg msg = { 0 };
	int ret;

	log_debug("media: %s - %s (%u/%u ms)",
		  info->artist ? info->artist : "?",
		  info->title ? info->title : "?", info->position_ms,
		  info->duration_ms);

	carlinkit_media_cb media_cb;
	void *media_cb_user;
	bool media_async;

	pthread_mutex_lock(&ctx->state_lock);
	media_async = ctx->async_mode;
	media_cb = media_async ? ctx->callbacks.on_media : NULL;
	media_cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (media_cb) {
		media_cb(ctx, info, media_cb_user);
		free(title);
		free(artist);
		free(album);
	} else if (!media_async) {
		msg.type = CARLINKIT_MSG_MEDIA;
		msg.media.duration_ms = info->duration_ms;
		msg.media.position_ms = info->position_ms;
		msg.media.is_playing = info->is_playing;
		msg.media.title = title;
		msg.media.artist = artist;
		msg.media.album = album;

		ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
		if (ret != CARLINKIT_OK) {
			free(title);
			free(artist);
			free(album);
			return ret;
		}
	} else {
		free(title);
		free(artist);
		free(album);
	}

	return CARLINKIT_OK;
}

/*
 * Parse JSON media info (sub-type 1)
 */
static int process_media_json(struct carlinkit_ctx *ctx, const uint8_t *data,
			      size_t len)
{
	struct carlinkit_media_info info;
	char *title, *artist, *album;
	const char *json;

	/* JSON starts after the 4-byte sub-type, must be null-terminated */
	if (len <= 4 || data[len - 1] != '\0') {
		log_warn("media JSON not null-terminated");
		return CARLINKIT_OK;
	}
	json = (const char *)(data + 4);

	memset(&info, 0, sizeof(info));

	title = json_get_string(json, "MediaSongName");
	artist = json_get_string(json, "MediaArtistName");
	album = json_get_string(json, "MediaAlbumName");
	info.duration_ms = json_get_int(json, "MediaSongDuration", 0);
	info.position_ms = json_get_int(json, "MediaSongPlayTime", 0);
	info.is_playing = json_get_int(json, "MediaPlayStatus", 0) != 0;

	info.title = title;
	info.artist = artist;
	info.album = album;

	return deliver_media(ctx, &info, title, artist, album);
}

static int process_media(struct carlinkit_ctx *ctx, const uint8_t *data,
			 size_t len)
{
	uint32_t subtype;

	if (len < 4) {
		log_warn("media packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	memcpy(&subtype, data, sizeof(subtype));
	subtype = le32toh(subtype);

	switch (subtype) {
	case MEDIA_SUBTYPE_DATA:
		return process_media_json(ctx, data, len);
	case MEDIA_SUBTYPE_COVER: {
		const uint8_t *cover_data = data + 4;
		size_t cover_size = len - 4;
		int ret;

		log_debug("media: album cover (%zu bytes)", cover_size);

		if (cover_size == 0)
			return CARLINKIT_OK;

		carlinkit_album_cover_cb cover_cb;
		void *cover_cb_user;
		bool cover_async;

		pthread_mutex_lock(&ctx->state_lock);
		cover_async = ctx->async_mode;
		cover_cb = cover_async ? ctx->callbacks.on_album_cover : NULL;
		cover_cb_user = ctx->callbacks.user_data;
		pthread_mutex_unlock(&ctx->state_lock);

		if (cover_cb) {
			cover_cb(ctx, cover_data, cover_size, cover_cb_user);
		} else if (!cover_async) {
			struct carlinkit_msg msg = { 0 };

			msg.type = CARLINKIT_MSG_ALBUM_COVER;
			msg.album_cover.data = malloc(cover_size);
			if (!msg.album_cover.data)
				return CARLINKIT_ERR_NOMEM;
			memcpy(msg.album_cover.data, cover_data, cover_size);
			msg.album_cover.size = cover_size;

			ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
			if (ret != CARLINKIT_OK) {
				free(msg.album_cover.data);
				return ret;
			}
		}
		return CARLINKIT_OK;
	}
	default:
		log_debug("media: unknown sub-type %u", subtype);
		return CARLINKIT_OK;
	}
}

/*
 * Process phone type message
 */
static int process_phone_type(struct carlinkit_ctx *ctx, const uint8_t *data,
			      size_t len)
{
	enum carlinkit_phone_type type;
	struct carlinkit_msg msg = { 0 };
	uint32_t phone_type_raw;

	if (len < sizeof(uint32_t)) {
		log_warn("phone type packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	memcpy(&phone_type_raw, data, sizeof(phone_type_raw));
	phone_type_raw = le32toh(phone_type_raw);

	switch (phone_type_raw) {
	case CARLINKIT_PHONE_WIRE_CARPLAY:
		type = CARLINKIT_PHONE_CARPLAY;
		log_info("phone connected: CarPlay");
		break;
	case CARLINKIT_PHONE_WIRE_AA:
		type = CARLINKIT_PHONE_ANDROID_AUTO;
		log_info("phone connected: Android Auto");
		break;
	default:
		type = CARLINKIT_PHONE_NONE;
		log_info("phone type: %u", phone_type_raw);
		break;
	}

	carlinkit_phone_cb phone_cb;
	void *phone_cb_user;
	bool phone_async;

	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_type = type;
	phone_async = ctx->async_mode;
	phone_cb = phone_async ? ctx->callbacks.on_phone : NULL;
	phone_cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (phone_cb) {
		phone_cb(ctx, type, phone_cb_user);
	} else if (!phone_async) {
		msg.type = CARLINKIT_MSG_PHONE;
		msg.phone = type;
		carlinkit_queue_push(&ctx->msg_queue, &msg);
	}

	return CARLINKIT_OK;
}

/*
 * Process command message
 */
static int process_command(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t len)
{
	uint32_t value;
	struct carlinkit_msg msg = { 0 };

	if (len < sizeof(uint32_t)) {
		log_warn("command packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	memcpy(&value, data, sizeof(value));
	value = le32toh(value);

	log_debug("command: %u", value);

	if (value == CARLINKIT_CMD_REQUEST_HOST_UI) {
		carlinkit_request_host_ui_cb host_cb;
		void *host_cb_user;
		bool host_async;

		log_info("request host UI (back to car)");

		pthread_mutex_lock(&ctx->state_lock);
		host_async = ctx->async_mode;
		host_cb = host_async ? ctx->callbacks.on_request_host_ui : NULL;
		host_cb_user = ctx->callbacks.user_data;
		pthread_mutex_unlock(&ctx->state_lock);

		if (host_cb) {
			host_cb(ctx, host_cb_user);
		} else if (!host_async) {
			msg.type = CARLINKIT_MSG_REQUEST_HOST_UI;
			carlinkit_queue_push(&ctx->msg_queue, &msg);
		}
	}

	return CARLINKIT_OK;
}

/*
 * Cache a dongle info string (no delivery)
 */
static void cache_dongle_info(struct carlinkit_ctx *ctx, char **field,
			      const uint8_t *data, uint32_t len,
			      const char *label)
{
	char *value;

	if (len == 0)
		return;

	value = strndup((const char *)data, len);
	if (!value)
		return;

	pthread_mutex_lock(&ctx->state_lock);
	free(*field);
	*field = value;
	pthread_mutex_unlock(&ctx->state_lock);

	log_info("dongle %s: %s", label, value);
}

/*
 * Helper to free a dongle_info snapshot
 */
static void free_dongle_info_snapshot(struct carlinkit_dongle_info *info)
{
	free((void *)info->firmware_version);
	free((void *)info->manufacturer);
	free((void *)info->bt_address);
	free((void *)info->bt_name);
	free((void *)info->wifi_name);
}

/*
 * Deliver dongle info snapshot to the application.
 * Called once after all info fields for a given wire message have been cached.
 */
static void deliver_dongle_info(struct carlinkit_ctx *ctx)
{
	struct carlinkit_dongle_info info;
	struct carlinkit_msg msg = { 0 };
	carlinkit_dongle_info_cb info_cb;
	void *info_cb_user;
	bool info_async;

	pthread_mutex_lock(&ctx->state_lock);
	info.firmware_version = ctx->dongle_firmware_version ?
					strdup(ctx->dongle_firmware_version) :
					NULL;
	info.manufacturer = ctx->dongle_manufacturer ?
				    strdup(ctx->dongle_manufacturer) :
				    NULL;
	info.bt_address =
		ctx->dongle_bt_address ? strdup(ctx->dongle_bt_address) : NULL;
	info.bt_name = ctx->dongle_bt_name ? strdup(ctx->dongle_bt_name) : NULL;
	info.wifi_name =
		ctx->dongle_wifi_name ? strdup(ctx->dongle_wifi_name) : NULL;
	info_async = ctx->async_mode;
	info_cb = info_async ? ctx->callbacks.on_dongle_info : NULL;
	info_cb_user = ctx->callbacks.user_data;
	pthread_mutex_unlock(&ctx->state_lock);

	if (info_cb) {
		info_cb(ctx, &info, info_cb_user);
		free_dongle_info_snapshot(&info);
	} else if (!info_async) {
		int ret;

		msg.type = CARLINKIT_MSG_DONGLE_INFO;
		msg.dongle_info = info;
		ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
		if (ret != CARLINKIT_OK)
			free_dongle_info_snapshot(&info);
	} else {
		free_dongle_info_snapshot(&info);
	}
}

/*
 * Process incoming message
 */
int carlinkit_process_message(struct carlinkit_ctx *ctx,
			      const struct carlinkit_header *hdr,
			      const uint8_t *payload)
{
	uint32_t type = carlinkit_get_type(hdr);
	uint32_t len = carlinkit_get_length(hdr);

	switch (type) {
	case CARLINKIT_WIRE_VIDEO:
		return carlinkit_process_video(ctx, payload, len);

	case CARLINKIT_WIRE_AUDIO:
		return carlinkit_process_audio(ctx, payload, len);

	case CARLINKIT_WIRE_MEDIA:
		return process_media(ctx, payload, len);

	case CARLINKIT_WIRE_UNPLUGGED: {
		carlinkit_phone_cb unplug_cb;
		void *unplug_cb_user;
		bool unplug_async;

		log_info("phone unplugged");
		/* Notify application that phone was unplugged */
		pthread_mutex_lock(&ctx->state_lock);
		ctx->phone_type = CARLINKIT_PHONE_NONE;
		unplug_async = ctx->async_mode;
		unplug_cb = unplug_async ? ctx->callbacks.on_phone : NULL;
		unplug_cb_user = ctx->callbacks.user_data;
		pthread_mutex_unlock(&ctx->state_lock);

		if (unplug_cb) {
			unplug_cb(ctx, CARLINKIT_PHONE_NONE, unplug_cb_user);
		} else if (!unplug_async) {
			struct carlinkit_msg msg = { 0 };
			msg.type = CARLINKIT_MSG_PHONE;
			msg.phone = CARLINKIT_PHONE_NONE;
			carlinkit_queue_push(&ctx->msg_queue, &msg);
		}
		break;
	}

	case CARLINKIT_WIRE_PLUGGED:
		return process_phone_type(ctx, payload, len);

	case CARLINKIT_WIRE_OPEN:
		log_debug("open message: len=%u", len);
		break;

	case CARLINKIT_WIRE_PHASE:
		log_debug("phase message: len=%u", len);
		break;

	case CARLINKIT_WIRE_COMMAND:
		return process_command(ctx, payload, len);

	case CARLINKIT_WIRE_BT_ADDR:
		cache_dongle_info(ctx, &ctx->dongle_bt_address, payload, len,
				  "BT address");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_BT_DEVICE_NAME:
		cache_dongle_info(ctx, &ctx->dongle_bt_name, payload, len,
				  "BT name");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_WIFI_DEVICE_NAME:
		cache_dongle_info(ctx, &ctx->dongle_wifi_name, payload, len,
				  "WiFi name");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_MANUFACTURER_INFO:
		cache_dongle_info(ctx, &ctx->dongle_manufacturer, payload, len,
				  "manufacturer");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_SOFTWARE_VERSION:
		cache_dongle_info(ctx, &ctx->dongle_firmware_version, payload,
				  len, "firmware");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_BOX_SETTINGS:
		log_debug("box settings message");
		break;

	default:
		log_debug("unknown message type: 0x%02X len=%u", type, len);
		break;
	}

	return CARLINKIT_OK;
}

/*
 * Give up on a message when its payload stops arriving for this long
 */
#define PAYLOAD_STALL_MS 2000

/*
 * Give up on the connection after skipping this much data without finding a
 * valid header
 */
#define RESYNC_MAX_BYTES (1024 * 1024)

/*
 * Buffered reader - reads USB data into a large buffer to avoid
 * LIBUSB_ERROR_OVERFLOW when the device sends more than the caller needs in
 * a single USB transfer.
 *
 * Every read requests CARLINKIT_USB_BUFFER_SIZE bytes, because a request that
 * is not a multiple of the USB packet size can overflow.  The buffer is twice
 * that size, so a full request always fits behind a partial header.
 */
struct read_buffer {
	uint8_t *data;
	size_t len; /* bytes in buffer */
	size_t pos; /* current read position */
};

static void read_buf_compact(struct read_buffer *rb)
{
	if (rb->pos > 0) {
		size_t remaining = rb->len - rb->pos;

		if (remaining > 0)
			memmove(rb->data, rb->data + rb->pos, remaining);
		rb->len = remaining;
		rb->pos = 0;
	}
}

/*
 * Fill the read buffer from USB until at least 'need' bytes are available.
 * 'need' must not exceed CARLINKIT_USB_BUFFER_SIZE.
 * Returns 0 on success, negative error code on failure.
 */
static int read_buf_fill(struct read_buffer *rb, struct carlinkit_ctx *ctx,
			 size_t need)
{
	int ret;

	while (rb->len - rb->pos < need) {
		read_buf_compact(rb);

		ret = carlinkit_usb_read(&ctx->usb, rb->data + rb->len,
					 CARLINKIT_USB_BUFFER_SIZE,
					 ctx->config.timeouts.usb_read_ms);
		if (ret < 0)
			return ret;

		rb->len += ret;
	}

	return 0;
}

/*
 * Skip at least one byte, up to the next magic value or to the end of what
 * could be the start of one.  Returns the number of bytes skipped.
 */
static size_t read_buf_resync(struct read_buffer *rb)
{
	size_t start = rb->pos;

	do {
		rb->pos++;
	} while (rb->len - rb->pos >= sizeof(uint32_t) &&
		 !carlinkit_magic_valid((
			 const struct carlinkit_header *)(rb->data + rb->pos)));

	return rb->pos - start;
}

/*
 * Read a message payload.  Short stalls are waited out: abandoning a payload
 * leaves the rest of it in the stream, to be misread as headers.
 */
static int read_payload(struct read_buffer *rb, struct carlinkit_ctx *ctx,
			uint8_t *dest, size_t len)
{
	uint64_t last_data_ms = carlinkit_get_time_ms();
	size_t n;
	int ret;

	while (len > 0) {
		ret = read_buf_fill(rb, ctx, 1);
		if (ret == CARLINKIT_ERR_TIMEOUT) {
			if (!atomic_load(&ctx->reader_running))
				return CARLINKIT_ERR_INTERRUPTED;
			if (carlinkit_get_time_ms() - last_data_ms <
			    PAYLOAD_STALL_MS)
				continue;
		}
		if (ret < 0)
			return ret;

		n = MIN(rb->len - rb->pos, len);
		memcpy(dest, rb->data + rb->pos, n);
		rb->pos += n;
		dest += n;
		len -= n;
		last_data_ms = carlinkit_get_time_ms();
	}

	return CARLINKIT_OK;
}

/*
 * Check that a header is plausible.  An oversized length means the header is
 * corrupt, so it is not used to decide how much to skip.
 */
static bool header_valid(const struct carlinkit_header *hdr)
{
	return carlinkit_magic_valid(hdr) &&
	       carlinkit_get_type(hdr) ==
		       (carlinkit_get_type_check(hdr) ^ 0xFFFFFFFF) &&
	       carlinkit_get_length(hdr) <= CARLINKIT_MAX_PAYLOAD_SIZE;
}

/*
 * Reader thread main function
 */
void *carlinkit_reader_thread(void *arg)
{
	struct carlinkit_ctx *ctx = arg;
	struct carlinkit_header hdr;
	struct read_buffer rb;
	uint8_t *payload = NULL;
	size_t payload_size = 0;
	uint32_t msg_len;
	struct pollfd fds[1];
	int consecutive_errors = 0;
	size_t skipped = 0; /* bytes skipped since sync was lost */
	int ret;

	g_current_ctx = ctx;
	log_info("reader thread started");

	rb.data = malloc(2 * CARLINKIT_USB_BUFFER_SIZE);
	if (!rb.data) {
		log_error("failed to allocate read buffer");
		carlinkit_handle_disconnect(ctx,
					    CARLINKIT_DISCONNECT_USB_ERROR);
		return NULL;
	}
	rb.len = 0;
	rb.pos = 0;

	/* Set up poll for stop pipe */
	fds[0].fd = ctx->stop_pipe[0];
	fds[0].events = POLLIN;

	while (atomic_load(&ctx->reader_running)) {
		/* Check for stop signal (non-blocking) */
		ret = poll(fds, 1, 0);
		if (ret > 0 && (fds[0].revents & POLLIN)) {
			log_debug("stop signal received");
			break;
		}

		if (atomic_load(&ctx->usb.write_broken)) {
			log_error("connection broken by a partial write");
			carlinkit_handle_disconnect(
				ctx, CARLINKIT_DISCONNECT_USB_ERROR);
			break;
		}

		/* Fill buffer with at least a header's worth of data */
		ret = read_buf_fill(&rb, ctx, sizeof(hdr));
		if (ret == CARLINKIT_ERR_TIMEOUT) {
			consecutive_errors = 0;
			continue;
		}
		if (ret == CARLINKIT_ERR_USB_DISCONNECTED) {
			log_error("USB disconnected");
			carlinkit_handle_disconnect(
				ctx, CARLINKIT_DISCONNECT_UNPLUGGED);
			break;
		}
		if (ret != 0) {
			log_error("failed to read header: %s",
				  carlinkit_strerror(ret));
			carlinkit_stats_usb_read_error(&ctx->stats);
			consecutive_errors++;

			if (consecutive_errors >= 10) {
				log_error("too many consecutive errors");
				carlinkit_handle_disconnect(
					ctx, CARLINKIT_DISCONNECT_USB_ERROR);
				break;
			}
			continue;
		}

		consecutive_errors = 0;

		/* Only consume the header once it is known to be valid */
		memcpy(&hdr, rb.data + rb.pos, sizeof(hdr));
		if (!header_valid(&hdr)) {
			if (skipped == 0) {
				log_error("invalid header: magic=0x%08x "
					  "type=0x%08x len=%u, resyncing",
					  carlinkit_get_magic(&hdr),
					  carlinkit_get_type(&hdr),
					  carlinkit_get_length(&hdr));
				carlinkit_stats_protocol_error(&ctx->stats);
			}

			skipped += read_buf_resync(&rb);
			if (skipped > RESYNC_MAX_BYTES) {
				log_error("no valid header in %zu bytes",
					  skipped);
				carlinkit_handle_disconnect(
					ctx, CARLINKIT_DISCONNECT_USB_ERROR);
				break;
			}
			continue;
		}
		rb.pos += sizeof(hdr);

		if (skipped > 0) {
			log_warn("resynced after skipping %zu bytes", skipped);
			skipped = 0;
		}

		log_trace("recv header: type=0x%02X len=%u",
			  carlinkit_get_type(&hdr), carlinkit_get_length(&hdr));

		msg_len = carlinkit_get_length(&hdr);

		/* Read payload if present */
		if (msg_len > 0) {
			if (msg_len > payload_size) {
				free(payload);
				payload_size = msg_len;
				payload = malloc(payload_size);
				if (!payload) {
					log_error("failed to allocate payload");
					carlinkit_handle_disconnect(
						ctx,
						CARLINKIT_DISCONNECT_USB_ERROR);
					break;
				}
			}

			ret = read_payload(&rb, ctx, payload, msg_len);
			if (ret == CARLINKIT_ERR_INTERRUPTED)
				break;
			if (ret == CARLINKIT_ERR_USB_DISCONNECTED) {
				log_error("USB disconnected during payload");
				carlinkit_handle_disconnect(
					ctx, CARLINKIT_DISCONNECT_UNPLUGGED);
				break;
			}
			if (ret < 0) {
				log_error("failed to read payload: %s",
					  carlinkit_strerror(ret));
				carlinkit_stats_usb_read_error(&ctx->stats);
				continue;
			}
		}

		/* Process message — pass NULL when there is no payload
		 * so handlers don't read stale data from a prior msg */
		ret = carlinkit_process_message(ctx, &hdr,
						msg_len > 0 ? payload : NULL);
		if (ret != CARLINKIT_OK) {
			log_error("failed to process message: %s",
				  carlinkit_strerror(ret));
			carlinkit_stats_protocol_error(&ctx->stats);
		}
	}

	free(payload);
	free(rb.data);

	log_info("reader thread stopped");

	return NULL;
}

/*
 * Heartbeat thread main function
 */
void *carlinkit_heartbeat_thread(void *arg)
{
	struct carlinkit_ctx *ctx = arg;
	int interval_ms;
	int elapsed_ms;
	int ret;

	g_current_ctx = ctx;
	log_info("heartbeat thread started");

	interval_ms = ctx->config.timeouts.heartbeat_ms;
	if (interval_ms <= 0)
		interval_ms = CARLINKIT_DEFAULT_HEARTBEAT_INTERVAL;

	elapsed_ms = 0;

	while (atomic_load(&ctx->heartbeat_running)) {
		/* Sleep in short intervals to allow quick shutdown */
		usleep(100 * 1000); /* 100ms */
		elapsed_ms += 100;

		if (!atomic_load(&ctx->heartbeat_running))
			break;

		/* Send heartbeat when interval elapsed */
		if (elapsed_ms >= interval_ms) {
			elapsed_ms = 0;

			ret = carlinkit_send_heartbeat(ctx);
			if (ret == CARLINKIT_ERR_USB_DISCONNECTED) {
				log_warn("heartbeat: device disconnected");
				break;
			}
			if (ret != CARLINKIT_OK) {
				log_warn("heartbeat failed: %s",
					 carlinkit_strerror(ret));
				carlinkit_stats_usb_write_error(&ctx->stats);
			} else {
				log_trace("heartbeat sent");
			}
		}
	}

	log_info("heartbeat thread stopped");

	return NULL;
}
