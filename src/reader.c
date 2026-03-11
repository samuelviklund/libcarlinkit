/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Reader thread, heartbeat, and message processing
 */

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
	struct carlinkit_msg msg;
	int ret;

	/* Video payload has a header before the actual H.264 data */
	if (len < sizeof(*vhdr)) {
		log_warn("video packet too short: %zu", len);
		return CARLINKIT_ERR_PROTOCOL;
	}

	vhdr = (struct carlinkit_video_header *)data;
	video_len = le32toh(vhdr->length);
	video_data = data + sizeof(*vhdr);

	/* Sanity check */
	if (sizeof(*vhdr) + video_len > len) {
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
	if (ctx->async_mode && ctx->callbacks.on_video) {
		ctx->callbacks.on_video(ctx, video_data, video_len, 0,
					ctx->callbacks.user_data);
	} else if (!ctx->async_mode) {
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
 * Process audio data
 *
 * TODO: The audio format is not fully understood. For now we just
 * pass through the raw data. The reference implementation doesn't
 * seem to process audio at all.
 */
int carlinkit_process_audio(struct carlinkit_ctx *ctx, const uint8_t *data,
			    size_t len)
{
	struct carlinkit_audio_header *ahdr;
	struct carlinkit_audio_info info;
	struct carlinkit_msg msg;
	const uint8_t *pcm_data;
	size_t pcm_len;
	uint32_t decode_type;
	int ret;

	/* Audio packet has 12-byte header before PCM data */
	if (len < sizeof(*ahdr)) {
		log_warn("audio packet too short: %zu", len);
		return CARLINKIT_OK; /* Don't fail on audio issues */
	}

	ahdr = (struct carlinkit_audio_header *)data;
	decode_type = le32toh(ahdr->decode_type);
	pcm_data = data + sizeof(*ahdr);
	pcm_len = len - sizeof(*ahdr);

	/* Decode type determines format (from node-carplay decodeTypeMap):
	 * 1,2: 44100Hz stereo
	 * 3: 8000Hz mono
	 * 4: 48000Hz stereo
	 * 5: 16000Hz mono
	 * 6: 24000Hz mono
	 * 7: 16000Hz stereo
	 */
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
		/* Default to 48kHz stereo */
		info.sample_rate = 48000;
		info.channels = 2;
		break;
	}
	info.bits_per_sample = 16;

	/* Map wire audio_type to public enum */
	switch (le32toh(ahdr->audio_type)) {
	case CARLINKIT_AUDIO_WIRE_NAV:
		info.channel = CARLINKIT_AUDIO_NAVIGATION;
		break;
	case CARLINKIT_AUDIO_WIRE_SIRI:
		info.channel = CARLINKIT_AUDIO_SIRI;
		break;
	case CARLINKIT_AUDIO_WIRE_PHONE:
		info.channel = CARLINKIT_AUDIO_PHONE_CALL;
		break;
	default:
		info.channel = CARLINKIT_AUDIO_MEDIA;
		break;
	}

	/* Check if this is a command (1 byte) or volume change (4 bytes) instead of PCM */
	if (pcm_len == 1) {
		/* Audio command - ignore for now */
		log_debug("audio command: %d", pcm_data[0]);
		return CARLINKIT_OK;
	} else if (pcm_len == 4) {
		/* Volume duration - ignore for now */
		log_debug("audio volume duration");
		return CARLINKIT_OK;
	}

	if (pcm_len == 0)
		return CARLINKIT_OK;

	log_trace("audio: decode_type=%u rate=%u ch=%u len=%zu", decode_type,
		  info.sample_rate, info.channels, pcm_len);

	/* Update statistics */
	carlinkit_stats_audio_packet(&ctx->stats, pcm_len);

	if (ctx->async_mode && ctx->callbacks.on_audio) {
		ctx->callbacks.on_audio(ctx, &info, pcm_data, pcm_len,
					ctx->callbacks.user_data);
	} else if (!ctx->async_mode) {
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
static int process_media(struct carlinkit_ctx *ctx, const uint8_t *data,
			 size_t len)
{
	struct carlinkit_media_payload *payload;
	struct carlinkit_media_info info;
	struct carlinkit_msg msg;
	const char *ptr;
	int ret;

	if (len < sizeof(*payload)) {
		log_warn("media packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	payload = (struct carlinkit_media_payload *)data;

	memset(&info, 0, sizeof(info));
	info.duration_ms = le32toh(payload->duration_ms);
	info.position_ms = le32toh(payload->position_ms);
	info.is_playing = le32toh(payload->is_playing) != 0;

	/* Extract strings with bounds checking */
	uint32_t title_len = le32toh(payload->title_len);
	uint32_t artist_len = le32toh(payload->artist_len);
	uint32_t album_len = le32toh(payload->album_len);
	size_t strings_size = (size_t)title_len + artist_len + album_len;
	size_t avail = len - sizeof(*payload);

	if (strings_size > avail) {
		log_warn("media string lengths exceed payload (%zu > %zu)",
			 strings_size, avail);
		return CARLINKIT_ERR_PROTOCOL;
	}

	/* Extract strings as null-terminated copies since the protocol
	 * payload does not guarantee null termination */
	ptr = (const char *)(data + sizeof(*payload));

	char *title_str = NULL, *artist_str = NULL, *album_str = NULL;

	if (title_len > 0) {
		title_str = strndup(ptr, title_len);
		if (!title_str)
			return CARLINKIT_ERR_NOMEM;
		ptr += title_len;
	}
	if (artist_len > 0) {
		artist_str = strndup(ptr, artist_len);
		if (!artist_str) {
			free(title_str);
			return CARLINKIT_ERR_NOMEM;
		}
		ptr += artist_len;
	}
	if (album_len > 0) {
		album_str = strndup(ptr, album_len);
		if (!album_str) {
			free(title_str);
			free(artist_str);
			return CARLINKIT_ERR_NOMEM;
		}
	}

	info.title = title_str;
	info.artist = artist_str;
	info.album = album_str;

	log_debug("media: %s - %s (%u/%u ms)", info.artist ? info.artist : "?",
		  info.title ? info.title : "?", info.position_ms,
		  info.duration_ms);

	if (ctx->async_mode && ctx->callbacks.on_media) {
		ctx->callbacks.on_media(ctx, &info, ctx->callbacks.user_data);
		free(title_str);
		free(artist_str);
		free(album_str);
	} else if (!ctx->async_mode) {
		msg.type = CARLINKIT_MSG_MEDIA;
		msg.media.duration_ms = info.duration_ms;
		msg.media.position_ms = info.position_ms;
		msg.media.is_playing = info.is_playing;
		/* Transfer ownership of allocated strings to the message */
		msg.media.title = title_str;
		msg.media.artist = artist_str;
		msg.media.album = album_str;

		ret = carlinkit_queue_push(&ctx->msg_queue, &msg);
		if (ret != CARLINKIT_OK) {
			free(title_str);
			free(artist_str);
			free(album_str);
			return ret;
		}
	} else {
		free(title_str);
		free(artist_str);
		free(album_str);
	}

	return CARLINKIT_OK;
}

/*
 * Process phone type message
 */
static int process_phone_type(struct carlinkit_ctx *ctx, const uint8_t *data,
			      size_t len)
{
	enum carlinkit_phone_type type;
	struct carlinkit_msg msg;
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

	pthread_mutex_lock(&ctx->state_lock);
	ctx->phone_type = type;
	pthread_mutex_unlock(&ctx->state_lock);

	if (ctx->async_mode && ctx->callbacks.on_phone) {
		ctx->callbacks.on_phone(ctx, type, ctx->callbacks.user_data);
	} else if (!ctx->async_mode) {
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
	struct carlinkit_msg msg;

	if (len < sizeof(uint32_t)) {
		log_warn("command packet too short");
		return CARLINKIT_ERR_PROTOCOL;
	}

	memcpy(&value, data, sizeof(value));
	value = le32toh(value);

	log_debug("command: %u", value);

	if (value == CARLINKIT_CMD_REQUEST_HOST_UI) {
		log_info("request host UI (back to car)");

		if (ctx->async_mode && ctx->callbacks.on_request_host_ui) {
			ctx->callbacks.on_request_host_ui(
				ctx, ctx->callbacks.user_data);
		} else if (!ctx->async_mode) {
			msg.type = CARLINKIT_MSG_REQUEST_HOST_UI;
			carlinkit_queue_push(&ctx->msg_queue, &msg);
		}
	}

	return CARLINKIT_OK;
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
		/* Notify application that phone was unplugged */
		pthread_mutex_lock(&ctx->state_lock);
		ctx->phone_type = CARLINKIT_PHONE_NONE;
		pthread_mutex_unlock(&ctx->state_lock);

		if (ctx->async_mode && ctx->callbacks.on_phone) {
			ctx->callbacks.on_phone(ctx, CARLINKIT_PHONE_NONE,
						ctx->callbacks.user_data);
		} else if (!ctx->async_mode) {
			struct carlinkit_msg msg;
			msg.type = CARLINKIT_MSG_PHONE;
			msg.phone = CARLINKIT_PHONE_NONE;
			carlinkit_queue_push(&ctx->msg_queue, &msg);
		}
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
		log_debug("bluetooth address message");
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
 * Reader thread main function
 */
void *carlinkit_reader_thread(void *arg)
{
	struct carlinkit_ctx *ctx = arg;
	struct carlinkit_header hdr;
	uint8_t *payload = NULL;
	size_t payload_size = 0;
	struct pollfd fds[1];
	int consecutive_errors = 0;
	int ret;

	log_info("reader thread started");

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

		/* Read message header */
		ret = carlinkit_recv_header(ctx, &hdr,
					    ctx->config.timeouts.usb_read_ms);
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
		if (ret != CARLINKIT_OK) {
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

		/* Read payload if present */
		if (carlinkit_get_length(&hdr) > 0) {
			if (carlinkit_get_length(&hdr) > payload_size) {
				free(payload);
				payload_size = carlinkit_get_length(&hdr);
				payload = malloc(payload_size);
				if (!payload) {
					log_error("failed to allocate payload");
					break;
				}
			}

			ret = carlinkit_recv_payload(
				ctx, payload, carlinkit_get_length(&hdr),
				ctx->config.timeouts.usb_read_ms);
			if (ret == CARLINKIT_ERR_USB_DISCONNECTED) {
				log_error("USB disconnected during payload");
				carlinkit_handle_disconnect(
					ctx, CARLINKIT_DISCONNECT_UNPLUGGED);
				break;
			}
			if (ret != CARLINKIT_OK) {
				log_error("failed to read payload: %s",
					  carlinkit_strerror(ret));
				carlinkit_stats_usb_read_error(&ctx->stats);
				continue;
			}
		}

		/* Process message */
		ret = carlinkit_process_message(ctx, &hdr, payload);
		if (ret != CARLINKIT_OK) {
			log_error("failed to process message: %s",
				  carlinkit_strerror(ret));
			carlinkit_stats_protocol_error(&ctx->stats);
			/* Continue processing */
		}
	}

	free(payload);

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
			if (ret != CARLINKIT_OK) {
				log_warn("heartbeat failed: %s",
					 carlinkit_strerror(ret));
				carlinkit_stats_usb_write_error(&ctx->stats);
				/* Continue trying */
			} else {
				log_trace("heartbeat sent");
			}
		}
	}

	log_info("heartbeat thread stopped");

	return NULL;
}
