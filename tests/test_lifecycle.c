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

static atomic_bool sending;
static int hotplug_calls;
static bool hotplug_connected;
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
	hotplug_calls++;
	hotplug_connected = connected;
	hotplug_user = user;
}

static void on_hotplug_unregister(bool connected, void *user)
{
	hotplug_calls++;
	carlinkit_hotplug_unregister();
}

/*
 * Registering with a dongle already attached used to deadlock
 */
static void test_hotplug_device_present(void)
{
	int user;

	TEST(hotplug_device_present);
	hotplug_calls = 0;
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);

	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, &user), CARLINKIT_OK);
	ASSERT_EQ(hotplug_calls, 1);
	ASSERT_TRUE(hotplug_connected);
	ASSERT_TRUE(hotplug_user == &user);
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL),
		  CARLINKIT_ERR_BUSY);

	carlinkit_hotplug_unregister();
	ASSERT_EQ(fake_usb_hotplug_count(), 0);

	carlinkit_exit();
	PASS();
}

static void test_hotplug_unregister_in_callback(void)
{
	TEST(hotplug_unregister_in_callback);
	hotplug_calls = 0;
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);

	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug_unregister, NULL),
		  CARLINKIT_OK);
	ASSERT_EQ(hotplug_calls, 1);
	ASSERT_EQ(fake_usb_hotplug_count(), 0);

	/* Nothing is left registered, so this must not report BUSY */
	ASSERT_EQ(carlinkit_hotplug_register(on_hotplug, NULL), CARLINKIT_OK);

	carlinkit_exit();
	ASSERT_EQ(fake_usb_hotplug_count(), 0);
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
	test_hotplug_unregister_in_callback();
	RUN_SUITE("Connection", test_send_during_disconnect);
	RUN_SUITE("Framing", test_framing);
	RUN_SUITE("Session", test_session);

	TEST_SUMMARY();

	return test_fail > 0 ? 1 : 0;
}
