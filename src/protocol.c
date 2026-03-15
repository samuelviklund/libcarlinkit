/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Protocol implementation
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <endian.h>
#include <unistd.h>
#include <time.h>

#include "internal.h"

/*
 * Configuration "file" names sent during initialization
 */
#define FILENAME_SCREEN_DPI  "/tmp/screen_dpi"
#define FILENAME_NIGHT_MODE  "/tmp/night_mode"
#define FILENAME_HAND_DRIVE  "/tmp/hand_drive_mode"
#define FILENAME_CHARGE_MODE "/tmp/charge_mode"
#define FILENAME_BOX_NAME    "/tmp/box_name"

/*
 * OEM icon file paths on the dongle
 */
#define FILENAME_ICON_120     "/etc/icon_120x120.png"
#define FILENAME_ICON_180     "/etc/icon_180x180.png"
#define FILENAME_ICON_256     "/etc/icon_256x256.png"
#define FILENAME_AIRPLAY_CONF "/etc/airplay.conf"

/*
 * Default box name
 */
#define DEFAULT_BOX_NAME "CarlinKit"

/*
 * Protocol constants for SendOpen message
 */
#define CARLINKIT_FORMAT_H264	  5
#define CARLINKIT_PACKET_MAX	  49152
#define CARLINKIT_IBOX_VERSION	  2
#define CARLINKIT_PHONE_WORK_MODE 2

/*
 * Box settings defaults
 */
#define CARLINKIT_MEDIA_DELAY_MS 300

/*
 * Send message header
 */
int carlinkit_send_header(struct carlinkit_ctx *ctx, uint32_t type,
			  uint32_t length)
{
	struct carlinkit_header hdr;
	int ret;

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_length(&hdr, length);
	carlinkit_set_type(&hdr, type);

	pthread_mutex_lock(&ctx->usb.write_lock);
	ret = carlinkit_usb_write_locked(&ctx->usb, (uint8_t *)&hdr,
					 sizeof(hdr),
					 ctx->config.timeouts.usb_write_ms);
	pthread_mutex_unlock(&ctx->usb.write_lock);

	if (ret < 0) {
		carlinkit_stats_usb_write_error(&ctx->stats);
		return ret;
	}

	return CARLINKIT_OK;
}

/*
 * Send complete message
 *
 * For small messages, uses the shared pre-allocated send_buf under the write
 * lock.  For large messages (> send_buf_size), allocates a private buffer and
 * prepares it without the lock, only locking for the USB write itself.
 */
int carlinkit_send_message(struct carlinkit_ctx *ctx, uint32_t type,
			   const uint8_t *data, size_t len)
{
	struct carlinkit_header *hdr;
	size_t total = sizeof(*hdr) + len;
	uint8_t *buf;
	int ret;

	if (total <= ctx->send_buf_size) {
		/* Lock protects shared send_buf during both prep and write */
		pthread_mutex_lock(&ctx->usb.write_lock);

		buf = ctx->send_buf;
		hdr = (struct carlinkit_header *)buf;
		carlinkit_set_magic(hdr, CARLINKIT_MAGIC);
		carlinkit_set_length(hdr, len);
		carlinkit_set_type(hdr, type);

		if (len > 0 && data)
			memcpy(buf + sizeof(*hdr), data, len);

		ret = carlinkit_usb_write_locked(
			&ctx->usb, buf, total,
			ctx->config.timeouts.usb_write_ms);

		pthread_mutex_unlock(&ctx->usb.write_lock);
	} else {
		/* Private buffer - prepare without holding the lock */
		buf = malloc(total);
		if (!buf)
			return CARLINKIT_ERR_NOMEM;

		hdr = (struct carlinkit_header *)buf;
		carlinkit_set_magic(hdr, CARLINKIT_MAGIC);
		carlinkit_set_length(hdr, len);
		carlinkit_set_type(hdr, type);

		if (len > 0 && data)
			memcpy(buf + sizeof(*hdr), data, len);

		pthread_mutex_lock(&ctx->usb.write_lock);
		ret = carlinkit_usb_write_locked(
			&ctx->usb, buf, total,
			ctx->config.timeouts.usb_write_ms);
		pthread_mutex_unlock(&ctx->usb.write_lock);

		free(buf);
	}

	if (ret < 0) {
		carlinkit_stats_usb_write_error(&ctx->stats);
		return ret;
	}

	return CARLINKIT_OK;
}

/*
 * Receive message header
 */
int carlinkit_recv_header(struct carlinkit_ctx *ctx,
			  struct carlinkit_header *hdr, int timeout_ms)
{
	size_t remaining = sizeof(*hdr);
	size_t offset = 0;
	int ret;

	while (remaining > 0) {
		ret = carlinkit_usb_read(&ctx->usb, (uint8_t *)hdr + offset,
					 remaining, timeout_ms);
		if (ret < 0)
			return ret;

		offset += ret;
		remaining -= ret;
	}

	/* Validate magic */
	if (!carlinkit_magic_valid(hdr)) {
		log_error("invalid magic: 0x%08x", carlinkit_get_magic(hdr));
		carlinkit_stats_protocol_error(&ctx->stats);
		return CARLINKIT_ERR_PROTOCOL;
	}

	/* Validate type checksum */
	if (carlinkit_get_type(hdr) !=
	    (carlinkit_get_type_check(hdr) ^ 0xFFFFFFFF)) {
		log_error("type check mismatch: type=0x%08x check=0x%08x",
			  carlinkit_get_type(hdr),
			  carlinkit_get_type_check(hdr));
		carlinkit_stats_protocol_error(&ctx->stats);
		return CARLINKIT_ERR_PROTOCOL;
	}

	log_trace("recv header: type=0x%02X len=%u", carlinkit_get_type(hdr),
		  carlinkit_get_length(hdr));

	return CARLINKIT_OK;
}

/*
 * Receive payload
 */
int carlinkit_recv_payload(struct carlinkit_ctx *ctx, uint8_t *data, size_t len,
			   int timeout_ms)
{
	size_t remaining = len;
	size_t offset = 0;
	int ret;

	while (remaining > 0) {
		ret = carlinkit_usb_read(&ctx->usb, data + offset, remaining,
					 timeout_ms);
		if (ret < 0)
			return ret;

		offset += ret;
		remaining -= ret;
	}

	return CARLINKIT_OK;
}

/*
 * Send a configuration value as a "file"
 *
 * The dongle expects certain config values to be sent as SEND_FILE messages
 * with format:
 *   [4 bytes: name length including null]
 *   [name + null terminator]
 *   [4 bytes: content length]
 *   [content]
 */
static int send_config_file(struct carlinkit_ctx *ctx, const char *filename,
			    const void *content, size_t content_size)
{
	uint32_t name_len;
	uint32_t content_len;
	uint8_t *buf;
	size_t filename_len;
	size_t total_len;
	size_t offset;
	int ret;

	filename_len = strlen(filename) + 1; /* Include null terminator */

	/* Calculate total: name_len(4) + filename + content_len(4) + content */
	total_len = 4 + filename_len + 4 + content_size;

	buf = malloc(total_len);
	if (!buf)
		return CARLINKIT_ERR_NOMEM;

	offset = 0;

	/* Write name length (including null terminator) */
	name_len = htole32(filename_len);
	memcpy(buf + offset, &name_len, 4);
	offset += 4;

	/* Write filename with null terminator */
	memcpy(buf + offset, filename, filename_len);
	offset += filename_len;

	/* Write content length */
	content_len = htole32(content_size);
	memcpy(buf + offset, &content_len, 4);
	offset += 4;

	/* Write content */
	memcpy(buf + offset, content, content_size);

	ret = carlinkit_send_message(ctx, CARLINKIT_WIRE_FILE, buf, total_len);

	free(buf);

	if (ret == CARLINKIT_OK)
		log_debug("sent config file: %s (%zu bytes)", filename,
			  content_size);

	return ret;
}

/*
 * Send integer config value as file
 */
static int send_config_int(struct carlinkit_ctx *ctx, const char *filename,
			   int32_t value)
{
	uint32_t le_value = htole32(value);
	return send_config_file(ctx, filename, &le_value, sizeof(le_value));
}

/*
 * Send string config value as file
 */
static int send_config_string(struct carlinkit_ctx *ctx, const char *filename,
			      const char *value)
{
	return send_config_file(ctx, filename, value, strlen(value) + 1);
}

/*
 * Send display configuration
 */
int carlinkit_send_config(struct carlinkit_ctx *ctx)
{
	struct carlinkit_config_payload cfg;
	int ret;

	memset(&cfg, 0, sizeof(cfg));
	cfg.width = htole32(ctx->config.display.width);
	cfg.height = htole32(ctx->config.display.height);
	cfg.fps = htole32(ctx->config.display.fps);
	cfg.format = htole32(CARLINKIT_FORMAT_H264);
	cfg.packet_max = htole32(CARLINKIT_PACKET_MAX);
	cfg.ibox_version = htole32(CARLINKIT_IBOX_VERSION);
	cfg.phone_work_mode = htole32(CARLINKIT_PHONE_WORK_MODE);

	ret = carlinkit_send_message(ctx, CARLINKIT_WIRE_OPEN, (uint8_t *)&cfg,
				     sizeof(cfg));

	if (ret != CARLINKIT_OK)
		return ret;

	log_info("sent config: %ux%u@%u", ctx->config.display.width,
		 ctx->config.display.height, ctx->config.display.fps);

	return CARLINKIT_OK;
}

/*
 * Send command (just a single uint32 value)
 */
static int send_command_value(struct carlinkit_ctx *ctx, uint32_t value)
{
	uint32_t payload = htole32(value);

	return carlinkit_send_message(ctx, CARLINKIT_WIRE_COMMAND,
				      (uint8_t *)&payload, sizeof(payload));
}

/*
 * Send heartbeat
 */
int carlinkit_send_heartbeat(struct carlinkit_ctx *ctx)
{
	/* Heartbeat is just a header with no payload */
	return carlinkit_send_header(ctx, CARLINKIT_WIRE_HEARTBEAT, 0);
}

/*
 * Send OEM icon files and airplay.conf for the "back to car" button
 */
static int send_oem_icon(struct carlinkit_ctx *ctx)
{
	const struct carlinkit_oem_icon *icon = &ctx->config.oem_icon;
	const char *box_name;
	char conf[512];
	int ret;

	if (!icon->data || icon->size == 0)
		return CARLINKIT_OK;

	/* Send icon PNG to all three size paths */
	ret = send_config_file(ctx, FILENAME_ICON_120, icon->data, icon->size);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send icon 120x120");

	ret = send_config_file(ctx, FILENAME_ICON_180, icon->data, icon->size);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send icon 180x180");

	ret = send_config_file(ctx, FILENAME_ICON_256, icon->data, icon->size);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send icon 256x256");

	/*
	 * Build and send airplay.conf.
	 *
	 * Note: box_name and icon->label are interpolated without
	 * sanitization.  Callers must not include newlines or other
	 * control characters that could inject extra config directives.
	 */
	box_name = ctx->box_name ? ctx->box_name : DEFAULT_BOX_NAME;

	if (icon->label) {
		snprintf(conf, sizeof(conf),
			 "oemIconVisible = 1\n"
			 "name = %s\n"
			 "oemIconPath = /etc/oem_icon.png\n"
			 "oemIconLabel = %s\n",
			 box_name, icon->label);
	} else {
		snprintf(conf, sizeof(conf),
			 "oemIconVisible = 1\n"
			 "name = %s\n"
			 "oemIconPath = /etc/oem_icon.png\n",
			 box_name);
	}

	ret = send_config_file(ctx, FILENAME_AIRPLAY_CONF, conf,
			       strlen(conf) + 1);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send airplay.conf");

	log_info("OEM icon sent");

	return CARLINKIT_OK;
}

/*
 * Send box settings (JSON format) - required for touch to work
 */
static int send_box_settings(struct carlinkit_ctx *ctx)
{
	char json[256];
	uint64_t sync_time;
	struct timespec ts;

	/* Get current time in SECONDS (node-carplay getCurrentTimeInMs is actually seconds!) */
	clock_gettime(CLOCK_REALTIME, &ts);
	sync_time = (uint64_t)ts.tv_sec;

	snprintf(json, sizeof(json),
		 "{\"mediaDelay\":%d,\"syncTime\":%llu,"
		 "\"androidAutoSizeW\":%u,\"androidAutoSizeH\":%u}",
		 CARLINKIT_MEDIA_DELAY_MS, (unsigned long long)sync_time,
		 ctx->config.display.width, ctx->config.display.height);

	log_debug("sending box settings: %s", json);

	return carlinkit_send_message(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
				      (uint8_t *)json, strlen(json));
}

/*
 * Initialization sequence - matches node-carplay DongleDriver.start()
 *
 * Order is important!
 */
int carlinkit_init_sequence(struct carlinkit_ctx *ctx)
{
	const char *box_name;
	int ret;

	log_info("starting initialization sequence");

	/* 1. Send screen DPI as file */
	ret = send_config_int(ctx, FILENAME_SCREEN_DPI, ctx->config.screen_dpi);
	if (ret != CARLINKIT_OK) {
		log_error("failed to send screen DPI");
		return ret;
	}

	/* 2. Send display configuration (OPEN message) */
	ret = carlinkit_send_config(ctx);
	if (ret != CARLINKIT_OK) {
		log_error("failed to send config");
		return ret;
	}

	/* 3. Send night mode setting as file */
	ret = send_config_int(ctx, FILENAME_NIGHT_MODE,
			      ctx->config.night_mode ? 1 : 0);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send night mode");

	/* 4. Send hand drive mode setting as file */
	ret = send_config_int(ctx, FILENAME_HAND_DRIVE,
			      ctx->config.left_hand_drive ? 0 : 1);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send hand drive mode");

	/* 5. Send charge mode as file (always TRUE/1 in node-carplay) */
	ret = send_config_int(ctx, FILENAME_CHARGE_MODE, 1);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send charge mode");

	/* 6. Send box name as file */
	box_name = ctx->box_name ? ctx->box_name : DEFAULT_BOX_NAME;
	ret = send_config_string(ctx, FILENAME_BOX_NAME, box_name);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send box name");

	/* 7. Send OEM icon and airplay.conf (if configured) */
	ret = send_oem_icon(ctx);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send OEM icon");

	/* 8. Send box settings (JSON) */
	ret = send_box_settings(ctx);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send box settings");

	/* 9-10. Send WiFi commands (only in wireless mode) */
	if (ctx->config.wireless) {
		ret = send_command_value(ctx, CARLINKIT_CMD_WIFI_ENABLE);
		if (ret != CARLINKIT_OK)
			log_warn("failed to send wifiEnable command");

		ret = send_command_value(ctx, CARLINKIT_CMD_WIFI_5G);
		if (ret != CARLINKIT_OK)
			log_warn("failed to send wifi5g command");
	}

	/* 11. Send mic command (os mic, not box mic) */
	ret = send_command_value(ctx, CARLINKIT_CMD_MIC);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send mic command");

	/* 12. Send audioTransferOff command */
	ret = send_command_value(ctx, CARLINKIT_CMD_AUDIO_TRANSFER_OFF);
	if (ret != CARLINKIT_OK)
		log_warn("failed to send audioTransferOff command");

	log_info("initialization sequence complete");

	return CARLINKIT_OK;
}

/*
 * Send command (public API)
 */
int carlinkit_send_command(struct carlinkit_ctx *ctx, uint32_t command)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	return send_command_value(ctx, command);
}

/*
 * Send touch event
 */
int carlinkit_send_touch(struct carlinkit_ctx *ctx, uint32_t x, uint32_t y,
			 enum carlinkit_touch_action action)
{
	struct carlinkit_touch_payload touch;
	uint32_t norm_x, norm_y;

	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	/* Normalize coordinates to 0-10000 range */
	norm_x = (x * 10000) / ctx->config.display.width;
	norm_y = (y * 10000) / ctx->config.display.height;

	/* Clamp to valid range */
	if (norm_x > 10000)
		norm_x = 10000;
	if (norm_y > 10000)
		norm_y = 10000;

	touch.action = htole32(action);
	touch.x = htole32(norm_x);
	touch.y = htole32(norm_y);
	touch.flags = htole32(0);

	return carlinkit_send_message(ctx, CARLINKIT_WIRE_TOUCH,
				      (uint8_t *)&touch, sizeof(touch));
}

/*
 * Send multi-touch event
 */
int carlinkit_send_multitouch(struct carlinkit_ctx *ctx,
			      const struct carlinkit_touch_point *points,
			      size_t count)
{
	struct carlinkit_multitouch_header *hdr;
	struct carlinkit_multitouch_point *pts;
	uint8_t *buf;
	size_t buf_size;
	size_t i;
	int ret;

	if (!ctx || !points || count == 0 || count > 10)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	buf_size = sizeof(*hdr) + count * sizeof(*pts);
	buf = malloc(buf_size);
	if (!buf)
		return CARLINKIT_ERR_NOMEM;

	hdr = (struct carlinkit_multitouch_header *)buf;
	hdr->count = htole32(count);

	pts = (struct carlinkit_multitouch_point *)(buf + sizeof(*hdr));
	for (i = 0; i < count; i++) {
		uint32_t norm_x, norm_y;

		norm_x = (points[i].x * 10000) / ctx->config.display.width;
		norm_y = (points[i].y * 10000) / ctx->config.display.height;
		if (norm_x > 10000)
			norm_x = 10000;
		if (norm_y > 10000)
			norm_y = 10000;

		pts[i].id = htole32(points[i].id);
		pts[i].action = htole32(points[i].action);
		pts[i].x = htole32(norm_x);
		pts[i].y = htole32(norm_y);
	}

	ret = carlinkit_send_message(ctx, CARLINKIT_WIRE_MULTITOUCH, buf,
				     buf_size);

	free(buf);

	return ret;
}

/*
 * Send key event
 */
int carlinkit_send_key(struct carlinkit_ctx *ctx, enum carlinkit_key key,
		       enum carlinkit_key_action action)
{
	uint32_t payload[2];

	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	payload[0] = htole32(key);
	payload[1] = htole32(action);

	return carlinkit_send_message(ctx, CARLINKIT_WIRE_KEY,
				      (uint8_t *)payload, sizeof(payload));
}

/*
 * Set night mode
 */
int carlinkit_set_night_mode(struct carlinkit_ctx *ctx, bool enabled)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	return send_config_int(ctx, FILENAME_NIGHT_MODE, enabled ? 1 : 0);
}

/*
 * Request Siri
 */
int carlinkit_request_siri(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	return send_command_value(ctx, CARLINKIT_CMD_SIRI);
}

/*
 * Disconnect phone
 */
int carlinkit_disconnect_phone(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	/* Use the wire type to send disconnect phone message (header only, no payload) */
	return carlinkit_send_header(ctx, CARLINKIT_WIRE_DISCONNECT_PHONE, 0);
}

/*
 * Send microphone audio
 */
int carlinkit_send_audio(struct carlinkit_ctx *ctx, const uint8_t *pcm_data,
			 size_t pcm_len, uint32_t sample_rate)
{
	struct carlinkit_audio_header ahdr;
	uint8_t *buf;
	size_t buf_size;
	int ret;

	if (!ctx || !pcm_data || pcm_len == 0 ||
	    pcm_len > CARLINKIT_MAX_PAYLOAD_SIZE)
		return CARLINKIT_ERR_INVALID_PARAM;

	if (carlinkit_get_state(ctx) < CARLINKIT_STATE_CONNECTED)
		return CARLINKIT_ERR_NOT_CONNECTED;

	buf_size = sizeof(ahdr) + pcm_len;
	buf = malloc(buf_size);
	if (!buf)
		return CARLINKIT_ERR_NOMEM;

	/* Map sample rate to decode type (from node-carplay decodeTypeMap) */
	switch (sample_rate) {
	case 8000:
		ahdr.decode_type = htole32(3); /* 8kHz mono */
		break;
	case 16000:
		ahdr.decode_type = htole32(5); /* 16kHz mono */
		break;
	case 24000:
		ahdr.decode_type = htole32(6); /* 24kHz mono */
		break;
	case 44100:
		ahdr.decode_type = htole32(1); /* 44.1kHz stereo */
		break;
	case 48000:
		ahdr.decode_type = htole32(4); /* 48kHz stereo */
		break;
	default:
		ahdr.decode_type = htole32(5); /* default: 16kHz mono */
		break;
	}
	/* Byte-swap volume float to little-endian wire format */
	{
		float vol = 0.0f;
		uint32_t vol_bits;

		memcpy(&vol_bits, &vol, sizeof(vol_bits));
		vol_bits = htole32(vol_bits);
		memcpy(&ahdr.volume, &vol_bits, sizeof(ahdr.volume));
	}
	ahdr.audio_type = htole32(3);

	memcpy(buf, &ahdr, sizeof(ahdr));
	memcpy(buf + sizeof(ahdr), pcm_data, pcm_len);

	ret = carlinkit_send_message(ctx, CARLINKIT_WIRE_MIC_DATA, buf,
				     buf_size);

	free(buf);

	return ret;
}
