/* SPDX-License-Identifier: MIT */
/*
 * Reader thread framing tests against the fake libusb
 */

#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "test.h"
#include "fake_usb.h"
#include "internal.h"

#define HDR_SIZE    sizeof(struct carlinkit_header)
#define VHDR_SIZE   sizeof(struct carlinkit_video_header)
#define MAX_FRAMES  16
#define MAX_MESSAGE (64 * 1024)
#define WAIT_MS	    5000

static uint8_t message[MAX_MESSAGE];

/* Fill byte of each frame received, or 0 for a damaged frame */
static uint8_t frames[MAX_FRAMES];
static atomic_int frame_count;
static atomic_int disconnects;

static void on_video(struct carlinkit_ctx *ctx, const uint8_t *data, size_t len,
		     uint8_t nal_type, void *user)
{
	int i = atomic_load(&frame_count);
	uint8_t fill = data[0];
	size_t j;

	for (j = 0; j < len; j++) {
		if (data[j] != fill)
			fill = 0;
	}
	if (i < MAX_FRAMES)
		frames[i] = fill;
	atomic_store(&frame_count, i + 1);
}

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	atomic_fetch_add(&disconnects, 1);
}

static struct carlinkit_ctx *start_session(void)
{
	struct carlinkit_callbacks callbacks = { 0 };
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;

	atomic_store(&frame_count, 0);
	atomic_store(&disconnects, 0);

	carlinkit_config_init(&config);
	config.timeouts.phone_ready_ms = 0;
	callbacks.on_video = on_video;
	callbacks.on_disconnect = on_disconnect;

	if (carlinkit_init() != CARLINKIT_OK)
		return NULL;
	ctx = carlinkit_ctx_new(&config);
	if (!ctx || carlinkit_connect(ctx) != CARLINKIT_OK ||
	    carlinkit_start(ctx, &callbacks) != CARLINKIT_OK) {
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return NULL;
	}

	return ctx;
}

static void end_session(struct carlinkit_ctx *ctx)
{
	carlinkit_ctx_free(ctx);
	carlinkit_exit();
}

/* Build a video message with the given payload size in 'message' */
static void build_frame(uint8_t fill, size_t payload_len)
{
	struct carlinkit_header hdr;
	struct carlinkit_video_header vhdr = { 0 };
	size_t video_len = payload_len - VHDR_SIZE;

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_VIDEO);
	carlinkit_set_length(&hdr, (uint32_t)payload_len);
	vhdr.length = htole32((uint32_t)video_len);

	memcpy(message, &hdr, HDR_SIZE);
	memcpy(message + HDR_SIZE, &vhdr, VHDR_SIZE);
	memset(message + HDR_SIZE + VHDR_SIZE, fill, video_len);
}

/* Queue a message the way the dongle sends it: header, then payload */
static void queue_frame(uint8_t fill, size_t payload_len, unsigned int delay_ms)
{
	build_frame(fill, payload_len);
	fake_usb_queue_read(message, HDR_SIZE, delay_ms);
	fake_usb_queue_read(message + HDR_SIZE, payload_len, 0);
}

/* Wait until 'count' frames or a disconnect arrived; returns frames received */
static int wait_frames(int count)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		if (atomic_load(&frame_count) >= count ||
		    atomic_load(&disconnects) > 0)
			break;
		usleep(10000);
	}

	return atomic_load(&frame_count);
}

static void test_payload_stall(void)
{
	struct carlinkit_ctx *ctx;

	TEST(payload_stall_waited_out);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	build_frame(1, 3000);
	fake_usb_queue_read(message, HDR_SIZE, 0);
	fake_usb_queue_read(message + HDR_SIZE, 1000, 0);
	fake_usb_queue_read(message + HDR_SIZE + 1000, 2000, 300);
	queue_frame(2, 3000, 0);

	ASSERT_EQ(wait_frames(2), 2);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(frames[1], 2);
	ASSERT_EQ(atomic_load(&disconnects), 0);

	end_session(ctx);
	PASS();
}

/* The rest of the payload never arrives: drop the message, not the session */
static void test_payload_truncated(void)
{
	struct carlinkit_ctx *ctx;

	TEST(payload_truncated_dropped);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	build_frame(1, 3000);
	fake_usb_queue_read(message, HDR_SIZE + 1000, 0);
	queue_frame(2, 3000, 2500);

	ASSERT_EQ(wait_frames(1), 1);
	ASSERT_EQ(frames[0], 2);
	ASSERT_EQ(atomic_load(&disconnects), 0);

	end_session(ctx);
	PASS();
}

static void test_stop_during_payload(void)
{
	struct carlinkit_ctx *ctx;
	uint64_t start_ms;

	TEST(stop_during_payload);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	build_frame(1, 3000);
	fake_usb_queue_read(message, HDR_SIZE + 1000, 0);
	usleep(150000);

	start_ms = carlinkit_get_time_ms();
	carlinkit_stop(ctx);
	ASSERT_TRUE(carlinkit_get_time_ms() - start_ms < 1000);

	end_session(ctx);
	PASS();
}

/* Nor does a payload that keeps arriving, a little at a time */
static void test_stop_during_trickle(void)
{
	struct carlinkit_ctx *ctx;
	uint64_t start_ms;
	size_t sent;

	TEST(stop_during_trickle);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	/* 100 bytes every 50 ms, which is sooner than a read times out */
	build_frame(1, 5000);
	fake_usb_queue_read(message, HDR_SIZE + 100, 0);
	for (sent = HDR_SIZE + 100; sent < HDR_SIZE + 5000; sent += 100)
		fake_usb_queue_read(message + sent, 100, 50);
	usleep(300000);

	start_ms = carlinkit_get_time_ms();
	carlinkit_stop(ctx);
	ASSERT_TRUE(carlinkit_get_time_ms() - start_ms < 1000);

	end_session(ctx);
	PASS();
}

/* No short packet ends the transfer, so libusb reports it as a timeout */
static void test_payload_packet_multiple(void)
{
	struct carlinkit_ctx *ctx;

	TEST(payload_packet_multiple);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	queue_frame(1, 1024, 0);
	queue_frame(2, 3000, 300);

	ASSERT_EQ(wait_frames(2), 2);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(frames[1], 2);

	end_session(ctx);
	PASS();
}

/* A short transfer mid-payload used to make the next read overflow */
static void test_payload_short_transfer(void)
{
	struct carlinkit_ctx *ctx;

	TEST(payload_short_transfer);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	build_frame(1, 40000);
	fake_usb_queue_read(message, HDR_SIZE, 0);
	fake_usb_queue_read(message + HDR_SIZE, 8000, 0);
	fake_usb_queue_read(message + HDR_SIZE + 8000, 32000, 0);
	queue_frame(2, 3000, 0);

	ASSERT_EQ(wait_frames(2), 2);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(frames[1], 2);
	ASSERT_EQ(atomic_load(&disconnects), 0);

	end_session(ctx);
	PASS();
}

static void test_resync_garbage(void)
{
	static uint8_t junk[5000];
	struct carlinkit_stats stats;
	struct carlinkit_header hdr;
	struct carlinkit_ctx *ctx;

	TEST(resync_after_garbage);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	/* Include a stray magic value that is not followed by a header */
	memset(junk, 0x77, sizeof(junk));
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	memcpy(junk + 100, &hdr.magic, sizeof(hdr.magic));

	queue_frame(1, 3000, 0);
	fake_usb_queue_read(junk, sizeof(junk), 0);
	queue_frame(2, 3000, 0);

	ASSERT_EQ(wait_frames(2), 2);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(frames[1], 2);
	ASSERT_EQ(atomic_load(&disconnects), 0);
	carlinkit_get_stats(ctx, &stats);
	ASSERT_EQ(stats.protocol_errors, 1);

	end_session(ctx);
	PASS();
}

/*
 * A message marked as encrypted cannot be read: it is left out, and the ones
 * around it arrive
 */
static void test_encrypted_left_out(void)
{
	struct carlinkit_stats stats;
	struct carlinkit_header hdr;
	struct carlinkit_ctx *ctx;

	TEST(encrypted_message_left_out);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	queue_frame(1, 3000, 0);
	build_frame(9, 3000);
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC_ENCRYPTED);
	memcpy(message, &hdr.magic, sizeof(hdr.magic));
	fake_usb_queue_read(message, HDR_SIZE, 0);
	fake_usb_queue_read(message + HDR_SIZE, 3000, 0);
	queue_frame(2, 3000, 0);

	ASSERT_EQ(wait_frames(2), 2);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(frames[1], 2);
	ASSERT_EQ(atomic_load(&disconnects), 0);
	carlinkit_get_stats(ctx, &stats);
	ASSERT_EQ(stats.protocol_errors, 1);

	end_session(ctx);
	PASS();
}

/* Nor does one without a payload do what its type says */
static void test_encrypted_empty_left_out(void)
{
	static const uint32_t carplay = CARLINKIT_PHONE_WIRE_CARPLAY;
	struct carlinkit_stats stats;
	struct carlinkit_header hdr;
	struct carlinkit_ctx *ctx;
	uint8_t plugged[HDR_SIZE + sizeof(carplay)];
	int waited_ms;

	TEST(encrypted_empty_message_left_out);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_PLUGGED);
	carlinkit_set_length(&hdr, sizeof(carplay));
	memcpy(plugged, &hdr, HDR_SIZE);
	memcpy(plugged + HDR_SIZE, &carplay, sizeof(carplay));
	fake_usb_queue_read(plugged, sizeof(plugged), 0);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC_ENCRYPTED);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_UNPLUGGED);
	carlinkit_set_length(&hdr, 0);
	fake_usb_queue_read(&hdr, HDR_SIZE, 0);
	queue_frame(1, 3000, 0);

	ASSERT_EQ(wait_frames(1), 1);
	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		carlinkit_get_stats(ctx, &stats);
		if (stats.protocol_errors > 0)
			break;
		usleep(10000);
	}
	ASSERT_EQ(stats.protocol_errors, 1);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	end_session(ctx);
	PASS();
}

static void test_resync_split_magic(void)
{
	uint8_t junk[102];
	struct carlinkit_ctx *ctx;

	TEST(resync_magic_split_across_reads);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	/* The first transfer ends two bytes into the next header */
	build_frame(1, 3000);
	memset(junk, 0x77, sizeof(junk));
	memcpy(junk + 100, message, 2);
	fake_usb_queue_read(junk, sizeof(junk), 0);
	fake_usb_queue_read(message + 2, HDR_SIZE + 3000 - 2, 0);

	ASSERT_EQ(wait_frames(1), 1);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(atomic_load(&disconnects), 0);

	end_session(ctx);
	PASS();
}

/* A corrupt length must not swallow the messages that follow */
static void test_resync_oversized_length(void)
{
	struct carlinkit_header hdr;
	struct carlinkit_ctx *ctx;

	TEST(resync_after_oversized_length);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_VIDEO);
	carlinkit_set_length(&hdr, 0xFFFFFFFF);
	fake_usb_queue_read(&hdr, sizeof(hdr), 0);
	/* One transfer, larger than a single USB read */
	build_frame(1, 40000);
	fake_usb_queue_read(message, HDR_SIZE + 40000, 0);

	ASSERT_EQ(wait_frames(1), 1);
	ASSERT_EQ(frames[0], 1);
	ASSERT_EQ(atomic_load(&disconnects), 0);

	end_session(ctx);
	PASS();
}

static void test_resync_gives_up(void)
{
	const size_t len = 1200 * 1024;
	struct carlinkit_ctx *ctx;
	uint8_t *junk;

	TEST(resync_gives_up);
	ctx = start_session();
	ASSERT_NOT_NULL(ctx);

	junk = malloc(len);
	ASSERT_NOT_NULL(junk);
	memset(junk, 0x77, len);
	fake_usb_queue_read(junk, len, 0);
	free(junk);

	ASSERT_EQ(wait_frames(1), 0);
	ASSERT_EQ(atomic_load(&disconnects), 1);

	end_session(ctx);
	PASS();
}

void test_framing(void)
{
	test_payload_stall();
	test_payload_truncated();
	test_stop_during_payload();
	test_stop_during_trickle();
	test_payload_packet_multiple();
	test_payload_short_transfer();
	test_resync_garbage();
	test_encrypted_left_out();
	test_encrypted_empty_left_out();
	test_resync_split_magic();
	test_resync_oversized_length();
	test_resync_gives_up();
}
