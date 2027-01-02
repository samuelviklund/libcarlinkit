/* SPDX-License-Identifier: MIT */
/*
 * Context, connection and hotplug tests against the fake libusb
 */

#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include "test.h"
#include "fake_usb.h"
#include "internal.h"

#define RACE_ITERATIONS 5
#define SENDER_THREADS	4
#define SEND_PAUSE_US	500

int test_pass;
int test_fail;
int test_total;

extern void test_framing(void);
extern void test_session(void);
extern void test_replay(void);

static atomic_bool sending;
static atomic_int hotplug_calls;
static bool hotplug_connected;
static bool hotplug_connect_ok;
static void *hotplug_user;

/*
 * An empty icon must not leave the context owning the caller's buffer
 */
static void test_empty_icon_not_owned(void)
{
	static const uint8_t icon[1];
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;

	TEST(empty_icon_not_owned);
	carlinkit_config_init(&config);
	config.oem_icon.data = icon;
	config.oem_icon.size = 0;

	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_NULL(ctx->config.oem_icon.data);

	carlinkit_ctx_free(ctx);
	PASS();
}

static void test_icon_copied(void)
{
	static const uint8_t icon[] = { 1, 2, 3 };
	static const char label[] = "Car";
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;

	TEST(icon_copied);
	carlinkit_config_init(&config);
	config.oem_icon.data = icon;
	config.oem_icon.size = sizeof(icon);
	config.oem_icon.label = label;

	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_NOT_NULL(ctx->config.oem_icon.data);
	ASSERT_TRUE(ctx->config.oem_icon.data != icon);
	ASSERT_EQ(memcmp(ctx->config.oem_icon.data, icon, sizeof(icon)), 0);
	ASSERT_TRUE(ctx->config.oem_icon.label != label);
	ASSERT_STR_EQ(ctx->config.oem_icon.label, label);

	carlinkit_ctx_free(ctx);
	PASS();
}

static void on_hotplug(bool connected, void *user)
{
	hotplug_connected = connected;
	hotplug_user = user;
	atomic_fetch_add(&hotplug_calls, 1);
}

static bool wait_hotplug_calls(int count)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < 2000; waited_ms += 10) {
		if (atomic_load(&hotplug_calls) >= count)
			return true;
		usleep(10000);
	}

	return false;
}

/*
 * Registering with a dongle already attached used to deadlock
 */
static void test_hotplug_device_present(void)
{
	int user;

	TEST(hotplug_device_present);
	atomic_store(&hotplug_calls, 0);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);

	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, &user), CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));
	ASSERT_TRUE(hotplug_connected);
	ASSERT_TRUE(hotplug_user == &user);
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL),
		  CARLINKIT_ERR_BUSY);

	carlinkit_hotplug_unregister();
	ASSERT_EQ(fake_usb_hotplug_count(), 0);

	carlinkit_exit();
	PASS();
}

/* No context is connected, so nothing but the library handles events */
static void test_hotplug_while_idle(void)
{
	TEST(hotplug_while_idle);
	atomic_store(&hotplug_calls, 0);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL), CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));

	fake_usb_hotplug_event(false);
	ASSERT_TRUE(wait_hotplug_calls(2));
	ASSERT_TRUE(!hotplug_connected);
	fake_usb_hotplug_event(true);
	ASSERT_TRUE(wait_hotplug_calls(3));
	ASSERT_TRUE(hotplug_connected);

	/* Also unregisters */
	carlinkit_exit();
	ASSERT_EQ(fake_usb_hotplug_count(), 0);
	PASS();
}

static void *connect_thread(void *arg)
{
	return carlinkit_connect(arg) == CARLINKIT_OK ? arg : NULL;
}

static bool wait_for_reset(void)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < 2000; waited_ms += 1) {
		if (fake_usb_in_reset())
			return true;
		usleep(1000);
	}

	return false;
}

/* Wait until the library has been handed this many events in all */
static bool wait_hotplug_dispatched(int count)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < 2000; waited_ms += 1) {
		if (fake_usb_hotplug_dispatched() >= count)
			return true;
		usleep(1000);
	}

	return false;
}

/* Report an event and wait until the library has been handed it */
static bool hotplug_event_handled(bool arrived)
{
	int before = fake_usb_hotplug_dispatched();
	int waited_ms;

	fake_usb_hotplug_event(arrived);
	for (waited_ms = 0; waited_ms < 2000; waited_ms += 1) {
		if (fake_usb_hotplug_dispatched() > before)
			return true;
		usleep(1000);
	}

	return false;
}

/*
 * The reset during connect is hidden, but an unplug right after it is not
 */
static void test_hotplug_during_connect(void)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	void *connected;
	bool in_reset, left, arrived;

	TEST(hotplug_during_connect);
	atomic_store(&hotplug_calls, 0);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL), CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));

	/* The device stays in its reset until both events have been handled */
	fake_usb_hold_reset(true);
	pthread_create(&thread, NULL, connect_thread, ctx);
	in_reset = wait_for_reset();
	left = in_reset && hotplug_event_handled(false);
	arrived = left && hotplug_event_handled(true);
	fake_usb_hold_reset(false);
	pthread_join(thread, &connected);
	ASSERT_TRUE(in_reset);
	ASSERT_TRUE(left);
	ASSERT_TRUE(arrived);
	ASSERT_NOT_NULL(connected);
	ASSERT_EQ(atomic_load(&hotplug_calls), 1);

	fake_usb_hotplug_event(false);
	ASSERT_TRUE(wait_hotplug_calls(2));
	ASSERT_TRUE(!hotplug_connected);

	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	PASS();
}

/*
 * A dongle that is unplugged during the reset does not return from it
 */
static void test_hotplug_unplug_during_reset(void)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	bool in_reset;

	TEST(hotplug_unplug_during_reset);
	atomic_store(&hotplug_calls, 0);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL), CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));

	fake_usb_hold_reset(true);
	pthread_create(&thread, NULL, connect_thread, ctx);
	in_reset = wait_for_reset();
	fake_usb_unplug();
	fake_usb_hold_reset(false);
	pthread_join(thread, NULL);
	ASSERT_TRUE(in_reset);
	ASSERT_TRUE(wait_hotplug_calls(2));
	ASSERT_TRUE(!hotplug_connected);

	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	PASS();
}

/*
 * A dongle that is present is reported, also when the callback is registered
 * while another thread is in the reset
 */
static void test_hotplug_register_during_reset(void)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	pthread_t thread;
	void *connected;
	bool in_reset;
	int ret, calls;

	TEST(hotplug_register_during_reset);
	atomic_store(&hotplug_calls, 0);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);

	fake_usb_hold_reset(true);
	pthread_create(&thread, NULL, connect_thread, ctx);
	in_reset = wait_for_reset();
	ret = carlinkit_hotplug_register(on_hotplug, NULL);
	usleep(20000);
	calls = atomic_load(&hotplug_calls);
	fake_usb_hold_reset(false);
	pthread_join(thread, &connected);
	ASSERT_TRUE(in_reset);
	ASSERT_EQ(ret, CARLINKIT_OK);
	ASSERT_EQ(calls, 0);
	ASSERT_NOT_NULL(connected);
	ASSERT_TRUE(wait_hotplug_calls(1));
	ASSERT_TRUE(hotplug_connected);

	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	PASS();
}

static void on_hotplug_unregister(bool connected, void *user)
{
	carlinkit_hotplug_unregister();
	atomic_fetch_add(&hotplug_calls, 1);
}

static void test_hotplug_unregister_in_callback(void)
{
	TEST(hotplug_unregister_in_callback);
	atomic_store(&hotplug_calls, 0);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);

	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug_unregister, NULL),
		  CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));
	ASSERT_EQ(fake_usb_hotplug_count(), 0);

	/* Nothing is left registered, so this must not report BUSY */
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL), CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(2));

	carlinkit_exit();
	ASSERT_EQ(fake_usb_hotplug_count(), 0);
	PASS();
}

static void on_hotplug_connect(bool connected, void *user)
{
	if (atomic_load(&hotplug_calls) == 0)
		hotplug_connect_ok = connect_thread(user) != NULL;
	hotplug_connected = connected;
	atomic_fetch_add(&hotplug_calls, 1);
}

/*
 * The watcher thread is busy connecting while the reset happens, and hears of
 * it afterwards
 */

static void test_hotplug_connect_in_callback(void)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	int handled;

	TEST(hotplug_connect_in_callback);
	atomic_store(&hotplug_calls, 0);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);

	handled = fake_usb_hotplug_dispatched();
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug_connect, ctx),
		  CARLINKIT_OK);
	ASSERT_TRUE(wait_hotplug_calls(1));
	ASSERT_TRUE(hotplug_connect_ok);
	ASSERT_EQ(carlinkit_get_state(ctx), CARLINKIT_STATE_CONNECTED);

	/* The next report is of this unplug, not of the reset */
	ASSERT_TRUE(wait_hotplug_dispatched(handled + 2));
	ASSERT_TRUE(hotplug_event_handled(false));
	ASSERT_TRUE(wait_hotplug_calls(2));
	ASSERT_EQ(atomic_load(&hotplug_calls), 2);
	ASSERT_TRUE(!hotplug_connected);

	carlinkit_hotplug_unregister();
	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	PASS();
}

static void *sender_thread(void *arg)
{
	struct carlinkit_ctx *ctx = arg;

	/* The pause keeps the senders from starving disconnect of write_lock,
	 * as pthread mutexes are not fair */
	while (atomic_load(&sending)) {
		carlinkit_send_touch(ctx, 1, 1, CARLINKIT_TOUCH_MOVE);
		usleep(SEND_PAUSE_US);
	}

	return NULL;
}

/*
 * Input functions are documented as thread-safe, including against disconnect
 */
static void test_send_during_disconnect(void)
{
	struct carlinkit_config config;
	pthread_t threads[SENDER_THREADS];
	struct carlinkit_ctx *ctx;
	int i, j;

	TEST(send_during_disconnect);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);

	for (i = 0; i < RACE_ITERATIONS; i++) {
		ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);

		atomic_store(&sending, true);
		for (j = 0; j < SENDER_THREADS; j++)
			ASSERT_EQ(pthread_create(&threads[j], NULL,
						 sender_thread, ctx),
				  0);
		usleep(20000);
		carlinkit_disconnect(ctx);
		atomic_store(&sending, false);
		for (j = 0; j < SENDER_THREADS; j++)
			pthread_join(threads[j], NULL);
	}

	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	ASSERT_EQ(fake_usb_handle_misuse(), 0);
	PASS();
}

int main(void)
{
	/* Keep finished results visible if a later test hangs */
	setvbuf(stdout, NULL, _IONBF, 0);
	carlinkit_set_log_level(CARLINKIT_LOG_NONE);

	RUN_SUITE("Context", test_empty_icon_not_owned);
	test_icon_copied();
	RUN_SUITE("Hotplug", test_hotplug_device_present);
	test_hotplug_while_idle();
	test_hotplug_during_connect();
	test_hotplug_unplug_during_reset();
	test_hotplug_register_during_reset();
	test_hotplug_unregister_in_callback();
	test_hotplug_connect_in_callback();
	RUN_SUITE("Connection", test_send_during_disconnect);
	RUN_SUITE("Framing", test_framing);
	RUN_SUITE("Session", test_session);
	RUN_SUITE("Replay", test_replay);

	TEST_SUMMARY();

	return test_fail > 0 ? 1 : 0;
}
