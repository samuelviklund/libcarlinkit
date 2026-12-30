/* SPDX-License-Identifier: MIT */
/*
 * Fuzz the processing of messages from the dongle
 *
 * The input is a mode byte, where bit 0 selects callbacks instead of the
 * queue, followed by messages: a type byte, a little-endian 16-bit length and
 * the payload.  Each payload is copied to a buffer of its own size, so
 * AddressSanitizer reports any read past its end.  corpus/process has an
 * example of each kind of message in this form, with made-up contents.
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"

static volatile unsigned int sink;

/* Read everything the library handed out */
static void touch(const void *data, size_t len)
{
	const uint8_t *bytes = data;
	unsigned int sum = 0;
	size_t i;

	for (i = 0; i < len; i++)
		sum += bytes[i];
	sink = sink + sum;
}

static void touch_str(const char *str)
{
	if (str)
		touch(str, strlen(str));
}

static void touch_media(const struct carlinkit_media_info *info)
{
	touch_str(info->title);
	touch_str(info->artist);
	touch_str(info->album);
	touch_str(info->app_name);
}

static void touch_dongle_info(const struct carlinkit_dongle_info *info)
{
	touch_str(info->firmware_version);
	touch_str(info->bt_address);
	touch_str(info->bt_name);
	touch_str(info->wifi_name);
}

static void on_video(struct carlinkit_ctx *ctx, const uint8_t *nal_data,
		     size_t nal_len, uint8_t nal_type, void *user)
{
	touch(nal_data, nal_len);
}

static void on_audio(struct carlinkit_ctx *ctx,
		     const struct carlinkit_audio_info *info,
		     const uint8_t *pcm_data, size_t pcm_len, void *user)
{
	touch(pcm_data, pcm_len);
}

static void on_audio_volume(struct carlinkit_ctx *ctx,
			    enum carlinkit_audio_channel channel, float volume,
			    uint32_t duration_ms, void *user)
{
	sink = sink + duration_ms;
}

static void on_media(struct carlinkit_ctx *ctx,
		     const struct carlinkit_media_info *info, void *user)
{
	touch_media(info);
}

static void on_dongle_info(struct carlinkit_ctx *ctx,
			   const struct carlinkit_dongle_info *info, void *user)
{
	touch_dongle_info(info);
}

static void on_album_cover(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t size, void *user)
{
	touch(data, size);
}

static void on_command(struct carlinkit_ctx *ctx, uint32_t command, void *user)
{
	sink = sink + command;
}

static const struct carlinkit_callbacks callbacks = {
	.on_video = on_video,
	.on_audio = on_audio,
	.on_audio_volume = on_audio_volume,
	.on_media = on_media,
	.on_dongle_info = on_dongle_info,
	.on_album_cover = on_album_cover,
	.on_command = on_command,
};

static void drain_queue(struct carlinkit_ctx *ctx)
{
	struct carlinkit_msg msg;

	while (carlinkit_queue_pop(&ctx->msg_queue, &msg, 0) == CARLINKIT_OK) {
		switch (msg.type) {
		case CARLINKIT_MSG_VIDEO:
			touch(msg.video.nal_data, msg.video.nal_len);
			break;
		case CARLINKIT_MSG_AUDIO:
			touch(msg.audio.pcm_data, msg.audio.pcm_len);
			break;
		case CARLINKIT_MSG_MEDIA:
			touch_media(&msg.media);
			break;
		case CARLINKIT_MSG_DONGLE_INFO:
			touch_dongle_info(&msg.dongle_info);
			break;
		case CARLINKIT_MSG_ALBUM_COVER:
			touch(msg.album_cover.data, msg.album_cover.size);
			break;
		default:
			break;
		}
		carlinkit_msg_free(&msg);
	}
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	carlinkit_set_log_level(CARLINKIT_LOG_NONE);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct carlinkit_config config;
	struct carlinkit_header hdr;
	struct carlinkit_ctx *ctx;
	uint8_t *payload;
	size_t len;

	if (size < 1)
		return 0;

	carlinkit_config_init(&config);
	ctx = carlinkit_ctx_new(&config);
	if (!ctx)
		return 0;
	if (data[0] & 1) {
		ctx->async_mode = true;
		ctx->callbacks = callbacks;
	}
	data++;
	size--;

	while (size >= 3) {
		len = MIN((size_t)data[1] | (size_t)data[2] << 8, size - 3);
		carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
		carlinkit_set_type(&hdr, data[0]);
		carlinkit_set_length(&hdr, (uint32_t)len);
		data += 3;
		size -= 3;

		/* Like the reader thread: no payload is a NULL pointer */
		payload = NULL;
		if (len > 0) {
			payload = malloc(len);
			if (!payload)
				break;
			memcpy(payload, data, len);
		}
		carlinkit_process_message(ctx, &hdr, payload);
		free(payload);
		drain_queue(ctx);

		data += len;
		size -= len;
	}

	carlinkit_ctx_free(ctx);
	return 0;
}
