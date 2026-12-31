/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Reader thread, heartbeat, and message processing
 */

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <endian.h>

#include "internal.h"

/*
 * Snapshot the callbacks.  Returns true in async mode.  In sync mode all
 * callbacks are NULL and messages go to the queue instead.
 */
static bool get_callbacks(struct carlinkit_ctx *ctx,
			  struct carlinkit_callbacks *cb)
{
	bool async;

	memset(cb, 0, sizeof(*cb));

	pthread_mutex_lock(&ctx->state_lock);
	async = ctx->async_mode;
	if (async)
		*cb = ctx->callbacks;
	pthread_mutex_unlock(&ctx->state_lock);

	return async;
}

/*
 * Queue a message for sync mode.  Takes ownership of its data.
 */
static int queue_msg(struct carlinkit_ctx *ctx, struct carlinkit_msg *msg)
{
	int ret = carlinkit_queue_push(&ctx->msg_queue, msg);

	if (ret != CARLINKIT_OK)
		carlinkit_msg_free(msg);

	return ret;
}

/*
 * Process video data
 */
int carlinkit_process_video(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len)
{
	struct carlinkit_video_header *vhdr;
	const uint8_t *video_data;
	size_t video_len;
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };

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
	if (get_callbacks(ctx, &cb)) {
		if (cb.on_video)
			cb.on_video(ctx, video_data, video_len, 0,
				    cb.user_data);
		return CARLINKIT_OK;
	}

	msg.type = CARLINKIT_MSG_VIDEO;
	msg.video.nal_data = malloc(video_len);
	if (!msg.video.nal_data)
		return CARLINKIT_ERR_NOMEM;
	memcpy(msg.video.nal_data, video_data, video_len);
	msg.video.nal_len = video_len;

	return queue_msg(ctx, &msg);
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
	if (wire_cmd >= CARLINKIT_AUDIO_OUTPUT_START &&
	    wire_cmd <= CARLINKIT_AUDIO_ALERT_STOP)
		return (int)wire_cmd;
	return -1;
}

/*
 * Deliver an audio command to the application
 */
static void deliver_audio_command(struct carlinkit_ctx *ctx,
				  enum carlinkit_audio_command cmd,
				  enum carlinkit_audio_channel channel)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_audio_command)
			cb.on_audio_command(ctx, cmd, channel, cb.user_data);
		return;
	}

	msg.type = CARLINKIT_MSG_AUDIO_COMMAND;
	msg.audio_cmd.command = cmd;
	msg.audio_cmd.channel = channel;
	queue_msg(ctx, &msg);
}

/*
 * Deliver a volume change to the application.  The dongle gives the ramp time
 * in seconds.
 */
static void deliver_audio_volume(struct carlinkit_ctx *ctx,
				 enum carlinkit_audio_channel channel,
				 float volume, float duration)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };
	uint32_t duration_ms;

	if (!isfinite(volume) || !isfinite(duration)) {
		log_warn("audio volume is not a number");
		return;
	}

	if (volume < 0.0f)
		volume = 0.0f;
	else if (volume > 1.0f)
		volume = 1.0f;

	if (duration < 0.0f)
		duration = 0.0f;
	else if (duration > CARLINKIT_MAX_VOLUME_RAMP_S)
		duration = CARLINKIT_MAX_VOLUME_RAMP_S;
	duration_ms = (uint32_t)(duration * 1000.0f);

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_audio_volume)
			cb.on_audio_volume(ctx, channel, volume, duration_ms,
					   cb.user_data);
		return;
	}

	msg.type = CARLINKIT_MSG_AUDIO_VOLUME;
	msg.audio_volume.channel = channel;
	msg.audio_volume.volume = volume;
	msg.audio_volume.duration_ms = duration_ms;
	queue_msg(ctx, &msg);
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
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };
	const uint8_t *pcm_data;
	size_t pcm_len;
	uint32_t decode_type;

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
		log_debug("audio command: %d channel=%d decode_type=%u "
			  "audio_type=%u",
			  cmd, info.channel, decode_type,
			  le32toh(ahdr->audio_type));
		deliver_audio_command(ctx, (enum carlinkit_audio_command)cmd,
				      info.channel);
		return CARLINKIT_OK;
	}

	/* 4-byte payload: change the volume to the one in the header */
	if (pcm_len == 4) {
		uint32_t duration_bits;
		float duration;

		memcpy(&duration_bits, pcm_data, sizeof(duration_bits));
		duration_bits = le32toh(duration_bits);
		memcpy(&duration, &duration_bits, sizeof(duration));
		log_debug("audio volume: channel=%d volume=%.2f duration=%.2f "
			  "decode_type=%u audio_type=%u",
			  info.channel, info.volume, duration, decode_type,
			  le32toh(ahdr->audio_type));
		deliver_audio_volume(ctx, info.channel, info.volume, duration);
		return CARLINKIT_OK;
	}

	if (pcm_len == 0)
		return CARLINKIT_OK;

	log_trace("audio: decode_type=%u rate=%u ch=%u len=%zu", decode_type,
		  info.sample_rate, info.channels, pcm_len);

	/* Update statistics */
	carlinkit_stats_audio_packet(&ctx->stats, pcm_len);

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_audio)
			cb.on_audio(ctx, &info, pcm_data, pcm_len,
				    cb.user_data);
		return CARLINKIT_OK;
	}

	msg.type = CARLINKIT_MSG_AUDIO;
	msg.audio.info = info;
	msg.audio.pcm_data = malloc(pcm_len);
	if (!msg.audio.pcm_data)
		return CARLINKIT_ERR_NOMEM;
	memcpy(msg.audio.pcm_data, pcm_data, pcm_len);
	msg.audio.pcm_len = pcm_len;

	return queue_msg(ctx, &msg);
}

/*
 * Media sub-types (first uint32 of payload)
 */
#define MEDIA_SUBTYPE_DATA  1
#define MEDIA_SUBTYPE_COVER 3

/* MediaPlayStatus; 2 is paused */
#define MEDIA_STATUS_PLAYING 1

/*
 * Parse four hex digits of an escaped character.  Returns -1 if invalid.
 */
static long json_hex4(const char *s)
{
	char digits[5] = { 0 };
	int i;

	for (i = 0; i < 4; i++) {
		if (!isxdigit((unsigned char)s[i]))
			return -1;
		digits[i] = s[i];
	}

	return strtol(digits, NULL, 16);
}

static char *put_utf8(char *out, uint32_t c)
{
	if (c < 0x80) {
		*out++ = (char)c;
	} else if (c < 0x800) {
		*out++ = (char)(0xC0 | c >> 6);
		*out++ = (char)(0x80 | (c & 0x3F));
	} else if (c < 0x10000) {
		*out++ = (char)(0xE0 | c >> 12);
		*out++ = (char)(0x80 | (c >> 6 & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	} else {
		*out++ = (char)(0xF0 | c >> 18);
		*out++ = (char)(0x80 | (c >> 12 & 0x3F));
		*out++ = (char)(0x80 | (c >> 6 & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	}

	return out;
}

/*
 * Decode the escapes of a JSON string in place, which never makes it longer.
 * Invalid escapes are left as they are.
 */
static void json_unescape(char *str)
{
	static const char from[] = "\"\\/bfnrt";
	static const char to[] = "\"\\/\b\f\n\r\t";
	const char *in = str;
	char *out = str;
	const char *esc;
	long c, low;

	while (*in) {
		if (in[0] != '\\' || !in[1]) {
			*out++ = *in++;
			continue;
		}

		esc = strchr(from, in[1]);
		if (esc) {
			*out++ = to[esc - from];
			in += 2;
			continue;
		}

		c = in[1] == 'u' ? json_hex4(in + 2) : -1;
		if (c < 0) {
			*out++ = *in++;
			continue;
		}
		in += 6;

		/* Characters above U+FFFF are sent as two surrogates */
		if (c >= 0xD800 && c < 0xDC00 && in[0] == '\\' &&
		    in[1] == 'u') {
			low = json_hex4(in + 2);
			if (low >= 0xDC00 && low < 0xE000) {
				c = 0x10000 + ((c - 0xD800) << 10) +
				    (low - 0xDC00);
				in += 6;
			}
		}

		/* NUL would end the string; lone surrogates are not valid */
		if (c == 0 || (c >= 0xD800 && c < 0xE000))
			c = 0xFFFD;
		out = put_utf8(out, (uint32_t)c);
	}

	*out = '\0';
}

/*
 * Extract a JSON string value for the given key.
 * Returns an allocated string with escapes decoded, which may be empty, or
 * NULL if not found.  Handles optional whitespace after colon.
 */
char *json_get_string(const char *json, const char *key)
{
	char pattern[128];
	const char *start, *end;
	char *value;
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

	value = strndup(start, (size_t)(end - start));
	if (value)
		json_unescape(value);

	return value;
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

static void set_media_string(const char **field, char *value)
{
	free((void *)*field);
	*field = value;
}

/*
 * Forget the media info
 */
void carlinkit_media_reset(struct carlinkit_ctx *ctx)
{
	set_media_string(&ctx->media.title, NULL);
	set_media_string(&ctx->media.artist, NULL);
	set_media_string(&ctx->media.album, NULL);
	set_media_string(&ctx->media.app_name, NULL);
	memset(&ctx->media, 0, sizeof(ctx->media));
}

/*
 * Take a string from an update.  A key that is absent leaves the field as it
 * is, and an empty value clears it.  Returns true if the key is present.
 */
static bool merge_media_string(const char **field, const char *json,
			       const char *key)
{
	char *value = json_get_string(json, key);

	if (!value)
		return false;

	if (!*value) {
		free(value);
		value = NULL;
	}
	set_media_string(field, value);

	return true;
}

/*
 * When the track changes, the title may come as MediaLyrics, together with
 * the artist and without the album.  The album is then that of the previous
 * track.
 */
static void merge_media_lyrics(struct carlinkit_media_info *info,
			       const char *json, bool has_album)
{
	char *lyrics = json_get_string(json, "MediaLyrics");

	if (!lyrics || !*lyrics ||
	    (info->title && strcmp(info->title, lyrics) == 0)) {
		free(lyrics);
		return;
	}

	set_media_string(&info->title, lyrics);
	if (!has_album)
		set_media_string(&info->album, NULL);
}

static char *dup_media_string(const char *str)
{
	return str ? strdup(str) : NULL;
}

/*
 * Parse JSON media info (sub-type 1).  It only holds what changed, so merge
 * it into the stored state and deliver that.
 */
static int process_media_json(struct carlinkit_ctx *ctx, const uint8_t *data,
			      size_t len)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };
	struct carlinkit_media_info *info = &ctx->media;
	const char *json;
	bool has_title, has_artist, has_album;
	long value;

	/* JSON starts after the 4-byte sub-type, must be null-terminated */
	if (len <= 4 || data[len - 1] != '\0') {
		log_warn("media JSON not null-terminated");
		return CARLINKIT_OK;
	}
	json = (const char *)(data + 4);
	log_debug("media JSON: %s", json);

	has_title = merge_media_string(&info->title, json, "MediaSongName");
	has_artist = merge_media_string(&info->artist, json, "MediaArtistName");
	has_album = merge_media_string(&info->album, json, "MediaAlbumName");
	merge_media_string(&info->app_name, json, "MediaAPPName");
	if (has_artist && !has_title)
		merge_media_lyrics(info, json, has_album);

	value = json_get_int(json, "MediaSongDuration", -1);
	if (value >= 0)
		info->duration_ms = (uint32_t)value;
	value = json_get_int(json, "MediaSongPlayTime", -1);
	if (value >= 0)
		info->position_ms = (uint32_t)value;
	value = json_get_int(json, "MediaPlayStatus", -1);
	if (value >= 0)
		info->is_playing = value == MEDIA_STATUS_PLAYING;

	log_debug("media: %s - %s (%u/%u ms)",
		  info->artist ? info->artist : "?",
		  info->title ? info->title : "?", info->position_ms,
		  info->duration_ms);

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_media)
			cb.on_media(ctx, info, cb.user_data);
		return CARLINKIT_OK;
	}

	msg.type = CARLINKIT_MSG_MEDIA;
	msg.media = *info;
	msg.media.title = dup_media_string(info->title);
	msg.media.artist = dup_media_string(info->artist);
	msg.media.album = dup_media_string(info->album);
	msg.media.app_name = dup_media_string(info->app_name);

	return queue_msg(ctx, &msg);
}

/*
 * Process album cover (sub-type 3)
 */
static int process_album_cover(struct carlinkit_ctx *ctx, const uint8_t *data,
			       size_t size)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };

	log_debug("media: album cover (%zu bytes)", size);

	if (size == 0)
		return CARLINKIT_OK;

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_album_cover)
			cb.on_album_cover(ctx, data, size, cb.user_data);
		return CARLINKIT_OK;
	}

	msg.type = CARLINKIT_MSG_ALBUM_COVER;
	msg.album_cover.data = malloc(size);
	if (!msg.album_cover.data)
		return CARLINKIT_ERR_NOMEM;
	memcpy(msg.album_cover.data, data, size);
	msg.album_cover.size = size;

	return queue_msg(ctx, &msg);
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
	case MEDIA_SUBTYPE_COVER:
		return process_album_cover(ctx, data + 4, len - 4);
	default:
		log_debug("media: unknown sub-type %u", subtype);
		return CARLINKIT_OK;
	}
}

/*
 * Record whether the dongle has a wireless connection attempt open.  The
 * phone's address in these messages is left out of the log.
 */
static void set_phone_connecting(struct carlinkit_ctx *ctx, bool connecting)
{
	log_debug("Bluetooth: %s",
		  connecting ? "phone connecting" : "attempt ended");

	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_connecting = connecting;
	pthread_mutex_unlock(&ctx->state_lock);
}

/*
 * Log how many phones the dongle is paired with: one per line, as an address
 * and a name, which are left out of the log
 */
static void log_paired_devices(const uint8_t *payload, uint32_t len)
{
	uint32_t count = 0;
	uint32_t i;

	for (i = 0; i < len; i++) {
		if (payload[i] == '\n')
			count++;
	}

	log_debug("paired devices: %u", count);
}

/*
 * Record the phone's status and deliver its type to the application
 */
static void set_phone(struct carlinkit_ctx *ctx, bool plugged,
		      enum carlinkit_phone_type type)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };

	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_plugged = plugged;
	ctx->phone_type = type;
	pthread_mutex_unlock(&ctx->state_lock);

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_phone)
			cb.on_phone(ctx, type, cb.user_data);
		return;
	}

	msg.type = CARLINKIT_MSG_PHONE;
	msg.phone = type;
	queue_msg(ctx, &msg);
}

/*
 * Process phone type message
 */
static int process_phone_type(struct carlinkit_ctx *ctx, const uint8_t *data,
			      size_t len)
{
	enum carlinkit_phone_type type;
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
		log_warn("unsupported phone type: %u", phone_type_raw);
		break;
	}

	set_phone(ctx, true, type);

	return CARLINKIT_OK;
}

/*
 * Process command message
 */
static int process_command(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t len)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };
	uint32_t value;

	if (len < sizeof(uint32_t)) {
		log_warn("command packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	memcpy(&value, data, sizeof(value));
	value = le32toh(value);

	log_debug("command: %u", value);

	if (value == CARLINKIT_CMD_REQUEST_HOST_UI) {
		log_info("request host UI (back to car)");

		if (get_callbacks(ctx, &cb)) {
			if (cb.on_request_host_ui)
				cb.on_request_host_ui(ctx, cb.user_data);
		} else {
			msg.type = CARLINKIT_MSG_REQUEST_HOST_UI;
			queue_msg(ctx, &msg);
		}

		return CARLINKIT_OK;
	}

	if (get_callbacks(ctx, &cb)) {
		if (cb.on_command)
			cb.on_command(ctx, value, cb.user_data);
	} else {
		msg.type = CARLINKIT_MSG_COMMAND;
		msg.command = value;
		queue_msg(ctx, &msg);
	}

	return CARLINKIT_OK;
}

/* How much of an unknown message's payload is logged */
#define UNKNOWN_LOG_BYTES 128

/*
 * Log a message the library has no use for, with the start of its payload
 */
static void log_unknown_message(uint32_t type, const uint8_t *payload,
				uint32_t len)
{
	char hex[2 * UNKNOWN_LOG_BYTES + 1] = "";
	uint32_t shown = MIN(len, UNKNOWN_LOG_BYTES);
	uint32_t i;

	if (carlinkit_get_log_level() < CARLINKIT_LOG_DEBUG)
		return;

	for (i = 0; i < shown; i++)
		snprintf(hex + 2 * i, 3, "%02x", payload[i]);

	log_debug("unknown message type: 0x%02X len=%u data=%s", type, len,
		  hex);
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
 * Deliver dongle info snapshot to the application.
 * Called once after all info fields for a given wire message have been cached.
 */
static void deliver_dongle_info(struct carlinkit_ctx *ctx)
{
	struct carlinkit_callbacks cb;
	struct carlinkit_msg msg = { 0 };
	struct carlinkit_dongle_info *info = &msg.dongle_info;

	msg.type = CARLINKIT_MSG_DONGLE_INFO;

	pthread_mutex_lock(&ctx->state_lock);
	if (ctx->dongle_firmware_version)
		info->firmware_version = strdup(ctx->dongle_firmware_version);
	if (ctx->dongle_bt_address)
		info->bt_address = strdup(ctx->dongle_bt_address);
	if (ctx->dongle_bt_name)
		info->bt_name = strdup(ctx->dongle_bt_name);
	if (ctx->dongle_wifi_name)
		info->wifi_name = strdup(ctx->dongle_wifi_name);
	pthread_mutex_unlock(&ctx->state_lock);

	if (!get_callbacks(ctx, &cb)) {
		queue_msg(ctx, &msg);
		return;
	}

	if (cb.on_dongle_info)
		cb.on_dongle_info(ctx, info, cb.user_data);
	carlinkit_msg_free(&msg);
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

	case CARLINKIT_WIRE_UNPLUGGED:
		log_info("phone unplugged");
		carlinkit_media_reset(ctx);
		set_phone(ctx, false, CARLINKIT_PHONE_NONE);
		break;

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

	case CARLINKIT_WIRE_SOFTWARE_VERSION:
		cache_dongle_info(ctx, &ctx->dongle_firmware_version, payload,
				  len, "firmware");
		deliver_dongle_info(ctx);
		break;

	case CARLINKIT_WIRE_BOX_SETTINGS:
		log_debug("box settings message");
		break;

	case CARLINKIT_WIRE_BT_CONNECTING:
	case CARLINKIT_WIRE_BT_LINKED:
		set_phone_connecting(ctx, true);
		break;

	case CARLINKIT_WIRE_BT_ENDED:
		set_phone_connecting(ctx, false);
		break;

	case CARLINKIT_WIRE_BT_PAIRED_LIST:
		log_paired_devices(payload, len);
		break;

	default:
		log_unknown_message(type, payload, len);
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

		rb->len += (size_t)ret;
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

	while (atomic_load(&ctx->reader_running)) {
		if (atomic_load(&ctx->usb.write_broken)) {
			log_error("connection broken by a partial write");
			carlinkit_handle_disconnect(
				ctx, CARLINKIT_DISCONNECT_USB_ERROR);
			break;
		}

		if (atomic_load(&ctx->usb.write_timeouts) >=
		    CARLINKIT_MAX_WRITE_TIMEOUTS) {
			log_error("dongle stopped taking data");
			carlinkit_handle_disconnect(
				ctx, CARLINKIT_DISCONNECT_TIMEOUT);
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

		carlinkit_trace(ctx, false, carlinkit_get_type(&hdr), payload,
				msg_len);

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
	struct pollfd stop;
	int interval_ms;
	int ret;

	g_current_ctx = ctx;
	log_info("heartbeat thread started");

	interval_ms = ctx->config.timeouts.heartbeat_ms;
	if (interval_ms <= 0)
		interval_ms = CARLINKIT_DEFAULT_HEARTBEAT_INTERVAL;

	stop.fd = ctx->stop_pipe[0];
	stop.events = POLLIN;

	while (atomic_load(&ctx->heartbeat_running)) {
		/* Wait for the interval to pass or a stop signal */
		ret = poll(&stop, 1, interval_ms);
		if (ret > 0)
			break;
		if (ret < 0)
			continue; /* interrupted */

		ret = carlinkit_send_heartbeat(ctx);
		if (ret == CARLINKIT_ERR_USB_DISCONNECTED) {
			log_warn("heartbeat: device disconnected");
			break;
		}
		if (ret != CARLINKIT_OK) {
			log_warn("heartbeat failed: %s",
				 carlinkit_strerror(ret));
		} else {
			log_trace("heartbeat sent");
		}
	}

	log_info("heartbeat thread stopped");

	return NULL;
}
