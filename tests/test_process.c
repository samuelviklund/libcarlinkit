/* SPDX-License-Identifier: MIT */
/*
 * Tests for message processing functions (video, audio, dispatch)
 */

#include "test.h"
#include "internal.h"
#include <math.h>
#include <stdio.h>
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
	pthread_mutex_init(&ctx->notify_lock, NULL);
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
	carlinkit_media_reset(ctx);
	carlinkit_info_reset(ctx);
	pthread_mutex_destroy(&ctx->stats.fps_lock);
	pthread_mutex_destroy(&ctx->notify_lock);
	pthread_mutex_destroy(&ctx->state_lock);
	free(ctx->dongle_firmware_version);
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

/*
 * Build a volume change: the volume in the header and a 4-byte ramp time
 */
static uint8_t *make_audio_volume_payload(uint32_t audio_type, float volume,
					  float duration, size_t *out_len)
{
	struct carlinkit_audio_header ahdr;
	size_t total = sizeof(ahdr) + sizeof(duration);
	uint8_t *buf = malloc(total);
	uint32_t bits;

	if (!buf)
		return NULL;
	memset(&ahdr, 0, sizeof(ahdr));
	ahdr.decode_type = htole32(2);
	memcpy(&bits, &volume, sizeof(bits));
	bits = htole32(bits);
	memcpy(&ahdr.volume, &bits, sizeof(ahdr.volume));
	ahdr.audio_type = htole32(audio_type);
	memcpy(buf, &ahdr, sizeof(ahdr));
	memcpy(&bits, &duration, sizeof(bits));
	bits = htole32(bits);
	memcpy(buf + sizeof(ahdr), &bits, sizeof(bits));
	*out_len = total;
	return buf;
}

/* --- Video tests --- */

static void test_process_video_basic(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len = 0;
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
	size_t payload_len = 0;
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
	size_t payload_len = 0;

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

static void test_stats_fps_current(void)
{
	struct carlinkit_stats_internal stats = { 0 };

	TEST(stats_fps_current);

	/* A window that ended at 10000 with 29 fps, and 10 frames since */
	stats.fps_current = 29;
	stats.fps_last_time_ms = 10000;
	stats.fps_frame_count = 10;

	/* Within the next window the last result stands */
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 10000), 29);
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 10999), 29);

	/* After it, the rate is that of the frames since */
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 11000), 10);
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 12000), 5);
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 25000), 0);

	/* No frames since: video stopped */
	stats.fps_frame_count = 0;
	ASSERT_EQ(carlinkit_stats_fps_current(&stats, 11000), 0);

	PASS();
}

/* --- Audio tests --- */

static void test_process_audio_pcm(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	uint8_t *payload;
	size_t payload_len = 0;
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
	size_t payload_len = 0;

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
	size_t payload_len = 0;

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
	size_t payload_len = 0;
	int ret;

	TEST(process_audio_command);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	/* 1-byte payload = audio command */
	payload = make_audio_cmd_payload(4, CARLINKIT_AUDIO_WIRE_MEDIA,
					 CARLINKIT_AUDIO_MEDIA_START,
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
	size_t payload_len = 0;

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
	size_t payload_len = 0;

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

/*
 * Process a volume change in sync mode.  Returns whether it was delivered.
 */
static bool volume_change(struct carlinkit_ctx *ctx, float volume,
			  float duration, struct carlinkit_msg *msg)
{
	uint8_t *payload;
	size_t len = 0;

	payload = make_audio_volume_payload(CARLINKIT_AUDIO_WIRE_MEDIA, volume,
					    duration, &len);
	if (!payload)
		return false;
	carlinkit_process_audio(ctx, payload, len);
	free(payload);

	return carlinkit_queue_pop(&ctx->msg_queue, msg, 0) == CARLINKIT_OK;
}

/* As seen from a dongle around a navigation prompt */
static void test_process_audio_volume_change(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(process_audio_volume_change);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(volume_change(ctx, 0.2f, 0.5f, &msg));
	ASSERT_EQ(msg.type, CARLINKIT_MSG_AUDIO_VOLUME);
	ASSERT_EQ(msg.audio_volume.channel, CARLINKIT_AUDIO_MEDIA);
	ASSERT_TRUE(msg.audio_volume.volume == 0.2f);
	ASSERT_EQ(msg.audio_volume.duration_ms, 500);

	ASSERT_TRUE(volume_change(ctx, 1.0f, 0.5f, &msg));
	ASSERT_TRUE(msg.audio_volume.volume == 1.0f);
	ASSERT_EQ(msg.audio_volume.duration_ms, 500);

	/* Not counted as audio data */
	ASSERT_EQ(ctx->stats.audio_packets, 0);

	free_test_ctx(ctx);
	PASS();
}

static void test_process_audio_volume_limits(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(process_audio_volume_limits);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(volume_change(ctx, 1.5f, 60.0f, &msg));
	ASSERT_TRUE(msg.audio_volume.volume == 1.0f);
	ASSERT_EQ(msg.audio_volume.duration_ms, 10000);

	ASSERT_TRUE(volume_change(ctx, -1.0f, -1.0f, &msg));
	ASSERT_TRUE(msg.audio_volume.volume == 0.0f);
	ASSERT_EQ(msg.audio_volume.duration_ms, 0);

	ASSERT_TRUE(!volume_change(ctx, NAN, 0.5f, &msg));
	ASSERT_TRUE(!volume_change(ctx, 0.2f, NAN, &msg));
	ASSERT_TRUE(!volume_change(ctx, INFINITY, 0.5f, &msg));
	ASSERT_TRUE(!volume_change(ctx, 0.2f, INFINITY, &msg));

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

static void test_dispatch_command(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	uint32_t cmd = htole32(CARLINKIT_CMD_BT_CONNECTED);

	TEST(dispatch_command);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_COMMAND);
	carlinkit_set_length(&hdr, sizeof(cmd));
	ASSERT_EQ(carlinkit_process_message(ctx, &hdr, (uint8_t *)&cmd),
		  CARLINKIT_OK);

	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_COMMAND);
	ASSERT_EQ(msg.command, CARLINKIT_CMD_BT_CONNECTED);
	ASSERT_EQ(ctx->msg_queue.count, 0);

	carlinkit_msg_free(&msg);
	free_test_ctx(ctx);
	PASS();
}

static void test_dispatch_phone_connecting(void)
{
	static const char address[] = "AA:BB:CC:DD:EE:FF";
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;

	TEST(dispatch_phone_connecting);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_BT_CONNECTING);
	carlinkit_set_length(&hdr, 17);
	carlinkit_process_message(ctx, &hdr, (const uint8_t *)address);
	ASSERT_TRUE(ctx->phone_connecting);

	carlinkit_set_type(&hdr, CARLINKIT_WIRE_BT_ENDED);
	carlinkit_set_length(&hdr, 0);
	carlinkit_process_message(ctx, &hdr, NULL);
	ASSERT_TRUE(!ctx->phone_connecting);

	carlinkit_set_type(&hdr, CARLINKIT_WIRE_BT_LINKED);
	carlinkit_set_length(&hdr, 17);
	carlinkit_process_message(ctx, &hdr, (const uint8_t *)address);
	ASSERT_TRUE(ctx->phone_connecting);
	ASSERT_EQ(ctx->msg_queue.count, 0);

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

/*
 * Process a media update and return the media info it leads to in *msg, to be
 * freed by the caller.  Returns false if there is none.
 */
static bool media_update(struct carlinkit_ctx *ctx, const char *json,
			 struct carlinkit_msg *msg)
{
	struct carlinkit_header hdr;
	size_t len = 4 + strlen(json) + 1;
	uint8_t *payload = calloc(1, len);
	int ret;

	if (!payload)
		return false;
	payload[0] = 1; /* MEDIA_SUBTYPE_DATA */
	memcpy(payload + 4, json, strlen(json));

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_MEDIA);
	carlinkit_set_length(&hdr, (uint32_t)len);
	ret = carlinkit_process_message(ctx, &hdr, payload);
	free(payload);

	return ret == CARLINKIT_OK &&
	       carlinkit_queue_pop(&ctx->msg_queue, msg, 0) == CARLINKIT_OK &&
	       msg->type == CARLINKIT_MSG_MEDIA;
}

/* As sent by the dongle for a track in Spotify */
#define MEDIA_FULL                                                   \
	"{\"MediaSongName\":\"Payphone\","                           \
	"\"MediaAlbumName\":\"Overexposed (Deluxe)\","               \
	"\"MediaArtistName\":\"Maroon 5, Wiz Khalifa\","             \
	"\"MediaAPPName\":\"Spotify\",\"MediaSongDuration\":231387," \
	"\"MediaSongPlayTime\":24533,\"MediaPlayStatus\":1}"

static void test_media_delta(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(media_delta_keeps_other_fields);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(media_update(ctx, MEDIA_FULL, &msg));
	ASSERT_STR_EQ(msg.media.app_name, "Spotify");
	carlinkit_msg_free(&msg);

	ASSERT_TRUE(media_update(ctx, "{\"MediaSongPlayTime\":24986}", &msg));
	ASSERT_STR_EQ(msg.media.title, "Payphone");
	ASSERT_STR_EQ(msg.media.artist, "Maroon 5, Wiz Khalifa");
	ASSERT_STR_EQ(msg.media.album, "Overexposed (Deluxe)");
	ASSERT_STR_EQ(msg.media.app_name, "Spotify");
	ASSERT_EQ(msg.media.duration_ms, 231387);
	ASSERT_EQ(msg.media.position_ms, 24986);
	ASSERT_TRUE(msg.media.is_playing);
	carlinkit_msg_free(&msg);

	free_test_ctx(ctx);
	PASS();
}

static void test_media_empty_clears(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(media_empty_value_clears);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(media_update(ctx, MEDIA_FULL, &msg));
	carlinkit_msg_free(&msg);

	ASSERT_TRUE(media_update(ctx,
				 "{\"MediaSongName\":\"\","
				 "\"MediaAlbumName\":\"\","
				 "\"MediaArtistName\":\"\","
				 "\"MediaAPPName\":\"Instagram\","
				 "\"MediaSongDuration\":0,"
				 "\"MediaSongPlayTime\":0}",
				 &msg));
	ASSERT_NULL(msg.media.title);
	ASSERT_NULL(msg.media.artist);
	ASSERT_NULL(msg.media.album);
	ASSERT_STR_EQ(msg.media.app_name, "Instagram");
	ASSERT_EQ(msg.media.duration_ms, 0);
	ASSERT_EQ(msg.media.position_ms, 0);
	ASSERT_TRUE(msg.media.is_playing);
	carlinkit_msg_free(&msg);

	free_test_ctx(ctx);
	PASS();
}

static void test_media_play_status(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(media_play_status);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(media_update(ctx, MEDIA_FULL, &msg));
	ASSERT_TRUE(msg.media.is_playing);
	carlinkit_msg_free(&msg);

	/* 2 is paused */
	ASSERT_TRUE(media_update(
		ctx, "{\"MediaSongPlayTime\":10826,\"MediaPlayStatus\":2}",
		&msg));
	ASSERT_TRUE(!msg.media.is_playing);
	carlinkit_msg_free(&msg);
	ASSERT_TRUE(media_update(ctx, "{\"MediaSongPlayTime\":10826}", &msg));
	ASSERT_TRUE(!msg.media.is_playing);
	carlinkit_msg_free(&msg);

	ASSERT_TRUE(media_update(
		ctx, "{\"MediaSongPlayTime\":11720,\"MediaPlayStatus\":1}",
		&msg));
	ASSERT_TRUE(msg.media.is_playing);
	carlinkit_msg_free(&msg);

	free_test_ctx(ctx);
	PASS();
}

static void test_media_lyrics(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;

	TEST(media_title_from_lyrics);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(media_update(ctx, MEDIA_FULL, &msg));
	carlinkit_msg_free(&msg);

	/* The next track: no title, and the album is the old one */
	ASSERT_TRUE(media_update(ctx,
				 "{\"MediaLyrics\":\"Misery Business\","
				 "\"MediaArtistName\":\"Paramore\","
				 "\"MediaSongPlayTime\":565}",
				 &msg));
	ASSERT_STR_EQ(msg.media.title, "Misery Business");
	ASSERT_STR_EQ(msg.media.artist, "Paramore");
	ASSERT_NULL(msg.media.album);
	ASSERT_EQ(msg.media.position_ms, 565);
	carlinkit_msg_free(&msg);

	/* Without the artist it is not taken for a title */
	ASSERT_TRUE(media_update(ctx, "{\"MediaLyrics\":\"la la la\"}", &msg));
	ASSERT_STR_EQ(msg.media.title, "Misery Business");
	carlinkit_msg_free(&msg);

	/* The same title again keeps an album that came since */
	ASSERT_TRUE(media_update(ctx, "{\"MediaAlbumName\":\"Riot!\"}", &msg));
	carlinkit_msg_free(&msg);
	ASSERT_TRUE(media_update(ctx,
				 "{\"MediaLyrics\":\"Misery Business\","
				 "\"MediaArtistName\":\"Paramore\"}",
				 &msg));
	ASSERT_STR_EQ(msg.media.album, "Riot!");
	carlinkit_msg_free(&msg);

	free_test_ctx(ctx);
	PASS();
}

static void test_media_reset_on_unplug(void)
{
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;

	TEST(media_reset_on_unplug);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ASSERT_TRUE(media_update(ctx, MEDIA_FULL, &msg));
	carlinkit_msg_free(&msg);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_UNPLUGGED);
	carlinkit_set_length(&hdr, 0);
	ASSERT_EQ(carlinkit_process_message(ctx, &hdr, NULL), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE);

	ASSERT_TRUE(media_update(ctx, "{\"MediaSongPlayTime\":100}", &msg));
	ASSERT_NULL(msg.media.title);
	ASSERT_NULL(msg.media.app_name);
	ASSERT_EQ(msg.media.duration_ms, 0);
	ASSERT_TRUE(!msg.media.is_playing);
	carlinkit_msg_free(&msg);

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

/*
 * Messages cut short, or with a payload that is not what its type promises:
 * none may reach the application, and the short ones count as an error
 */
static void test_dispatch_malformed(void)
{
	static const uint8_t unterminated[] = {
		1,   0,	  0,   0,   '{', '"', 'M', 'e', 'd', 'i', 'a', 'S', 'o',
		'n', 'g', 'N', 'a', 'm', 'e', '"', ':', '"', 'x', '"', '}'
	};
	static const uint8_t json_missing[] = { 1, 0, 0, 0 };
	static const uint8_t cover_empty[] = { 3, 0, 0, 0 };
	static const uint8_t subtype_unknown[] = { 9, 0, 0, 0, 1, 2, 3 };
	static const uint8_t three[] = { 3, 0, 0 };
	static const struct {
		uint32_t type;
		const uint8_t *payload;
		uint32_t len;
		int expect;
	} cases[] = {
		{ CARLINKIT_WIRE_PLUGGED, NULL, 0, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_PLUGGED, three, 3, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_COMMAND, NULL, 0, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_COMMAND, three, 3, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_MEDIA, NULL, 0, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_MEDIA, three, 3, CARLINKIT_ERR_PROTOCOL },
		{ CARLINKIT_WIRE_MEDIA, json_missing, sizeof(json_missing),
		  CARLINKIT_OK },
		{ CARLINKIT_WIRE_MEDIA, unterminated, sizeof(unterminated),
		  CARLINKIT_OK },
		{ CARLINKIT_WIRE_MEDIA, cover_empty, sizeof(cover_empty),
		  CARLINKIT_OK },
		{ CARLINKIT_WIRE_MEDIA, subtype_unknown,
		  sizeof(subtype_unknown), CARLINKIT_OK },
	};
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;
	struct carlinkit_msg msg;
	uint8_t *copy;
	size_t i;

	TEST(dispatch_malformed);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
		carlinkit_set_type(&hdr, cases[i].type);
		carlinkit_set_length(&hdr, cases[i].len);

		/* A buffer of exactly the length, so that the sanitizer
		 * build reports a read past it */
		copy = cases[i].len ? malloc(cases[i].len) : NULL;
		if (copy)
			memcpy(copy, cases[i].payload, cases[i].len);
		ASSERT_EQ(carlinkit_process_message(ctx, &hdr, copy),
			  cases[i].expect);
		free(copy);

		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_ERR_TIMEOUT);
		ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_NONE);
		ASSERT_NULL(ctx->media.title);
	}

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

static char logged[512];

static void keep_log(enum carlinkit_log_level level, const char *func,
		     const char *message, void *user)
{
	snprintf(logged, sizeof(logged), "%s", message);
}

static void test_dispatch_unknown_type_logged(void)
{
	static const uint8_t payload[200] = { 0x01, 0xAB };
	enum carlinkit_log_level level = carlinkit_get_log_level();
	struct carlinkit_ctx *ctx;
	struct carlinkit_header hdr;

	TEST(dispatch_unknown_type_logged);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_log_callback(keep_log, NULL);
	carlinkit_set_log_level(CARLINKIT_LOG_DEBUG);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, 0x26);
	carlinkit_set_length(&hdr, 2);
	carlinkit_process_message(ctx, &hdr, payload);
	ASSERT_STR_EQ(logged, "unknown message type: 0x26 len=2 data=01ab");

	/* Only the start of a long payload */
	carlinkit_set_length(&hdr, sizeof(payload));
	carlinkit_process_message(ctx, &hdr, payload);
	ASSERT_EQ(strlen(strstr(logged, "data=") + 5), 2 * 128);

	/* Neither the list of paired phones nor an address is logged */
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_BT_PAIRED_LIST);
	carlinkit_set_length(&hdr, 22);
	carlinkit_process_message(ctx, &hdr,
				  (const uint8_t *)"AA:BB:CC:DD:EE:FFName\n");
	ASSERT_STR_EQ(logged, "paired devices: 1");

	carlinkit_set_type(&hdr, CARLINKIT_WIRE_BT_CONNECTING);
	carlinkit_set_length(&hdr, 17);
	carlinkit_process_message(ctx, &hdr,
				  (const uint8_t *)"AA:BB:CC:DD:EE:FF");
	ASSERT_STR_EQ(logged, "Bluetooth: phone connecting");

	carlinkit_set_log_level(level);
	carlinkit_set_log_callback(NULL, NULL);
	free_test_ctx(ctx);
	PASS();
}

/* --- What the dongle says about itself and its phones --- */

static void dispatch_bytes(struct carlinkit_ctx *ctx, uint32_t type,
			   const char *payload, size_t len)
{
	struct carlinkit_header hdr;

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, type);
	carlinkit_set_length(&hdr, (uint32_t)len);
	carlinkit_process_message(ctx, &hdr, (const uint8_t *)payload);
}

static void dispatch_text(struct carlinkit_ctx *ctx, uint32_t type,
			  const char *text)
{
	dispatch_bytes(ctx, type, text, strlen(text));
}

/* A made-up dongle describes itself, laid out as a real one does */
static const char info_description[] =
	"{\"uuid\":\"0123456789abcdef\",\"boxType\":\"XX\","
	"\"productType\":\"Test_Box\",\"HiCar\":0,"
	"\"hwVersion\":\"HW-1.0\",\"WiFiChannel\":36,\"CusCode\":\"\","
	"\"DevList\":[{\n\t\t\"id\":\t\"66:77:88:99:AA:BB\",\n"
	"\t\t\"type\":\t\"AndroidAuto\",\n\t\t\"name\":\t\"Other one\",\n"
	"\t\t\"index\":\t\"2\"\n\t}, {\n\t\t\"id\":\t\"00:11:22:33:44:55\",\n"
	"\t\t\"type\":\t\"CarPlay\",\n\t\t\"name\":\t\"Phone\",\n"
	"\t\t\"index\":\t\"1\"\n\t}],\"ChannelList\":\"1,6,11,36\"}";

static const char info_phone[] =
	"{\"MDLinkType\":\"CarPlay\",\"MDModel\":\"Model-1\","
	"\"MDOSVersion\":\"1.2.3\",\"btMacAddr\":\"\",\"btName\":\"\","
	"\"cpuTemp\":50}";

static void test_info_dongle(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_info *info;

	TEST(info_dongle);
	ASSERT_NOT_NULL(ctx);
	info = &ctx->info;

	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, info_description);
	ASSERT_NOT_NULL(info->box_type);
	ASSERT_STR_EQ(info->box_type, "XX");
	ASSERT_NOT_NULL(info->product_type);
	ASSERT_STR_EQ(info->product_type, "Test_Box");
	ASSERT_NOT_NULL(info->hw_version);
	ASSERT_STR_EQ(info->hw_version, "HW-1.0");
	ASSERT_EQ(info->wifi_channel, 36);
	ASSERT_EQ(info->paired_count, 2);
	ASSERT_STR_EQ(info->paired[0].bt_address, "66:77:88:99:AA:BB");
	ASSERT_STR_EQ(info->paired[0].name, "Other one");
	ASSERT_STR_EQ(info->paired[0].type, "AndroidAuto");
	ASSERT_STR_EQ(info->paired[1].bt_address, "00:11:22:33:44:55");
	ASSERT_STR_EQ(info->paired[1].name, "Phone");
	ASSERT_STR_EQ(info->paired[1].type, "CarPlay");
	ASSERT_NULL(info->phone_link_type);

	/* A key that is missing changes nothing */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"WiFiChannel\":40}");
	ASSERT_EQ(info->wifi_channel, 40);
	ASSERT_NOT_NULL(info->box_type);
	ASSERT_STR_EQ(info->box_type, "XX");
	ASSERT_EQ(info->paired_count, 2);

	/* Nor does a value of another kind, or what is not JSON at all */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"WiFiChannel\":\"44\",\"boxType\":7,\"DevList\":3}");
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"WiFiChannel\":0}");
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"WiFiChannel\":1000}");
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"boxType\":\"YY");
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "");
	ASSERT_EQ(info->wifi_channel, 40);
	ASSERT_NOT_NULL(info->box_type);
	ASSERT_STR_EQ(info->box_type, "XX");
	ASSERT_EQ(info->paired_count, 2);

	/* An empty string clears */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"hwVersion\":\"\"}");
	ASSERT_NULL(info->hw_version);

	carlinkit_info_reset(ctx);
	ASSERT_NULL(info->box_type);
	ASSERT_NULL(info->product_type);
	ASSERT_EQ(info->wifi_channel, 0);
	ASSERT_EQ(info->paired_count, 0);
	ASSERT_NULL(info->paired);

	free_test_ctx(ctx);
	PASS();
}

static void test_info_paired_list(void)
{
	/* Ends in a zero byte after the last line, as a real one does */
	static const char list[] = "00:11:22:33:44:55Phone\n"
				   "short\n"
				   "zz:11:22:33:44:55Not an address\n"
				   "66:77:88:99:aa:bb\n"
				   "00-11-22-33-44-55Dashes\n";
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_info *info;

	TEST(info_paired_list);
	ASSERT_NOT_NULL(ctx);
	info = &ctx->info;

	dispatch_bytes(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, list, sizeof(list));
	ASSERT_EQ(info->paired_count, 2);
	ASSERT_STR_EQ(info->paired[0].bt_address, "00:11:22:33:44:55");
	ASSERT_NOT_NULL(info->paired[0].name);
	ASSERT_STR_EQ(info->paired[0].name, "Phone");
	ASSERT_NULL(info->paired[0].type);
	ASSERT_STR_EQ(info->paired[1].bt_address, "66:77:88:99:aa:bb");
	ASSERT_NULL(info->paired[1].name);

	/*
	 * As in the made-up recording: settings with an empty DevList do not
	 * empty the list
	 */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"boxType\":\"XX\",\"DevList\":[]}");
	ASSERT_EQ(info->paired_count, 2);
	dispatch_text(
		ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		"{\"DevList\":[{\"name\":\"No address\"},{\"id\":\"\"}]}");
	ASSERT_EQ(info->paired_count, 2);

	/* One with phones in it takes its place */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"DevList\":[{\"id\":\"00:11:22:33:44:55\","
		      "\"type\":\"CarPlay\"}]}");
	ASSERT_EQ(info->paired_count, 1);
	ASSERT_STR_EQ(info->paired[0].type, "CarPlay");
	ASSERT_NULL(info->paired[0].name);

	/* A list without a line in it is an empty list */
	dispatch_bytes(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, "", 1);
	ASSERT_EQ(info->paired_count, 0);
	ASSERT_NULL(info->paired);

	/* A line without an end, and a list without one */
	dispatch_bytes(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		       "00:11:22:33:44:55Phone", 22);
	ASSERT_EQ(info->paired_count, 1);
	ASSERT_STR_EQ(info->paired[0].name, "Phone");
	dispatch_bytes(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, "00:11:22:33:44:5",
		       16);
	ASSERT_EQ(info->paired_count, 0);

	free_test_ctx(ctx);
	PASS();
}

/* More phones than are kept, in both kinds of list */
static void test_info_paired_many(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	char text[4096];
	size_t len = 0;
	int i;

	TEST(info_paired_many);
	ASSERT_NOT_NULL(ctx);

	for (i = 0; i < CARLINKIT_MAX_PAIRED + 8; i++)
		len += (size_t)snprintf(text + len, sizeof(text) - len,
					"00:11:22:33:44:%02XPhone %d\n", i, i);
	dispatch_bytes(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, text, len);
	ASSERT_EQ(ctx->info.paired_count, CARLINKIT_MAX_PAIRED);
	ASSERT_STR_EQ(ctx->info.paired[CARLINKIT_MAX_PAIRED - 1].bt_address,
		      "00:11:22:33:44:1F");

	len = (size_t)snprintf(text, sizeof(text), "{\"DevList\":[");
	for (i = 0; i < CARLINKIT_MAX_PAIRED + 8; i++)
		len += (size_t)snprintf(text + len, sizeof(text) - len,
					"%s{\"id\":\"66:77:88:99:AA:%02X\"}",
					i ? "," : "", i);
	len += (size_t)snprintf(text + len, sizeof(text) - len, "]}");
	dispatch_bytes(ctx, CARLINKIT_WIRE_BOX_SETTINGS, text, len);
	ASSERT_EQ(ctx->info.paired_count, CARLINKIT_MAX_PAIRED);
	ASSERT_STR_EQ(ctx->info.paired[0].bt_address, "66:77:88:99:AA:00");

	free_test_ctx(ctx);
	PASS();
}

/* What is known of a phone does not depend on which list came last */
static void test_info_paired_types(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_info *info;

	TEST(info_paired_types);
	ASSERT_NOT_NULL(ctx);
	info = &ctx->info;

	/* An empty name or type is none */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"DevList\":[{\"id\":\"00:11:22:33:44:aa\","
		      "\"type\":\"CarPlay\",\"name\":\"\"},"
		      "{\"id\":\"66:77:88:99:AA:BB\",\"type\":\"\","
		      "\"name\":\"Other\"}]}");
	ASSERT_EQ(info->paired_count, 2);
	ASSERT_NULL(info->paired[0].name);
	ASSERT_NOT_NULL(info->paired[0].type);
	ASSERT_NULL(info->paired[1].type);
	ASSERT_NOT_NULL(info->paired[1].name);

	/* A list without types keeps them by address, however it is written */
	dispatch_text(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		      "CC:DD:EE:FF:00:11New\n"
		      "66:77:88:99:AA:BBOther\n"
		      "00:11:22:33:44:AAPhone\n");
	ASSERT_EQ(info->paired_count, 3);
	ASSERT_NULL(info->paired[0].type);
	ASSERT_NULL(info->paired[1].type);
	ASSERT_NOT_NULL(info->paired[2].type);
	ASSERT_STR_EQ(info->paired[2].type, "CarPlay");
	ASSERT_NOT_NULL(info->paired[2].name);
	ASSERT_STR_EQ(info->paired[2].name, "Phone");

	/* A phone that left the list takes its type with it */
	dispatch_text(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		      "66:77:88:99:AA:BBOther\n");
	dispatch_text(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		      "00:11:22:33:44:AAPhone\n");
	ASSERT_EQ(info->paired_count, 1);
	ASSERT_NULL(info->paired[0].type);

	free_test_ctx(ctx);
	PASS();
}

static void test_info_phone(void)
{
	static const uint32_t carplay = CARLINKIT_PHONE_WIRE_CARPLAY;
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_info *info;

	TEST(info_phone);
	ASSERT_NOT_NULL(ctx);
	info = &ctx->info;

	dispatch_text(ctx, CARLINKIT_WIRE_BT_DEVICE_NAME, "Dongle");
	dispatch_text(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		      "00:11:22:33:44:55Phone\n");
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"boxType\":\"XX\"}");

	/*
	 * As in the made-up recording: the link type comes before the phone
	 * is there, which does not clear it
	 */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"MDLinkType\":\"CarPlay\",\"MDModel\":\"\","
		      "\"btMacAddr\":\"\",\"btName\":\"\",\"cpuTemp\":69}");
	dispatch_bytes(ctx, CARLINKIT_WIRE_PLUGGED, (const char *)&carplay,
		       sizeof(carplay));
	ASSERT_NOT_NULL(info->phone_link_type);
	ASSERT_STR_EQ(info->phone_link_type, "CarPlay");
	ASSERT_NULL(info->phone_model);
	ASSERT_NULL(info->phone_address);

	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"MDLinkType\":\"CarPlay\",\"MDModel\":\"Model-1\","
		      "\"MDOSVersion\":\"1.2.3\",\"btMacAddr\":\"\","
		      "\"btName\":\"My phone\"}");
	ASSERT_NOT_NULL(info->phone_model);
	ASSERT_STR_EQ(info->phone_model, "Model-1");
	ASSERT_NOT_NULL(info->phone_os_version);
	ASSERT_STR_EQ(info->phone_os_version, "1.2.3");

	/* The phone's name is not the dongle's */
	ASSERT_NOT_NULL(info->phone_name);
	ASSERT_STR_EQ(info->phone_name, "My phone");
	ASSERT_NOT_NULL(ctx->dongle_bt_name);
	ASSERT_STR_EQ(ctx->dongle_bt_name, "Dongle");

	/* When the phone leaves, only what is about it goes */
	dispatch_bytes(ctx, CARLINKIT_WIRE_UNPLUGGED, "", 0);
	ASSERT_NULL(info->phone_link_type);
	ASSERT_NULL(info->phone_model);
	ASSERT_NULL(info->phone_os_version);
	ASSERT_NULL(info->phone_name);
	ASSERT_EQ(info->paired_count, 1);
	ASSERT_NOT_NULL(info->box_type);

	free_test_ctx(ctx);
	PASS();
}

static void test_info_phone_replaced(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_info *info;

	TEST(info_phone_replaced);
	ASSERT_NOT_NULL(ctx);
	info = &ctx->info;

	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"MDLinkType\":\"CarPlay\",\"MDModel\":\"Model-1\","
		      "\"btMacAddr\":\"00:11:22:33:44:aa\"}");
	ASSERT_NOT_NULL(info->phone_address);

	/* The same address, written another way, is the same phone */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"btMacAddr\":\"00:11:22:33:44:AA\"}");
	ASSERT_NOT_NULL(info->phone_model);

	/* Another address is another phone, of which nothing else is known */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS,
		      "{\"btMacAddr\":\"66:77:88:99:AA:BB\","
		      "\"MDOSVersion\":\"4.5\"}");
	ASSERT_NULL(info->phone_model);
	ASSERT_NULL(info->phone_link_type);
	ASSERT_NOT_NULL(info->phone_address);
	ASSERT_STR_EQ(info->phone_address, "66:77:88:99:AA:BB");
	ASSERT_NOT_NULL(info->phone_os_version);
	ASSERT_STR_EQ(info->phone_os_version, "4.5");

	/* An empty address clears the address and says nothing more */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"btMacAddr\":\"\"}");
	ASSERT_NULL(info->phone_address);
	ASSERT_NOT_NULL(info->phone_os_version);

	free_test_ctx(ctx);
	PASS();
}

/* Resetting the statistics also forgets the messages the queue dropped */
static void test_reset_stats_drops(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_stats stats;

	TEST(reset_stats_drops);
	ASSERT_NOT_NULL(ctx);

	ctx->msg_queue.drops = 3;
	carlinkit_stats_protocol_error(&ctx->stats);
	ASSERT_EQ(carlinkit_get_stats(ctx, &stats), CARLINKIT_OK);
	ASSERT_EQ(stats.queue_drops, 3);
	ASSERT_EQ(stats.protocol_errors, 1);

	carlinkit_reset_stats(ctx);
	ASSERT_EQ(carlinkit_get_stats(ctx, &stats), CARLINKIT_OK);
	ASSERT_EQ(stats.queue_drops, 0);
	ASSERT_EQ(stats.protocol_errors, 0);

	free_test_ctx(ctx);
	PASS();
}

/*
 * The message that announces a phone says how it reaches the dongle: nothing
 * more for a cable, a second u32 of 1 for wireless
 */
static void test_dispatch_phone_link(void)
{
	static const struct {
		uint32_t words[2];
		size_t len;
		enum carlinkit_phone_link link;
	} cases[] = {
		{ { CARLINKIT_PHONE_WIRE_CARPLAY, 0 },
		  4,
		  CARLINKIT_LINK_CABLE },
		{ { CARLINKIT_PHONE_WIRE_CARPLAY, 1 },
		  8,
		  CARLINKIT_LINK_WIRELESS },
		{ { CARLINKIT_PHONE_WIRE_AA, 1 }, 8, CARLINKIT_LINK_WIRELESS },
		{ { CARLINKIT_PHONE_WIRE_CARPLAY, 0 },
		  8,
		  CARLINKIT_LINK_UNKNOWN },
		{ { CARLINKIT_PHONE_WIRE_CARPLAY, 2 },
		  8,
		  CARLINKIT_LINK_UNKNOWN },
		{ { CARLINKIT_PHONE_WIRE_CARPLAY, 1 },
		  6,
		  CARLINKIT_LINK_UNKNOWN },
	};
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_msg msg;
	uint32_t wire[2];
	size_t i;

	TEST(dispatch_phone_link);
	ASSERT_NOT_NULL(ctx);

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		wire[0] = htole32(cases[i].words[0]);
		wire[1] = htole32(cases[i].words[1]);
		dispatch_bytes(ctx, CARLINKIT_WIRE_PLUGGED, (const char *)wire,
			       cases[i].len);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE_INFO);
		ASSERT_EQ(msg.phone_info.link, cases[i].link);
		carlinkit_msg_free(&msg);

		/* Forgotten with the phone */
		dispatch_bytes(ctx, CARLINKIT_WIRE_UNPLUGGED, "", 0);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(ctx->info.phone_link, CARLINKIT_LINK_UNKNOWN);
	}

	free_test_ctx(ctx);
	PASS();
}

/* A phone in a mode the library does not know is a phone all the same */
static void test_dispatch_phone_other(void)
{
	static const uint32_t wire[] = { CARLINKIT_PHONE_WIRE_ANDROID_MIRROR,
					 CARLINKIT_PHONE_WIRE_IPHONE_MIRROR,
					 CARLINKIT_PHONE_WIRE_HICAR, 0, 99 };
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_msg msg;
	uint32_t value;
	size_t i;

	TEST(dispatch_phone_other);
	ASSERT_NOT_NULL(ctx);

	for (i = 0; i < ARRAY_SIZE(wire); i++) {
		value = htole32(wire[i]);
		dispatch_bytes(ctx, CARLINKIT_WIRE_PLUGGED,
			       (const char *)&value, sizeof(value));
		ASSERT_TRUE(ctx->phone_plugged);
		ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_OTHER);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE);
		ASSERT_EQ(msg.phone, CARLINKIT_PHONE_OTHER);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE_INFO);
		carlinkit_msg_free(&msg);

		/* And one that leaves is told apart from it */
		dispatch_bytes(ctx, CARLINKIT_WIRE_UNPLUGGED, "", 0);
		ASSERT_TRUE(!ctx->phone_plugged);
		ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0),
			  CARLINKIT_OK);
		ASSERT_EQ(msg.phone, CARLINKIT_PHONE_NONE);
	}

	free_test_ctx(ctx);
	PASS();
}

/* What is kept reaches the queue, and the dongle's part the getter */
static void test_info_queue(void)
{
	struct carlinkit_ctx *ctx = make_test_ctx();
	struct carlinkit_dongle_info info;
	struct carlinkit_msg msg;

	TEST(info_queue);
	ASSERT_NOT_NULL(ctx);

	dispatch_text(ctx, CARLINKIT_WIRE_SOFTWARE_VERSION, "2.0.1");
	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	carlinkit_msg_free(&msg);

	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, info_description);
	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_DONGLE_INFO);
	ASSERT_NOT_NULL(msg.dongle_info.firmware_version);
	ASSERT_STR_EQ(msg.dongle_info.firmware_version, "2.0.1");
	ASSERT_NOT_NULL(msg.dongle_info.box_type);
	ASSERT_STR_EQ(msg.dongle_info.box_type, "XX");
	ASSERT_NOT_NULL(msg.dongle_info.product_type);
	ASSERT_STR_EQ(msg.dongle_info.product_type, "Test_Box");
	ASSERT_NOT_NULL(msg.dongle_info.hw_version);
	ASSERT_STR_EQ(msg.dongle_info.hw_version, "HW-1.0");
	ASSERT_EQ(msg.dongle_info.wifi_channel, 36);
	carlinkit_msg_free(&msg);

	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PAIRED_PHONES);
	ASSERT_EQ(msg.paired_phones.count, 2);
	ASSERT_STR_EQ(msg.paired_phones.phones[1].bt_address,
		      "00:11:22:33:44:55");
	ASSERT_STR_EQ(msg.paired_phones.phones[1].name, "Phone");
	ASSERT_STR_EQ(msg.paired_phones.phones[1].type, "CarPlay");
	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.paired_phones.phones);
	ASSERT_EQ(ctx->msg_queue.count, 0);

	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, info_phone);
	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PHONE_INFO);
	ASSERT_NOT_NULL(msg.phone_info.link_type);
	ASSERT_STR_EQ(msg.phone_info.link_type, "CarPlay");
	ASSERT_NOT_NULL(msg.phone_info.model);
	ASSERT_STR_EQ(msg.phone_info.model, "Model-1");
	ASSERT_NOT_NULL(msg.phone_info.os_version);
	ASSERT_STR_EQ(msg.phone_info.os_version, "1.2.3");
	ASSERT_NULL(msg.phone_info.bt_address);
	ASSERT_NULL(msg.phone_info.bt_name);
	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.phone_info.link_type);
	ASSERT_EQ(ctx->msg_queue.count, 0);

	/* A list from 0x12 has no types: the one that is known is kept */
	dispatch_text(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST,
		      "00:11:22:33:44:55Phone\n");
	ASSERT_EQ(carlinkit_queue_pop(&ctx->msg_queue, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_PAIRED_PHONES);
	ASSERT_EQ(msg.paired_phones.count, 1);
	ASSERT_NOT_NULL(msg.paired_phones.phones[0].type);
	ASSERT_STR_EQ(msg.paired_phones.phones[0].type, "CarPlay");
	carlinkit_msg_free(&msg);

	/* A message with nothing the library keeps tells nothing */
	dispatch_text(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"cpuTemp\":50}");
	ASSERT_EQ(ctx->msg_queue.count, 0);

	ASSERT_EQ(carlinkit_get_dongle_info(ctx, &info), CARLINKIT_OK);
	ASSERT_NOT_NULL(info.firmware_version);
	ASSERT_NOT_NULL(info.box_type);
	ASSERT_STR_EQ(info.box_type, "XX");
	ASSERT_NOT_NULL(info.hw_version);
	ASSERT_EQ(info.wifi_channel, 36);
	carlinkit_dongle_info_free(&info);
	ASSERT_NULL(info.box_type);
	ASSERT_EQ(info.wifi_channel, 0);

	free_test_ctx(ctx);
	PASS();
}

/* --- Callback delivery tests --- */

/* What the callbacks received */
static struct {
	int count;
	size_t len;
	uint8_t first_byte;
	struct carlinkit_audio_info audio;
	enum carlinkit_audio_command audio_cmd;
	enum carlinkit_audio_channel audio_channel;
	enum carlinkit_phone_type phone;
	char text[32];
	char info[32];
	size_t paired;
	uint8_t wifi_channel;
	uint32_t duration_ms;
	uint32_t command;
	float volume;
	void *user;
	enum carlinkit_phone_link link;
} seen;

static void see(void *user)
{
	seen.count++;
	seen.user = user;
}

static void see_data(const uint8_t *data, size_t len, void *user)
{
	see(user);
	seen.first_byte = data[0];
	seen.len = len;
}

static void on_video(struct carlinkit_ctx *ctx, const uint8_t *data, size_t len,
		     uint8_t nal_type, void *user)
{
	see_data(data, len, user);
}

static void on_audio(struct carlinkit_ctx *ctx,
		     const struct carlinkit_audio_info *info,
		     const uint8_t *data, size_t len, void *user)
{
	see_data(data, len, user);
	seen.audio = *info;
}

static void on_audio_command(struct carlinkit_ctx *ctx,
			     enum carlinkit_audio_command command,
			     enum carlinkit_audio_channel channel, void *user)
{
	see(user);
	seen.audio_cmd = command;
	seen.audio_channel = channel;
}

static void on_audio_volume(struct carlinkit_ctx *ctx,
			    enum carlinkit_audio_channel channel, float volume,
			    uint32_t duration_ms, void *user)
{
	see(user);
	seen.audio_channel = channel;
	seen.volume = volume;
	seen.duration_ms = duration_ms;
}

static void on_media(struct carlinkit_ctx *ctx,
		     const struct carlinkit_media_info *info, void *user)
{
	see(user);
	snprintf(seen.text, sizeof(seen.text), "%s", info->title);
	seen.duration_ms = info->duration_ms;
}

static void on_album_cover(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t size, void *user)
{
	see_data(data, size, user);
}

static void on_phone(struct carlinkit_ctx *ctx, enum carlinkit_phone_type type,
		     void *user)
{
	see(user);
	seen.phone = type;
}

static void on_request_host_ui(struct carlinkit_ctx *ctx, void *user)
{
	see(user);
}

static void on_dongle_info(struct carlinkit_ctx *ctx,
			   const struct carlinkit_dongle_info *info, void *user)
{
	see(user);
	snprintf(seen.text, sizeof(seen.text), "%s",
		 info->firmware_version ? info->firmware_version : "");
	snprintf(seen.info, sizeof(seen.info), "%s",
		 info->box_type ? info->box_type : "");
	seen.wifi_channel = info->wifi_channel;
}

static void on_phone_info(struct carlinkit_ctx *ctx,
			  const struct carlinkit_phone_info *info, void *user)
{
	see(user);
	snprintf(seen.info, sizeof(seen.info), "%s",
		 info->link_type ? info->link_type : "");
	seen.link = info->link;
}

static void on_paired_phones(struct carlinkit_ctx *ctx,
			     const struct carlinkit_paired_phone *phones,
			     size_t count, void *user)
{
	see(user);
	seen.paired = count;
	if (count)
		snprintf(seen.info, sizeof(seen.info), "%s",
			 phones[0].bt_address);
}

static void on_command(struct carlinkit_ctx *ctx, uint32_t command, void *user)
{
	see(user);
	seen.command = command;
}

static const struct carlinkit_callbacks all_callbacks = {
	.on_video = on_video,
	.on_audio = on_audio,
	.on_audio_command = on_audio_command,
	.on_audio_volume = on_audio_volume,
	.on_media = on_media,
	.on_album_cover = on_album_cover,
	.on_phone = on_phone,
	.on_request_host_ui = on_request_host_ui,
	.on_dongle_info = on_dongle_info,
	.on_command = on_command,
	.on_phone_info = on_phone_info,
	.on_paired_phones = on_paired_phones,
	.user_data = &seen,
};

static int dispatch(struct carlinkit_ctx *ctx, uint32_t type, const void *data,
		    size_t len)
{
	struct carlinkit_header hdr;

	memset(&seen, 0, sizeof(seen));
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, type);
	carlinkit_set_length(&hdr, len);

	return carlinkit_process_message(ctx, &hdr, data);
}

/* A MEDIA message with title "Song" */
static const uint8_t media_payload[] =
	"\x01\0\0\0{\"MediaSongName\":\"Song\",\"MediaSongDuration\":1000}";
static const uint8_t cover_payload[] = { 3, 0, 0, 0, 0x89, 'P', 'N', 'G' };
static const uint8_t plugged_payload[] = { CARLINKIT_PHONE_WIRE_AA, 0, 0, 0 };
static const uint8_t host_ui_payload[] = { CARLINKIT_CMD_REQUEST_HOST_UI, 0, 0,
					   0 };
/* CARLINKIT_CMD_WIFI_CONNECTED, 1009 */
static const uint8_t wifi_connected_payload[] = { 0xF1, 0x03, 0, 0 };

static void test_callback_streams(void)
{
	struct carlinkit_ctx *ctx;
	uint8_t *payload;
	size_t len = 0;

	TEST(callback_streams);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);
	ctx->async_mode = true;
	ctx->callbacks = all_callbacks;

	payload = make_video_payload(100, &len);
	ASSERT_EQ(dispatch(ctx, CARLINKIT_WIRE_VIDEO, payload, len),
		  CARLINKIT_OK);
	free(payload);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.len, 100);
	ASSERT_EQ(seen.first_byte, 0xAB);
	ASSERT_TRUE(seen.user == &seen);

	payload = make_audio_payload(5, CARLINKIT_AUDIO_WIRE_SIRI, 64, &len);
	ASSERT_EQ(dispatch(ctx, CARLINKIT_WIRE_AUDIO, payload, len),
		  CARLINKIT_OK);
	free(payload);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.len, 64);
	ASSERT_EQ(seen.first_byte, 0xCD);
	ASSERT_EQ(seen.audio.sample_rate, 16000);
	ASSERT_EQ(seen.audio.channel, CARLINKIT_AUDIO_SIRI);

	payload = make_audio_cmd_payload(4, CARLINKIT_AUDIO_WIRE_NAV,
					 CARLINKIT_AUDIO_NAVI_START, &len);
	ASSERT_EQ(dispatch(ctx, CARLINKIT_WIRE_AUDIO, payload, len),
		  CARLINKIT_OK);
	free(payload);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.audio_cmd, CARLINKIT_AUDIO_NAVI_START);
	ASSERT_EQ(seen.audio_channel, CARLINKIT_AUDIO_NAVIGATION);

	payload = make_audio_volume_payload(CARLINKIT_AUDIO_WIRE_MEDIA, 0.2f,
					    0.5f, &len);
	ASSERT_EQ(dispatch(ctx, CARLINKIT_WIRE_AUDIO, payload, len),
		  CARLINKIT_OK);
	free(payload);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.audio_channel, CARLINKIT_AUDIO_MEDIA);
	ASSERT_TRUE(seen.volume == 0.2f);
	ASSERT_EQ(seen.duration_ms, 500);

	ASSERT_EQ(ctx->msg_queue.count, 0);
	free_test_ctx(ctx);
	PASS();
}

static void test_callback_events(void)
{
	struct carlinkit_ctx *ctx;

	TEST(callback_events);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);
	ctx->async_mode = true;
	ctx->callbacks = all_callbacks;

	dispatch(ctx, CARLINKIT_WIRE_MEDIA, media_payload,
		 sizeof(media_payload));
	ASSERT_EQ(seen.count, 1);
	ASSERT_STR_EQ(seen.text, "Song");
	ASSERT_EQ(seen.duration_ms, 1000);

	dispatch(ctx, CARLINKIT_WIRE_MEDIA, cover_payload,
		 sizeof(cover_payload));
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.len, 4);
	ASSERT_EQ(seen.first_byte, 0x89);

	/* The phone, and how it reaches the dongle */
	dispatch(ctx, CARLINKIT_WIRE_PLUGGED, plugged_payload,
		 sizeof(plugged_payload));
	ASSERT_EQ(seen.count, 2);
	ASSERT_EQ(seen.phone, CARLINKIT_PHONE_ANDROID_AUTO);
	ASSERT_EQ(seen.link, CARLINKIT_LINK_CABLE);
	ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_ANDROID_AUTO);

	dispatch(ctx, CARLINKIT_WIRE_UNPLUGGED, NULL, 0);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.phone, CARLINKIT_PHONE_NONE);
	ASSERT_EQ(ctx->phone_type, CARLINKIT_PHONE_NONE);

	/* Not also reported as a command */
	dispatch(ctx, CARLINKIT_WIRE_COMMAND, host_ui_payload,
		 sizeof(host_ui_payload));
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.command, 0);

	dispatch(ctx, CARLINKIT_WIRE_COMMAND, wifi_connected_payload,
		 sizeof(wifi_connected_payload));
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.command, CARLINKIT_CMD_WIFI_CONNECTED);

	dispatch(ctx, CARLINKIT_WIRE_SOFTWARE_VERSION, "2.0.1", 5);
	ASSERT_EQ(seen.count, 1);
	ASSERT_STR_EQ(seen.text, "2.0.1");
	ASSERT_TRUE(seen.user == &seen);

	ASSERT_EQ(ctx->msg_queue.count, 0);
	free_test_ctx(ctx);
	PASS();
}

/*
 * Without a callback, async mode drops the message.  Callbacks left over from
 * an earlier async session are not used in sync mode.
 */
/* What the dongle says about itself and its phones, through callbacks */
static void test_callback_info(void)
{
	struct carlinkit_ctx *ctx;

	TEST(callback_info);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);
	ctx->async_mode = true;
	ctx->callbacks = all_callbacks;

	/* The list came last of the two */
	dispatch(ctx, CARLINKIT_WIRE_BOX_SETTINGS, info_description,
		 sizeof(info_description) - 1);
	ASSERT_EQ(seen.count, 2);
	ASSERT_EQ(seen.wifi_channel, 36);
	ASSERT_EQ(seen.paired, 2);
	ASSERT_STR_EQ(seen.info, "66:77:88:99:AA:BB");

	dispatch(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"boxType\":\"YY\"}", 16);
	ASSERT_EQ(seen.count, 1);
	ASSERT_STR_EQ(seen.info, "YY");
	ASSERT_EQ(seen.wifi_channel, 36);

	dispatch(ctx, CARLINKIT_WIRE_BOX_SETTINGS, info_phone,
		 sizeof(info_phone) - 1);
	ASSERT_EQ(seen.count, 1);
	ASSERT_STR_EQ(seen.info, "CarPlay");

	dispatch(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, "00:11:22:33:44:55Phone\n",
		 23);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.paired, 1);
	ASSERT_STR_EQ(seen.info, "00:11:22:33:44:55");

	/* An empty list is told as one */
	dispatch(ctx, CARLINKIT_WIRE_BT_PAIRED_LIST, "", 0);
	ASSERT_EQ(seen.count, 1);
	ASSERT_EQ(seen.paired, 0);

	/* Nothing the library keeps, so nothing to tell */
	dispatch(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"cpuTemp\":50}", 14);
	dispatch(ctx, CARLINKIT_WIRE_BOX_SETTINGS, "{\"DevList\":[]}", 14);
	ASSERT_EQ(seen.count, 0);
	ASSERT_EQ(ctx->msg_queue.count, 0);

	free_test_ctx(ctx);
	PASS();
}

static void test_callback_unused(void)
{
	static const struct {
		uint32_t type;
		const void *data;
		size_t len;
	} msgs[] = {
		{ CARLINKIT_WIRE_MEDIA, media_payload, sizeof(media_payload) },
		{ CARLINKIT_WIRE_MEDIA, cover_payload, sizeof(cover_payload) },
		{ CARLINKIT_WIRE_PLUGGED, plugged_payload,
		  sizeof(plugged_payload) },
		{ CARLINKIT_WIRE_UNPLUGGED, NULL, 0 },
		{ CARLINKIT_WIRE_COMMAND, host_ui_payload,
		  sizeof(host_ui_payload) },
		{ CARLINKIT_WIRE_COMMAND, wifi_connected_payload,
		  sizeof(wifi_connected_payload) },
		{ CARLINKIT_WIRE_SOFTWARE_VERSION, "2.0.1", 5 },
		{ CARLINKIT_WIRE_BOX_SETTINGS, info_description,
		  sizeof(info_description) - 1 },
		{ CARLINKIT_WIRE_BOX_SETTINGS, info_phone,
		  sizeof(info_phone) - 1 },
		{ CARLINKIT_WIRE_BT_PAIRED_LIST, "00:11:22:33:44:55Phone\n",
		  23 },
	};
	struct carlinkit_ctx *ctx;
	size_t queued;
	size_t i;

	TEST(callback_unused);
	ctx = make_test_ctx();
	ASSERT_NOT_NULL(ctx);

	ctx->async_mode = true;
	for (i = 0; i < ARRAY_SIZE(msgs); i++) {
		ASSERT_EQ(
			dispatch(ctx, msgs[i].type, msgs[i].data, msgs[i].len),
			CARLINKIT_OK);
		ASSERT_EQ(ctx->msg_queue.count, 0);
	}

	ctx->async_mode = false;
	ctx->callbacks = all_callbacks;
	for (i = 0; i < ARRAY_SIZE(msgs); i++) {
		queued = ctx->msg_queue.count;
		dispatch(ctx, msgs[i].type, msgs[i].data, msgs[i].len);
		ASSERT_EQ(seen.count, 0);
		ASSERT_TRUE(ctx->msg_queue.count > queued);
	}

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
	test_stats_fps_current();

	/* Audio */
	test_process_audio_pcm();
	test_process_audio_decode_types();
	test_process_audio_channels();
	test_process_audio_command();
	test_process_audio_too_short();
	test_process_audio_stats();
	test_process_audio_volume();
	test_process_audio_volume_change();
	test_process_audio_volume_limits();

	/* Message dispatch */
	test_dispatch_phone_plugged();
	test_dispatch_phone_unplugged();
	test_dispatch_command_host_ui();
	test_dispatch_command();
	test_dispatch_phone_connecting();
	test_dispatch_media_json();
	test_media_delta();
	test_media_empty_clears();
	test_media_play_status();
	test_media_lyrics();
	test_media_reset_on_unplug();
	test_dispatch_dongle_info();
	test_dispatch_album_cover();
	test_dispatch_malformed();
	test_dispatch_unknown_type();
	test_dispatch_unknown_type_logged();
	test_info_dongle();
	test_info_paired_list();
	test_info_paired_many();
	test_info_paired_types();
	test_info_phone();
	test_info_phone_replaced();
	test_info_queue();
	test_reset_stats_drops();
	test_dispatch_phone_link();
	test_dispatch_phone_other();

	/* Callback delivery */
	test_callback_streams();
	test_callback_events();
	test_callback_info();
	test_callback_unused();
}
