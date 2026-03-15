/* SPDX-License-Identifier: MIT */
/*
 * Tests for message processing functions (video, audio, dispatch)
 */

#include "test.h"
#include "internal.h"
#include <stdlib.h>
#include <string.h>

/*
 * Create a minimal context in sync mode for testing.
 * The queue and stats must be initialized so process functions work.
 */
static struct carlinkit_ctx *make_test_ctx(void)
{
	struct carlinkit_ctx *ctx = calloc(1, sizeof(*ctx));

	if (!ctx)
		return NULL;
	pthread_mutex_init(&ctx->state_lock, NULL);
	carlinkit_queue_init(&ctx->msg_queue);
	carlinkit_stats_init(&ctx->stats);
	ctx->config.display.width = 800;
	ctx->config.display.height = 480;
	ctx->config.display.fps = 30;
	ctx->async_mode = false;
	return ctx;
}

static void free_test_ctx(struct carlinkit_ctx *ctx)
{
	if (!ctx)
		return;
	carlinkit_queue_free(&ctx->msg_queue);
	pthread_mutex_destroy(&ctx->stats.fps_lock);
	pthread_mutex_destroy(&ctx->state_lock);
	free(ctx->dongle_firmware_version);
	free(ctx->dongle_manufacturer);
	free(ctx->dongle_bt_address);
	free(ctx->dongle_bt_name);
	free(ctx->dongle_wifi_name);
	free(ctx);
}

/*
 * Build a video payload: video_header + H.264 data
 */
static uint8_t *make_video_payload(size_t nal_len, size_t *out_len)
{
	struct carlinkit_video_header vhdr;
	size_t total = sizeof(vhdr) + nal_len;
	uint8_t *buf = malloc(total);

	if (!buf)
		return NULL;
	memset(&vhdr, 0, sizeof(vhdr));
	vhdr.width = htole32(800);
	vhdr.height = htole32(480);
	vhdr.flags = htole32(0);
	vhdr.length = htole32(nal_len);
	vhdr.unknown = 0;
	memcpy(buf, &vhdr, sizeof(vhdr));
	/* Fill NAL data with a pattern */
	memset(buf + sizeof(vhdr), 0xAB, nal_len);
	*out_len = total;
	return buf;
}

/*
 * Build an audio payload: audio_header + PCM data
 */
static uint8_t *make_audio_payload(uint32_t decode_type, uint32_t audio_type,
				   size_t pcm_len, size_t *out_len)
{
	struct carlinkit_audio_header ahdr;
	size_t total = sizeof(ahdr) + pcm_len;
	uint8_t *buf = malloc(total);
	float vol = 0.75f;
	uint32_t vol_bits;

	if (!buf)
		return NULL;
	ahdr.decode_type = htole32(decode_type);
	/* Store volume as little-endian float */
	memcpy(&vol_bits, &vol, sizeof(vol_bits));
	vol_bits = htole32(vol_bits);
	memcpy(&ahdr.volume, &vol_bits, sizeof(ahdr.volume));
	ahdr.audio_type = htole32(audio_type);
	memcpy(buf, &ahdr, sizeof(ahdr));
	if (pcm_len > 0)
		memset(buf + sizeof(ahdr), 0xCD, pcm_len);
	*out_len = total;
	return buf;
}

/*
 * Build an audio command payload (1-byte after header)
 */
static uint8_t *make_audio_cmd_payload(uint32_t decode_type,
				       uint32_t audio_type, uint8_t cmd,
				       size_t *out_len)
{
	struct carlinkit_audio_header ahdr;
	size_t total = sizeof(ahdr) + 1;
	uint8_t *buf = malloc(total);

	if (!buf)
		return NULL;
	memset(&ahdr, 0, sizeof(ahdr));
	ahdr.decode_type = htole32(decode_type);
	ahdr.audio_type = htole32(audio_type);
	memcpy(buf, &ahdr, sizeof(ahdr));
	buf[sizeof(ahdr)] = cmd;
	*out_len = total;
	return buf;
}

/* --- Video tests --- */

static void test_process_video_basic(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;
	int ret;

	TEST(process_video_basic);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	payload = make_video_payload(100, &payload_len);
	ASSERT_NOT_NULL(payload);

	ret = carlinkit_process_video(ctx, payload, payload_len);
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* Verify message landed in queue */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_VIDEO);
	ASSERT_EQ(msg.video.nal_len, 100);
	ASSERT_NOT_NULL(msg.video.nal_data);
	ASSERT_EQ(msg.video.nal_data[0], 0xAB);

	carlinkit_msg_free(&msg);
	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_video_too_short(void)
{
	struct carlinkit_ctx *ctx;
	uint8_t short_buf[4] = { 0 };
	int ret;

	TEST(process_video_too_short);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ret = carlinkit_process_video(ctx, short_buf, sizeof(short_buf));
	ASSERT_EQ(ret, CARLINKIT_ERR_PROTOCOL);

	free_test_ctx(ctx);
	PASS();
}

static void test_process_video_length_mismatch(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	struct carlinkit_video_header vhdr;
	uint8_t buf[sizeof(vhdr) + 50];
	int ret;

	TEST(process_video_length_mismatch);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* Header claims 200 bytes but payload only has 50 */
	memset(&vhdr, 0, sizeof(vhdr));
	vhdr.length = htole32(200);
	memcpy(buf, &vhdr, sizeof(vhdr));
	memset(buf + sizeof(vhdr), 0xEE, 50);

	ret = carlinkit_process_video(ctx, buf, sizeof(buf));
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* Should clamp to available data (50 bytes) */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_VIDEO);
	ASSERT_EQ(msg.video.nal_len, 50);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_video_zero_length(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;
	int ret;

	TEST(process_video_zero_length);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	payload = make_video_payload(0, &payload_len);
	ASSERT_NOT_NULL(payload);

	ret = carlinkit_process_video(ctx, payload, payload_len);
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* No message should be queued for zero-length video */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_ERR_TIMEOUT);

	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_video_stats(void)
{
	struct carlinkit_ctx *ctx;
	uint8_t *payload;
	size_t payload_len;

	TEST(process_video_stats);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	payload = make_video_payload(1000, &payload_len);
	ASSERT_NOT_NULL(payload);

	carlinkit_process_video(ctx, payload, payload_len);
	ASSERT_EQ(atomic_load(&ctx->stats.video_frames), 1);
	ASSERT_EQ(atomic_load(&ctx->stats.video_bytes), 1000);

	/* Second frame */
	carlinkit_process_video(ctx, payload, payload_len);
	ASSERT_EQ(atomic_load(&ctx->stats.video_frames), 2);
	ASSERT_EQ(atomic_load(&ctx->stats.video_bytes), 2000);

	free(payload);
	free_test_ctx(ctx);
	PASS();
}

/* --- Audio tests --- */

static void test_process_audio_pcm(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;
	int ret;

	TEST(process_audio_pcm);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* decode_type=4 -> 48kHz stereo, audio_type=1 -> media */
	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_MEDIA, 256,
				     &payload_len);
	ASSERT_NOT_NULL(payload);

	ret = carlinkit_process_audio(ctx, payload, payload_len);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_AUDIO);
	ASSERT_EQ(msg.audio.info.sample_rate, 48000);
	ASSERT_EQ(msg.audio.info.channels, 2);
	ASSERT_EQ(msg.audio.info.bits_per_sample, 16);
	ASSERT_EQ(msg.audio.info.channel, CARLINKIT_AUDIO_MEDIA);
	ASSERT_EQ(msg.audio.pcm_len, 256);
	ASSERT_NOT_NULL(msg.audio.pcm_data);
	ASSERT_EQ(msg.audio.pcm_data[0], 0xCD);

	carlinkit_msg_free(&msg);
	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_decode_types(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;

	TEST(process_audio_decode_types);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* decode_type=1 -> 44.1kHz stereo */
	payload = make_audio_payload(1, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 44100);
	ASSERT_EQ(msg.audio.info.channels, 2);
	carlinkit_msg_free(&msg);
	free(payload);

	/* decode_type=3 -> 8kHz mono */
	payload = make_audio_payload(3, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 8000);
	ASSERT_EQ(msg.audio.info.channels, 1);
	carlinkit_msg_free(&msg);
	free(payload);

	/* decode_type=5 -> 16kHz mono */
	payload = make_audio_payload(5, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 16000);
	ASSERT_EQ(msg.audio.info.channels, 1);
	carlinkit_msg_free(&msg);
	free(payload);

	/* decode_type=6 -> 24kHz mono */
	payload = make_audio_payload(6, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 24000);
	ASSERT_EQ(msg.audio.info.channels, 1);
	carlinkit_msg_free(&msg);
	free(payload);

	/* decode_type=7 -> 16kHz stereo */
	payload = make_audio_payload(7, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 16000);
	ASSERT_EQ(msg.audio.info.channels, 2);
	carlinkit_msg_free(&msg);
	free(payload);

	/* decode_type=99 (unknown) -> 48kHz stereo default */
	payload = make_audio_payload(99, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.sample_rate, 48000);
	ASSERT_EQ(msg.audio.info.channels, 2);
	carlinkit_msg_free(&msg);
	free(payload);

	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_channels(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;

	TEST(process_audio_channels);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* Navigation channel */
	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_NAV, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.channel, CARLINKIT_AUDIO_NAVIGATION);
	carlinkit_msg_free(&msg);
	free(payload);

	/* Siri channel */
	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_SIRI, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.channel, CARLINKIT_AUDIO_SIRI);
	carlinkit_msg_free(&msg);
	free(payload);

	/* Phone call channel */
	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_PHONE, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(msg.audio.info.channel, CARLINKIT_AUDIO_PHONE_CALL);
	carlinkit_msg_free(&msg);
	free(payload);

	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_command(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;
	int ret;

	TEST(process_audio_command);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* 1-byte payload = audio command */
	payload = make_audio_cmd_payload(4, CARLINKIT_AUDIO_WIRE_MEDIA,
					 CARLINKIT_AUDIO_CMD_MEDIA_START,
					 &payload_len);
	ASSERT_NOT_NULL(payload);

	ret = carlinkit_process_audio(ctx, payload, payload_len);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_AUDIO_COMMAND);
	ASSERT_EQ(msg.audio_cmd.command, CARLINKIT_AUDIO_MEDIA_START);
	ASSERT_EQ(msg.audio_cmd.channel, CARLINKIT_AUDIO_MEDIA);

	carlinkit_msg_free(&msg);
	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_too_short(void)
{
	struct carlinkit_ctx *ctx;
	uint8_t short_buf[4] = { 0 };
	int ret;

	TEST(process_audio_too_short);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ret = carlinkit_process_audio(ctx, short_buf, sizeof(short_buf));
	ASSERT_EQ(ret, CARLINKIT_OK); /* returns OK, just skips */

	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_stats(void)
{
	struct carlinkit_ctx *ctx;
	uint8_t *payload;
	size_t payload_len;

	TEST(process_audio_stats);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_MEDIA, 512,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	ASSERT_EQ(atomic_load(&ctx->stats.audio_packets), 1);
	ASSERT_EQ(atomic_load(&ctx->stats.audio_bytes), 512);

	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_volume(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len;

	TEST(process_audio_volume);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* make_audio_payload sets volume to 0.75f */
	payload = make_audio_payload(4, CARLINKIT_AUDIO_WIRE_MEDIA, 64,
				     &payload_len);
	carlinkit_process_audio(ctx, payload, payload_len);
	carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);

	/* Check volume is approximately 0.75 */
	ASSERT_TRUE(msg.audio.info.volume > 0.74f &&
		    msg.audio.info.volume < 0.76f);

	carlinkit_msg_free(&msg);
	free(payload);
	free_test_ctx(ctx);
	PASS();
}

/* --- Message dispatch tests --- */

static void test_dispatch_phone_plugged(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	uint32_t phone_type;
	int ret;

	TEST(dispatch_phone_plugged);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_PLUGGED);
	phone_type = htole32(CARLINKIT_PHONE_WIRE_CARPLAY);
	carlinkit_set_length(&hdr, sizeof(phone_type));

	ret = carlinkit_process_message(ctx, &hdr, (uint8_t *)&phone_type);
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* Phone type should be cached */
	ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_CARPLAY);

	/* Message should be in queue */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE);
	ASSERT_EQ(msg.phone, CARLINKIT_PHONE_CARPLAY);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_phone_unplugged(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	int ret;

	TEST(dispatch_phone_unplugged);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* Set phone type first */
	ctx->phone_type = CARLINKIT_PHONE_CARPLAY;

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_UNPLUGGED);
	carlinkit_set_length(&hdr, 0);

	ret = carlinkit_process_message(ctx, &hdr, NULL);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_NONE);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE);
	ASSERT_EQ(msg.phone, CARLINKIT_PHONE_NONE);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_command_host_ui(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	uint32_t cmd;
	int ret;

	TEST(dispatch_command_host_ui);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_COMMAND);
	cmd = htole32(CARLINKIT_CMD_REQUEST_HOST_UI);
	carlinkit_set_length(&hdr, sizeof(cmd));

	ret = carlinkit_process_message(ctx, &hdr, (uint8_t *)&cmd);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_REQUEST_HOST_UI);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_media_json(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	const char *json = "{\"MediaSongName\":\"Test Song\","
			   "\"MediaArtistName\":\"Test Artist\","
			   "\"MediaAlbumName\":\"Test Album\","
			   "\"MediaSongDuration\":240000,"
			   "\"MediaSongPlayTime\":60000,"
			   "\"MediaPlayStatus\":1}";
	size_t json_len = strlen(json) + 1; /* include null */
	uint32_t subtype = htole32(1);	    /* MEDIA_SUBTYPE_DATA */
	size_t payload_len = 4 + json_len;
	uint8_t *payload;
	int ret;

	TEST(dispatch_media_json);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	payload = malloc(payload_len);
	ASSERT_NOT_NULL(payload);
	memcpy(payload, &subtype, 4);
	memcpy(payload + 4, json, json_len);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_MEDIA);
	carlinkit_set_length(&hdr, payload_len);

	ret = carlinkit_process_message(ctx, &hdr, payload);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_MEDIA);
	ASSERT_NOT_NULL(msg.media.title);
	ASSERT_STR_EQ(msg.media.title, "Test Song");
	ASSERT_NOT_NULL(msg.media.artist);
	ASSERT_STR_EQ(msg.media.artist, "Test Artist");
	ASSERT_NOT_NULL(msg.media.album);
	ASSERT_STR_EQ(msg.media.album, "Test Album");
	ASSERT_EQ(msg.media.duration_ms, 240000);
	ASSERT_EQ(msg.media.position_ms, 60000);
	ASSERT_TRUE(msg.media.is_playing);

	carlinkit_msg_free(&msg);
	free(payload);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_dongle_info(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	const char *version = "2.0.1";
	int ret;

	TEST(dispatch_dongle_info);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_SOFTWARE_VERSION);
	carlinkit_set_length(&hdr, strlen(version));

	ret = carlinkit_process_message(ctx, &hdr, (const uint8_t *)version);
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* Value should be cached */
	ASSERT_NOT_NULL(ctx->dongle_firmware_version);
	ASSERT_STR_EQ(ctx->dongle_firmware_version, "2.0.1");

	/* Dongle info message should be in queue */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_DONGLE_INFO);
	ASSERT_NOT_NULL(msg.dongle_info.firmware_version);
	ASSERT_STR_EQ(msg.dongle_info.firmware_version, "2.0.1");

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_album_cover(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	uint32_t subtype = htole32(3); /* MEDIA_SUBTYPE_COVER */
	uint8_t payload[4 + 16];
	int ret;

	TEST(dispatch_album_cover);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	memcpy(payload, &subtype, 4);
	memset(payload + 4, 0xFF, 16); /* fake PNG data */

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_MEDIA);
	carlinkit_set_length(&hdr, sizeof(payload));

	ret = carlinkit_process_message(ctx, &hdr, payload);
	ASSERT_EQ(ret, CARLINKIT_OK);

	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_ALBUM_COVER);
	ASSERT_EQ(msg.album_cover.size, 16);
	ASSERT_NOT_NULL(msg.album_cover.data);
	ASSERT_EQ(msg.album_cover.data[0], 0xFF);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_unknown_type(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	int ret;

	TEST(dispatch_unknown_type);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, 0xFE); /* unknown type */
	carlinkit_set_length(&hdr, 0);

	ret = carlinkit_process_message(ctx, &hdr, NULL);
	ASSERT_EQ(ret, CARLINKIT_OK);

	/* No message should be queued */
	ret = carlinkit_queue_pop(&ctx->msg_queue, &msg, 0);
	ASSERT_EQ(ret, CARLINKIT_ERR_TIMEOUT);

	free_test_ctx(ctx);
	PASS();
}

void test_process(void)
{
	/* Video */
	test_process_video_basic();
	test_process_video_too_short();
	test_process_video_length_mismatch();
	test_process_video_zero_length();
	test_process_video_stats();

	/* Audio */
	test_process_audio_pcm();
	test_process_audio_decode_types();
	test_process_audio_channels();
	test_process_audio_command();
	test_process_audio_too_short();
	test_process_audio_stats();
	test_process_audio_volume();

	/* Message dispatch */
	test_dispatch_phone_plugged();
	test_dispatch_phone_unplugged();
	test_dispatch_command_host_ui();
	test_dispatch_media_json();
	test_dispatch_dongle_info();
	test_dispatch_album_cover();
	test_dispatch_unknown_type();
}
