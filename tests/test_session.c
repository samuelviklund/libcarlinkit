/* SPDX-License-Identifier: MIT */
/*
 * Start, stop and connection loss tests against the fake libusb
 */

#include <pthread.h>
#include <stdatomic.h>
#include <limits.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "test.h"
#include "fake_usb.h"
#include "internal.h"

#define MAX_STATES 16
#define WAIT_MS	   5000

/* State changes seen by on_state */
static enum carlinkit_state states[MAX_STATES];
static atomic_int state_count;

static atomic_int disconnect_reason;
static atomic_int callback_result;
static int start_result;
static int connect_result;

static void on_state(struct carlinkit_ctx *ctx, enum carlinkit_state state,
		     void *user)
{
	int i = atomic_load(&state_count);

	if (i < MAX_STATES)
		states[i] = state;
	atomic_store(&state_count, i + 1);
}

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	atomic_store(&disconnect_reason, (int)reason);
}

static const struct carlinkit_callbacks callbacks = {
	.on_state = on_state,
	.on_disconnect = on_disconnect,
};

/*
 * Create a connected context.  Start waits phone_ready_ms for a phone, and
 * again after each of the retries.
 */
static struct carlinkit_ctx *connect_ctx_retries(int phone_ready_ms,
						 int retries)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;

	atomic_store(&state_count, 0);
	atomic_store(&disconnect_reason, -1);
	atomic_store(&callback_result, 1);

	carlinkit_config_init(&config);
	config.timeouts.phone_ready_ms = phone_ready_ms;
	config.phone_retries = retries;

	if (carlinkit_init() != CARLINKIT_OK)
		return NULL;
	ctx = carlinkit_ctx_new(&config);
	if (!ctx || carlinkit_connect(ctx) != CARLINKIT_OK) {
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return NULL;
	}

	return ctx;
}

static struct carlinkit_ctx *connect_ctx(int phone_ready_ms)
{
	return connect_ctx_retries(phone_ready_ms,
				   CARLINKIT_DEFAULT_PHONE_RETRIES);
}

static void free_ctx(struct carlinkit_ctx *ctx)
{
	carlinkit_ctx_free(ctx);
	carlinkit_exit();
}

static bool wait_until(atomic_int *value, int unwanted)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		if (atomic_load(value) != unwanted)
			return true;
		usleep(10000);
	}

	return false;
}

static void queue_phone_plugged(uint32_t type)
{
	struct {
		struct carlinkit_header hdr;
		uint32_t type;
	} msg;

	carlinkit_set_magic(&msg.hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&msg.hdr, CARLINKIT_WIRE_PLUGGED);
	carlinkit_set_length(&msg.hdr, sizeof(msg.type));
	msg.type = htole32(type);
	fake_usb_queue_read(&msg, sizeof(msg), 0);
}

static void queue_message(uint32_t type, const void *payload, size_t len)
{
	uint8_t msg[sizeof(struct carlinkit_header) + 32];
	struct carlinkit_header hdr;

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_type(&hdr, type);
	carlinkit_set_length(&hdr, (uint32_t)len);
	memcpy(msg, &hdr, sizeof(hdr));
	if (len > 0)
		memcpy(msg + sizeof(hdr), payload, len);
	fake_usb_queue_read(msg, sizeof(hdr) + len, 0);
}

static void *start_thread(void *arg)
{
	start_result = carlinkit_start(arg, &callbacks);
	return NULL;
}

static void *connect_thread(void *arg)
{
	connect_result = carlinkit_connect(arg);
	return NULL;
}

static void *stop_thread(void *arg)
{
	carlinkit_stop(arg);
	return NULL;
}

static void test_start_phone_connects(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;

	TEST(start_returns_when_phone_connects);
	ctx = connect_ctx(3000);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(300000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);

	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	free_ctx(ctx);
	PASS();
}

/* Resetting the dongle does not help if the phone is not supported */
static void test_start_unsupported_phone(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int opens;

	TEST(start_accepts_unsupported_phone);
	ctx = connect_ctx(1000);
	ASSERT_NOT_NULL(ctx);
	opens = fake_usb_open_count();

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(300000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_HICAR);
	pthread_join(thread, NULL);

	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_OTHER);

	free_ctx(ctx);
	PASS();
}

/* Each reset opens the device twice: to reset it, and again afterwards */
static void check_retries(int retries)
{
	struct carlinkit_ctx *ctx;
	int opens;

	ctx = connect_ctx_retries(200, retries);
	ASSERT_NOT_NULL(ctx);
	opens = fake_usb_open_count();

	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens + 2 * retries);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_NONE);

	free_ctx(ctx);
	PASS();
}

static void test_start_no_retries(void)
{
	TEST(start_without_retries);
	check_retries(0);
}

static void test_start_one_retry(void)
{
	TEST(start_with_one_retry);
	check_retries(1);
}

/*
 * A phone that is connecting wirelessly when the wait runs out is waited for,
 * not cut off by a reset
 */
static void test_start_waits_for_connecting_phone(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int opens;

	TEST(start_waits_for_connecting_phone);
	ctx = connect_ctx(300);
	ASSERT_NOT_NULL(ctx);
	opens = fake_usb_open_count();

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_message(CARLINKIT_WIRE_BT_CONNECTING, "AA:BB:CC:DD:EE:FF", 17);
	usleep(900000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);

	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	free_ctx(ctx);
	PASS();
}

/* An attempt that ended no longer holds the reset back */
static void test_start_resets_after_failed_attempt(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int opens;

	TEST(start_resets_after_failed_attempt);
	ctx = connect_ctx_retries(300, 1);
	ASSERT_NOT_NULL(ctx);
	opens = fake_usb_open_count();

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_message(CARLINKIT_WIRE_BT_CONNECTING, "AA:BB:CC:DD:EE:FF", 17);
	queue_message(CARLINKIT_WIRE_BT_ENDED, NULL, 0);
	pthread_join(thread, NULL);

	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens + 2);

	free_ctx(ctx);
	PASS();
}

/* An attempt left open by a start that was stopped does not count later */
static void test_restart_after_stopped_attempt(void)
{
	struct carlinkit_ctx *ctx;
	struct timespec begin;
	struct timespec end;
	pthread_t thread;

	TEST(restart_after_stopped_attempt);
	ctx = connect_ctx_retries(300, 0);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_message(CARLINKIT_WIRE_BT_CONNECTING, "AA:BB:CC:DD:EE:FF", 17);
	usleep(600000);
	carlinkit_stop(ctx);
	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_ERR_INTERRUPTED);

	clock_gettime(CLOCK_MONOTONIC, &begin);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	clock_gettime(CLOCK_MONOTONIC, &end);
	ASSERT_TRUE(end.tv_sec - begin.tv_sec < 3);

	free_ctx(ctx);
	PASS();
}

/*
 * A stop forgets the phone.  The dongle does not announce it again when the
 * session is started anew, so the start resets the dongle for it, and once
 * more when no phone comes.
 */
static void test_restart_after_phone(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int opens;

	TEST(restart_after_phone_waits_again);
	ctx = connect_ctx_retries(300, 1);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	ASSERT_EQ(carlinkit_stop(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_NONE);

	opens = fake_usb_open_count();
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens + 4);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_NONE);

	free_ctx(ctx);
	PASS();
}

/* Have a session with a phone and stop it */
static bool session_with_phone(struct carlinkit_ctx *ctx)
{
	pthread_t thread;

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);

	return start_result == CARLINKIT_OK &&
	       carlinkit_stop(ctx) == CARLINKIT_OK;
}

/*
 * The reset for a second session comes at once, not after a wait for a phone
 * that the dongle does not announce
 */
static void test_restart_resets_at_once(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int opens, waited_ms;

	TEST(restart_resets_at_once);
	ctx = connect_ctx_retries(5000, 1);
	ASSERT_NOT_NULL(ctx);
	ASSERT_TRUE(session_with_phone(ctx));

	opens = fake_usb_open_count();
	pthread_create(&thread, NULL, start_thread, ctx);
	for (waited_ms = 0; waited_ms < 2000; waited_ms += 10) {
		if (fake_usb_open_count() == opens + 2 &&
		    carlinkit_get_state(ctx) == CARLINKIT_STATE_STREAMING)
			break;
		usleep(10000);
	}
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);

	ASSERT_TRUE(waited_ms < 2000);
	ASSERT_EQ(start_result, CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens + 2);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	free_ctx(ctx);
	PASS();
}

/* Without retries the dongle is not reset for a second session either */
static void test_restart_without_retries(void)
{
	struct carlinkit_ctx *ctx;
	int opens;

	TEST(restart_without_retries_does_not_reset);
	ctx = connect_ctx_retries(300, 0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_TRUE(session_with_phone(ctx));

	opens = fake_usb_open_count();
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	ASSERT_EQ(fake_usb_open_count(), opens);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);

	free_ctx(ctx);
	PASS();
}

/* The longest wait can still be extended, and cancelled */
static void test_longest_wait_extended(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;

	TEST(longest_wait_extended);
	ctx = connect_ctx(INT_MAX);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(100000);
	queue_message(CARLINKIT_WIRE_BT_CONNECTING, "AA:BB:CC:DD:EE:FF", 17);
	usleep(300000);
	carlinkit_stop(ctx);
	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_ERR_INTERRUPTED);

	free_ctx(ctx);
	PASS();
}

/*
 * Cancel start after delay_ms.  With a 200 ms phone timeout, 700 ms is in the
 * pause before the first reconnect.
 */
static void check_cancel(int phone_ready_ms, int delay_ms)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	uint64_t start_ms;
	int opens;

	ctx = connect_ctx(phone_ready_ms);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep((useconds_t)delay_ms * 1000);

	start_ms = carlinkit_get_time_ms();
	ASSERT_EQ(carlinkit_disconnect(ctx), CARLINKIT_OK);
	ASSERT_TRUE(carlinkit_get_time_ms() - start_ms < 1000);
	opens = fake_usb_open_count();

	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_ERR_INTERRUPTED);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_DISCONNECTED);
	ASSERT_EQ(fake_usb_open_count(), opens);

	free_ctx(ctx);
	PASS();
}

static void test_disconnect_cancels_wait(void)
{
	TEST(disconnect_cancels_phone_wait);
	check_cancel(3000, 300);
}

static void test_disconnect_cancels_retry(void)
{
	TEST(disconnect_cancels_retry_pause);
	check_cancel(200, 700);
}

/* 250 ms after the first open, the device is settling after the reset */
static void test_disconnect_cancels_connect(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int waited_ms;
	int opens;

	TEST(disconnect_cancels_connect);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	carlinkit_disconnect(ctx);
	opens = fake_usb_open_count();

	pthread_create(&thread, NULL, connect_thread, ctx);
	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		if (fake_usb_open_count() != opens)
			break;
		usleep(10000);
	}
	/* Half way through the wait after the reset */
	usleep(CARLINKIT_RESET_SETTLE_MS * 500);
	ASSERT_EQ(carlinkit_disconnect(ctx), CARLINKIT_OK);
	pthread_join(thread, NULL);

	ASSERT_EQ(connect_result, CARLINKIT_ERR_INTERRUPTED);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_DISCONNECTED);
	ASSERT_EQ(fake_usb_handle_misuse(), 0);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);

	free_ctx(ctx);
	PASS();
}

/* Meaningful under AddressSanitizer */
static void test_free_during_start(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;

	TEST(free_waits_for_start);
	ctx = connect_ctx(3000);
	ASSERT_NOT_NULL(ctx);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(300000);
	free_ctx(ctx);
	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_ERR_INTERRUPTED);
	PASS();
}

static void test_concurrent_stop(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t threads[4];
	int i;

	TEST(concurrent_stop);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	for (i = 0; i < 4; i++)
		pthread_create(&threads[i], NULL, stop_thread, ctx);
	for (i = 0; i < 4; i++)
		pthread_join(threads[i], NULL);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_CONNECTED);

	free_ctx(ctx);
	PASS();
}

static void test_state_callbacks(void)
{
	struct carlinkit_ctx *ctx;

	TEST(state_callbacks);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);

	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	carlinkit_stop(ctx);
	ASSERT_EQ(atomic_load(&state_count), 2);
	ASSERT_EQ(states[0], CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(states[1], CARLINKIT_STATE_CONNECTED);

	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	carlinkit_disconnect(ctx);
	ASSERT_EQ(atomic_load(&state_count), 4);
	ASSERT_EQ(states[2], CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(states[3], CARLINKIT_STATE_DISCONNECTED);

	free_ctx(ctx);
	PASS();
}

static atomic_bool hold_streaming;
static atomic_bool in_streaming;
static atomic_int state_in_callback;

/* As on_state, but STREAMING does not return until it is let go */
static void on_state_held(struct carlinkit_ctx *ctx, enum carlinkit_state state,
			  void *user)
{
	on_state(ctx, state, user);
	if (state != CARLINKIT_STATE_STREAMING)
		return;

	atomic_store(&in_streaming, true);
	while (atomic_load(&hold_streaming))
		usleep(1000);
	atomic_store(&state_in_callback, (int)carlinkit_get_state(ctx));
}

static void *start_held_thread(void *arg)
{
	static const struct carlinkit_callbacks held = {
		.on_state = on_state_held,
		.on_disconnect = on_disconnect,
	};

	start_result = carlinkit_start(arg, &held);
	return NULL;
}

/*
 * A connection lost while the application is being told of STREAMING is
 * told after that, and not in between by the thread that noticed
 */
static void test_state_order(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int states_early;
	int reason_early;
	int waited_ms;

	TEST(state_changes_told_in_order);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	atomic_store(&hold_streaming, true);
	atomic_store(&in_streaming, false);
	atomic_store(&state_in_callback, -1);

	pthread_create(&thread, NULL, start_held_thread, ctx);
	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		if (atomic_load(&in_streaming))
			break;
		usleep(10000);
	}
	fake_usb_unplug();
	usleep(300000);
	states_early = atomic_load(&state_count);
	reason_early = atomic_load(&disconnect_reason);

	/* Let go before anything is checked, so the thread always ends */
	atomic_store(&hold_streaming, false);
	pthread_join(thread, NULL);
	ASSERT_TRUE(atomic_load(&in_streaming));
	ASSERT_EQ(states_early, 1);
	ASSERT_EQ(reason_early, -1);
	ASSERT_EQ(atomic_load(&state_in_callback), CARLINKIT_STATE_STREAMING);

	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&state_count), 2);
	ASSERT_EQ(states[0], CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(states[1], CARLINKIT_STATE_DISCONNECTED);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_DISCONNECTED);

	free_ctx(ctx);
	PASS();
}

static void test_sync_session(void)
{
	struct carlinkit_msg msg;
	struct carlinkit_ctx *ctx;

	TEST(sync_session_messages);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);

	ASSERT_EQ(carlinkit_start(ctx, NULL), CARLINKIT_OK);
	carlinkit_disconnect(ctx);

	/* What is left can still be read after disconnecting */
	ASSERT_EQ(carlinkit_recv_message(ctx, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_STATE);
	ASSERT_EQ(msg.state, CARLINKIT_STATE_STREAMING);

	/* The unread DISCONNECTED message must not show up after a restart */
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_start(ctx, NULL), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_recv_message(ctx, &msg, 0), CARLINKIT_OK);
	ASSERT_EQ(msg.type, CARLINKIT_MSG_STATE);
	ASSERT_EQ(msg.state, CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(carlinkit_recv_message(ctx, &msg, 0), CARLINKIT_ERR_TIMEOUT);

	free_ctx(ctx);
	PASS();
}

static void *receive_thread(void *arg)
{
	struct carlinkit_msg msg;
	int ret;

	do {
		ret = carlinkit_recv_message(arg, &msg, -1);
		if (ret == CARLINKIT_OK)
			carlinkit_msg_free(&msg);
	} while (ret == CARLINKIT_OK);
	atomic_store(&callback_result, ret);

	return NULL;
}

static void test_stop_wakes_receiver(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;

	TEST(stop_wakes_receiver);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, NULL), CARLINKIT_OK);

	pthread_create(&thread, NULL, receive_thread, ctx);
	usleep(100000);
	carlinkit_stop(ctx);
	ASSERT_TRUE(wait_until(&callback_result, 1));
	ASSERT_EQ(atomic_load(&callback_result), CARLINKIT_ERR_NOT_CONNECTED);
	pthread_join(thread, NULL);

	free_ctx(ctx);
	PASS();
}

static void on_phone_stop(struct carlinkit_ctx *ctx,
			  enum carlinkit_phone_type type, void *user)
{
	atomic_store(&callback_result, carlinkit_stop(ctx));
}

static void on_state_disconnect(struct carlinkit_ctx *ctx,
				enum carlinkit_state state, void *user)
{
	atomic_store(&callback_result, carlinkit_disconnect(ctx));
}

static void test_stop_in_callback(void)
{
	struct carlinkit_callbacks cb = { 0 };
	struct carlinkit_ctx *ctx;

	TEST(stop_in_callback_refused);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);

	/* From the reader thread */
	cb.on_phone = on_phone_stop;
	ASSERT_EQ(carlinkit_start(ctx, &cb), CARLINKIT_OK);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	ASSERT_TRUE(wait_until(&callback_result, 1));
	ASSERT_EQ(atomic_load(&callback_result), CARLINKIT_ERR_BUSY);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(carlinkit_stop(ctx), CARLINKIT_OK);

	/* From the thread that called start */
	atomic_store(&callback_result, 1);
	cb.on_phone = NULL;
	cb.on_state = on_state_disconnect;
	ASSERT_EQ(carlinkit_start(ctx, &cb), CARLINKIT_OK);
	ASSERT_EQ(atomic_load(&callback_result), CARLINKIT_ERR_BUSY);

	free_ctx(ctx);
	PASS();
}

static void test_unplug(void)
{
	struct carlinkit_ctx *ctx;

	TEST(unplug_and_reconnect);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	fake_usb_unplug();
	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&disconnect_reason),
		  CARLINKIT_DISCONNECT_UNPLUGGED);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_DISCONNECTED);
	ASSERT_EQ(states[atomic_load(&state_count) - 1],
		  CARLINKIT_STATE_DISCONNECTED);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks),
		  CARLINKIT_ERR_NOT_CONNECTED);

	/* No explicit disconnect needed */
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	free_ctx(ctx);
	PASS();
}

static void test_partial_write(void)
{
	struct carlinkit_ctx *ctx;

	TEST(partial_write_ends_connection);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	fake_usb_break_next_write();
	ASSERT_EQ(carlinkit_send_touch(ctx, 1, 1, CARLINKIT_TOUCH_DOWN),
		  CARLINKIT_ERR_IO);
	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&disconnect_reason),
		  CARLINKIT_DISCONNECT_USB_ERROR);

	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_send_touch(ctx, 1, 1, CARLINKIT_TOUCH_DOWN),
		  CARLINKIT_OK);

	free_ctx(ctx);
	PASS();
}

/* So does a write that fails partway with another error than a timeout */
static void test_partial_write_error(void)
{
	struct carlinkit_ctx *ctx;

	TEST(partial_write_error_ends_connection);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	fake_usb_fail_next_write();
	ASSERT_EQ(carlinkit_send_touch(ctx, 1, 1, CARLINKIT_TOUCH_DOWN),
		  CARLINKIT_ERR_IO);
	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&disconnect_reason),
		  CARLINKIT_DISCONNECT_USB_ERROR);

	free_ctx(ctx);
	PASS();
}

/* What one dongle said is not kept for the next connection */
static void test_dongle_info_forgotten(void)
{
	struct carlinkit_dongle_info info = { 0 };
	struct carlinkit_ctx *ctx;
	int waited_ms;

	TEST(dongle_info_forgotten_on_disconnect);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	queue_message(CARLINKIT_WIRE_BT_ADDR, "00:11:22:33:44:55", 17);
	queue_message(CARLINKIT_WIRE_BT_DEVICE_NAME, "Dongle", 6);
	queue_message(CARLINKIT_WIRE_WIFI_DEVICE_NAME, "Dongle-wifi", 11);
	queue_message(CARLINKIT_WIRE_SOFTWARE_VERSION, "2.0.1", 5);
	for (waited_ms = 0; waited_ms < 2000; waited_ms += 10) {
		carlinkit_dongle_info_free(&info);
		ASSERT_EQ(carlinkit_get_dongle_info(ctx, &info), CARLINKIT_OK);
		if (info.firmware_version)
			break;
		usleep(10000);
	}
	ASSERT_NOT_NULL(info.firmware_version);
	ASSERT_NOT_NULL(info.bt_address);
	ASSERT_NOT_NULL(info.bt_name);
	ASSERT_NOT_NULL(info.wifi_name);
	carlinkit_dongle_info_free(&info);

	ASSERT_EQ(carlinkit_disconnect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_get_dongle_info(ctx, &info), CARLINKIT_OK);
	ASSERT_NULL(info.firmware_version);
	ASSERT_NULL(info.bt_address);
	ASSERT_NULL(info.bt_name);
	ASSERT_NULL(info.wifi_name);

	free_ctx(ctx);
	PASS();
}

/*
 * A reset right after a close does not restart the tested dongle, so a connect
 * leaves it alone for a while first
 */
static void test_reset_waits_after_close(void)
{
	struct carlinkit_ctx *ctx;

	TEST(reset_waits_after_close);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_disconnect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_TRUE(fake_usb_reset_after_close_ms() >=
		    CARLINKIT_CLOSE_SETTLE_MS);

	free_ctx(ctx);
	PASS();
}

/* A dongle that hangs stays on the bus: only the heartbeat notices */
static void test_hung_dongle(void)
{
	struct carlinkit_ctx *ctx;

	TEST(hung_dongle_ends_connection);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ctx->config.timeouts.usb_write_ms = 20;
	ctx->config.timeouts.heartbeat_ms = 50;
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	fake_usb_time_out_writes(INT_MAX);
	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&disconnect_reason),
		  CARLINKIT_DISCONNECT_TIMEOUT);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_DISCONNECTED);

	/* The timeouts before do not count against the new connection */
	atomic_store(&disconnect_reason, -1);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	usleep(300000);
	ASSERT_EQ(atomic_load(&disconnect_reason), -1);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);

	free_ctx(ctx);
	PASS();
}

/* Only write timeouts in a row end the connection */
static void test_write_timeouts_in_a_row(void)
{
	struct carlinkit_ctx *ctx;
	int round, i;

	TEST(write_timeouts_in_a_row);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ctx->config.timeouts.usb_write_ms = 20;
	ctx->config.timeouts.heartbeat_ms = 0;
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	for (round = 0; round < 2; round++) {
		fake_usb_time_out_writes(CARLINKIT_MAX_WRITE_TIMEOUTS - 1);
		for (i = 0; i < CARLINKIT_MAX_WRITE_TIMEOUTS - 1; i++)
			ASSERT_EQ(carlinkit_send_touch(ctx, 1, 1,
						       CARLINKIT_TOUCH_MOVE),
				  CARLINKIT_ERR_TIMEOUT);
		ASSERT_EQ(carlinkit_send_touch(ctx, 1, 1, CARLINKIT_TOUCH_MOVE),
			  CARLINKIT_OK);
	}

	/* Longer than the reader takes to look */
	usleep(300000);
	ASSERT_EQ(atomic_load(&disconnect_reason), -1);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);

	free_ctx(ctx);
	PASS();
}

static void test_drop_after_reset(void)
{
	struct carlinkit_ctx *ctx;

	TEST(connect_waits_for_drop_after_reset);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	carlinkit_disconnect(ctx);

	fake_usb_drop_after_reset(1000);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	free_ctx(ctx);
	PASS();
}

static void test_read_stall(void)
{
	struct carlinkit_ctx *ctx;

	TEST(read_stall_cleared);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);

	fake_usb_stall_reads(2);
	usleep(300000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	usleep(300000);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_STREAMING);
	ASSERT_EQ(carlinkit_get_phone_type(ctx), CARLINKIT_PHONE_CARPLAY);

	/* A stall that does not go away ends the connection */
	fake_usb_stall_reads(1000);
	ASSERT_TRUE(wait_until(&disconnect_reason, -1));
	ASSERT_EQ(atomic_load(&disconnect_reason),
		  CARLINKIT_DISCONNECT_USB_ERROR);

	free_ctx(ctx);
	PASS();
}

static void test_input_and_stats(void)
{
	static const uint8_t pcm[4];
	struct carlinkit_stats stats;
	struct carlinkit_ctx *ctx;

	TEST(input_and_stats);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);

	memset(&stats, 0xFF, sizeof(stats));
	ASSERT_EQ(carlinkit_get_stats(ctx, &stats), CARLINKIT_OK);
	ASSERT_EQ(stats.fps_average, 0);
	ASSERT_EQ(stats.uptime_ms, 0);

	ASSERT_EQ(carlinkit_send_audio(ctx, pcm, sizeof(pcm), 16000),
		  CARLINKIT_OK);
	ASSERT_EQ(carlinkit_send_audio(ctx, pcm, sizeof(pcm), 22050),
		  CARLINKIT_ERR_INVALID_PARAM);

	free_ctx(ctx);
	PASS();
}

static uint32_t le32_at(const uint8_t *buf, size_t pos)
{
	uint32_t value;

	memcpy(&value, buf + pos, sizeof(value));

	return le32toh(value);
}

/* Read back the last message written.  Returns its type, or 0 */
static uint32_t last_message(uint8_t *buf, size_t size, size_t payload_len)
{
	size_t total = sizeof(struct carlinkit_header) + payload_len;
	uint32_t type;

	if (total > size || fake_usb_last_write(buf, size) != total)
		return 0;
	if (le32_at(buf, 0) != CARLINKIT_MAGIC ||
	    le32_at(buf, 4) != payload_len)
		return 0;

	type = le32_at(buf, 8);

	return le32_at(buf, 12) == ~type ? type : 0;
}

/* The bytes of the messages that carry input */
static void test_input_bytes(void)
{
	static const uint8_t pcm[4] = { 1, 2, 3, 4 };
	/* Two fingers: each goes down alone, both move, each lifts alone */
	static const struct {
		size_t count;
		struct carlinkit_touch_point points[2];
		uint32_t wire[8]; /* x and y as float bits, action, id */
	} gesture[] = {
		{ 1,
		  { { .id = 0,
		      .x = 400,
		      .y = 240,
		      .action = CARLINKIT_TOUCH_DOWN } },
		  { 0x3F000000, 0x3F000000, 1, 0 } },
		{ 1,
		  { { .id = 1,
		      .x = 200,
		      .y = 120,
		      .action = CARLINKIT_TOUCH_DOWN } },
		  { 0x3E800000, 0x3E800000, 1, 1 } },
		{ 2,
		  { { .id = 0,
		      .x = 900,
		      .y = 0,
		      .action = CARLINKIT_TOUCH_MOVE },
		    { .id = 1,
		      .x = 0,
		      .y = 480,
		      .action = CARLINKIT_TOUCH_MOVE } },
		  { 0x3F800000, 0x00000000, 2, 0, 0x00000000, 0x3F800000, 2,
		    1 } },
		{ 1,
		  { { .id = 1,
		      .x = 0,
		      .y = 480,
		      .action = CARLINKIT_TOUCH_UP } },
		  { 0x00000000, 0x3F800000, 0, 1 } },
		{ 1,
		  { { .id = 0,
		      .x = 800,
		      .y = 0,
		      .action = CARLINKIT_TOUCH_UP } },
		  { 0x3F800000, 0x00000000, 0, 0 } },
	};
	struct carlinkit_touch_point six[6];
	struct carlinkit_touch_point bad = { .action = 0 };
	struct carlinkit_ctx *ctx;
	uint8_t buf[128];
	uint8_t *payload = buf + sizeof(struct carlinkit_header);
	size_t i, j;

	TEST(input_bytes);
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);

	/* Microphone: decode type, volume, audio type, then the samples */
	ASSERT_EQ(carlinkit_send_audio(ctx, pcm, sizeof(pcm), 16000),
		  CARLINKIT_OK);
	ASSERT_EQ(last_message(buf, sizeof(buf), 12 + sizeof(pcm)), 0x07);
	ASSERT_EQ(le32_at(payload, 0), 5);
	ASSERT_EQ(le32_at(payload, 4), 0);
	ASSERT_EQ(le32_at(payload, 8), 3);
	ASSERT_EQ(memcmp(payload + 12, pcm, sizeof(pcm)), 0);

	/* Touch: action, then x and y in 0 to 10000 of an 800x480 display */
	ASSERT_EQ(carlinkit_send_touch(ctx, 400, 480, CARLINKIT_TOUCH_DOWN),
		  CARLINKIT_OK);
	ASSERT_EQ(last_message(buf, sizeof(buf), 16), 0x05);
	ASSERT_EQ(le32_at(payload, 0), 14);
	ASSERT_EQ(le32_at(payload, 4), 5000);
	ASSERT_EQ(le32_at(payload, 8), 10000);
	ASSERT_EQ(le32_at(payload, 12), 0);

	/* Multi-touch: 16 bytes a point and no count */
	for (i = 0; i < sizeof(gesture) / sizeof(gesture[0]); i++) {
		ASSERT_EQ(carlinkit_send_multitouch(ctx, gesture[i].points,
						    gesture[i].count),
			  CARLINKIT_OK);
		ASSERT_EQ(last_message(buf, sizeof(buf), gesture[i].count * 16),
			  0x17);
		for (j = 0; j < gesture[i].count * 4; j++)
			ASSERT_EQ(le32_at(payload, j * 4), gesture[i].wire[j]);
	}

	/* At most five fingers, each with its own id and a touch action */
	memset(six, 0, sizeof(six));
	for (i = 0; i < 6; i++) {
		six[i].id = (uint32_t)i;
		six[i].action = CARLINKIT_TOUCH_MOVE;
	}
	ASSERT_EQ(carlinkit_send_multitouch(ctx, six, 5), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_send_multitouch(ctx, six, 6),
		  CARLINKIT_ERR_INVALID_PARAM);
	six[4].id = 0;
	ASSERT_EQ(carlinkit_send_multitouch(ctx, six, 5),
		  CARLINKIT_ERR_INVALID_PARAM);
	ASSERT_EQ(carlinkit_send_multitouch(ctx, &bad, 1),
		  CARLINKIT_ERR_INVALID_PARAM);

	/* A key is a command */
	ASSERT_EQ(carlinkit_send_command(ctx, CARLINKIT_CMD_SELECT_DOWN),
		  CARLINKIT_OK);
	ASSERT_EQ(last_message(buf, sizeof(buf), 4), 0x08);
	ASSERT_EQ(le32_at(payload, 0), 104);

	free_ctx(ctx);
	PASS();
}

/* The names the start sequence gives the dongle */
static void test_names_sent(void)
{
	static const char path[] = "/etc/box_name";
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	uint8_t buf[128];
	uint8_t *payload = buf + sizeof(struct carlinkit_header);

	TEST(names_sent);
	carlinkit_config_init(&config);
	config.box_name = "Box";
	config.bt_name = "My Car";
	config.wifi_name = "My-WiFi_1";

	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_init_sequence(ctx), CARLINKIT_OK);

	/* Bluetooth and WiFi: the name alone, without a terminator */
	ASSERT_EQ(fake_usb_find_write(0x0D, buf, sizeof(buf)), 16 + 6);
	ASSERT_EQ(le32_at(buf, 4), 6);
	ASSERT_EQ(memcmp(payload, "My Car", 6), 0);
	ASSERT_EQ(fake_usb_find_write(0x0E, buf, sizeof(buf)), 16 + 9);
	ASSERT_EQ(le32_at(buf, 4), 9);
	ASSERT_EQ(memcmp(payload, "My-WiFi_1", 9), 0);

	/* The box name is the last file sent: path, then the name alone */
	ASSERT_EQ(fake_usb_find_write(0x99, buf, sizeof(buf)),
		  16 + 4 + sizeof(path) + 4 + 3);
	ASSERT_EQ(le32_at(payload, 0), sizeof(path));
	ASSERT_EQ(memcmp(payload + 4, path, sizeof(path)), 0);
	ASSERT_EQ(le32_at(payload, 4 + sizeof(path)), 3);
	ASSERT_EQ(memcmp(payload + 8 + sizeof(path), "Box", 3), 0);

	free_ctx(ctx);

	/* Without names for Bluetooth and WiFi nothing is sent for them */
	ctx = connect_ctx(0);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_init_sequence(ctx), CARLINKIT_OK);
	ASSERT_EQ(fake_usb_find_write(0x0D, buf, sizeof(buf)), 0);
	ASSERT_EQ(fake_usb_find_write(0x0E, buf, sizeof(buf)), 0);

	free_ctx(ctx);
	PASS();
}

/* What the trace callback saw */
static atomic_int trace_sent;
static atomic_int trace_open_len;
static atomic_int trace_heartbeats;
static atomic_int trace_phone;

static void on_trace(struct carlinkit_ctx *ctx, bool to_dongle, uint32_t type,
		     const uint8_t *payload, size_t len, void *user)
{
	if (user != &trace_sent)
		return;

	if (to_dongle) {
		atomic_fetch_add(&trace_sent, 1);
		if (type == CARLINKIT_WIRE_OPEN)
			atomic_store(&trace_open_len, (int)len);
		if (type == CARLINKIT_WIRE_HEARTBEAT && !payload && len == 0)
			atomic_fetch_add(&trace_heartbeats, 1);
	} else if (type == CARLINKIT_WIRE_PLUGGED && len == 4) {
		atomic_store(&trace_phone, (int)le32_at(payload, 0));
	}
}

/* The trace callback gets what is sent and what is read */
static void test_trace(void)
{
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	int sent;

	TEST(trace);
	atomic_store(&trace_sent, 0);
	atomic_store(&trace_open_len, 0);
	atomic_store(&trace_heartbeats, 0);
	atomic_store(&trace_phone, 0);

	ASSERT_EQ(carlinkit_set_trace_callback(NULL, on_trace, NULL),
		  CARLINKIT_ERR_INVALID_PARAM);

	ctx = connect_ctx(3000);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_set_trace_callback(ctx, on_trace, &trace_sent),
		  CARLINKIT_OK);

	pthread_create(&thread, NULL, start_thread, ctx);
	usleep(300000);
	queue_phone_plugged(CARLINKIT_PHONE_WIRE_CARPLAY);
	pthread_join(thread, NULL);
	ASSERT_EQ(start_result, CARLINKIT_OK);

	ASSERT_EQ(atomic_load(&trace_open_len),
		  (int)sizeof(struct carlinkit_config_payload));
	ASSERT_EQ(atomic_load(&trace_phone), CARLINKIT_PHONE_WIRE_CARPLAY);

	/* A message without a payload: NULL and no length */
	ASSERT_EQ(carlinkit_send_heartbeat(ctx), CARLINKIT_OK);
	ASSERT_TRUE(atomic_load(&trace_heartbeats) > 0);

	/* Turned off, nothing more arrives */
	ASSERT_EQ(carlinkit_set_trace_callback(ctx, NULL, NULL), CARLINKIT_OK);
	carlinkit_stop(ctx);
	sent = atomic_load(&trace_sent);
	ASSERT_EQ(carlinkit_send_command(ctx, CARLINKIT_CMD_HOME),
		  CARLINKIT_OK);
	ASSERT_EQ(atomic_load(&trace_sent), sent);

	free_ctx(ctx);
	PASS();
}

/* The side of the driver's seat: 0 for the left, 1 for the right */
static void test_hand_drive_sent(void)
{
	static const char path[] = "/tmp/hand_drive_mode";
	size_t total = 16 + 4 + sizeof(path) + 4 + 4;
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	uint8_t buf[128];
	int right;

	TEST(hand_drive_sent);

	for (right = 0; right <= 1; right++) {
		carlinkit_config_init(&config);
		config.left_hand_drive = !right;

		ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
		ctx = carlinkit_ctx_new(&config);
		ASSERT_NOT_NULL(ctx);
		ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);
		ASSERT_EQ(carlinkit_init_sequence(ctx), CARLINKIT_OK);

		ASSERT_EQ(fake_usb_find_file(path, buf, sizeof(buf)), total);
		ASSERT_EQ(le32_at(buf, total - 8), 4);
		ASSERT_EQ(le32_at(buf, total - 4), (uint32_t)right);

		free_ctx(ctx);
	}

	PASS();
}

/* Both bulk endpoints must come from the same interface */
static void test_endpoint_interfaces(void)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	int split, later, interface;
	uint8_t ep_in, ep_out;

	TEST(endpoints_from_one_interface);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);

	fake_usb_set_interfaces(FAKE_USB_SPLIT_ENDPOINTS);
	split = carlinkit_connect(ctx);
	fake_usb_set_interfaces(FAKE_USB_LATER_INTERFACE);
	later = carlinkit_connect(ctx);
	interface = ctx->usb.interface;
	ep_in = ctx->usb.ep_in;
	ep_out = ctx->usb.ep_out;
	fake_usb_set_interfaces(FAKE_USB_ONE_INTERFACE);

	ASSERT_EQ(split, CARLINKIT_ERR_USB);
	ASSERT_EQ(later, CARLINKIT_OK);
	ASSERT_EQ(interface, 1);
	ASSERT_EQ(ep_in, 0x82);
	ASSERT_EQ(ep_out, 0x02);

	free_ctx(ctx);
	PASS();
}

void test_session(void)
{
	test_start_phone_connects();
	test_start_unsupported_phone();
	test_start_no_retries();
	test_start_one_retry();
	test_start_waits_for_connecting_phone();
	test_start_resets_after_failed_attempt();
	test_restart_after_stopped_attempt();
	test_restart_after_phone();
	test_restart_resets_at_once();
	test_restart_without_retries();
	test_longest_wait_extended();
	test_disconnect_cancels_wait();
	test_disconnect_cancels_retry();
	test_disconnect_cancels_connect();
	test_free_during_start();
	test_concurrent_stop();
	test_state_callbacks();
	test_state_order();
	test_sync_session();
	test_stop_wakes_receiver();
	test_stop_in_callback();
	test_unplug();
	test_partial_write();
	test_partial_write_error();
	test_dongle_info_forgotten();
	test_reset_waits_after_close();
	test_hung_dongle();
	test_write_timeouts_in_a_row();
	test_drop_after_reset();
	test_read_stall();
	test_input_and_stats();
	test_input_bytes();
	test_names_sent();
	test_hand_drive_sent();
	test_trace();
	test_endpoint_interfaces();
}
