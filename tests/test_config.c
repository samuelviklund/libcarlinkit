/* SPDX-License-Identifier: MIT */

#include "test.h"
#include <carlinkit/carlinkit.h>

static void test_config_defaults(void)
{
	struct carlinkit_config config;

	TEST(config_defaults);
	carlinkit_config_init(&config);

	ASSERT_EQ(config.display.width, 800);
	ASSERT_EQ(config.display.height, 480);
	ASSERT_EQ(config.display.fps, 30);
	ASSERT_EQ(config.timeouts.usb_read_ms, 100);
	ASSERT_EQ(config.timeouts.usb_write_ms, 1000);
	ASSERT_EQ(config.timeouts.connect_ms, 10000);
	ASSERT_EQ(config.timeouts.heartbeat_ms, 2000);
	ASSERT_EQ(config.timeouts.phone_ready_ms, 8000);
	ASSERT_EQ(config.screen_dpi, 200);
	ASSERT_EQ(config.night_mode, false);
	ASSERT_EQ(config.left_hand_drive, true);
	ASSERT_EQ(config.wireless, false);
	ASSERT_EQ(config.phone_retries, 5);
	ASSERT_NULL(config.box_name);
	PASS();
}

static void test_config_validate_ok(void)
{
	struct carlinkit_config config;

	TEST(config_validate_ok);
	carlinkit_config_init(&config);
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_OK);
	PASS();
}

static void test_config_validate_null(void)
{
	TEST(config_validate_null);
	ASSERT_EQ(carlinkit_config_validate(NULL), CARLINKIT_ERR_INVALID_PARAM);
	PASS();
}

static void test_config_width_too_small(void)
{
	struct carlinkit_config config;

	TEST(config_width_too_small);
	carlinkit_config_init(&config);
	config.display.width = 100;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_width_too_large(void)
{
	struct carlinkit_config config;

	TEST(config_width_too_large);
	carlinkit_config_init(&config);
	config.display.width = 3841;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_height_too_small(void)
{
	struct carlinkit_config config;

	TEST(config_height_too_small);
	carlinkit_config_init(&config);
	config.display.height = 100;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_height_too_large(void)
{
	struct carlinkit_config config;

	TEST(config_height_too_large);
	carlinkit_config_init(&config);
	config.display.height = 2161;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_fps_too_small(void)
{
	struct carlinkit_config config;

	TEST(config_fps_too_small);
	carlinkit_config_init(&config);
	config.display.fps = 0;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_fps_too_large(void)
{
	struct carlinkit_config config;

	TEST(config_fps_too_large);
	carlinkit_config_init(&config);
	config.display.fps = 120;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

static void test_config_boundary_values(void)
{
	struct carlinkit_config config;

	TEST(config_boundary_values);
	carlinkit_config_init(&config);

	/* Min boundaries */
	config.display.width = 320;
	config.display.height = 240;
	config.display.fps = 1;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_OK);

	/* Max boundaries */
	config.display.width = 3840;
	config.display.height = 2160;
	config.display.fps = 60;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_OK);
	PASS();
}

static void test_config_name_length(void)
{
	struct carlinkit_config config;
	char name[202];

	TEST(config_name_length);
	carlinkit_config_init(&config);
	memset(name, 'x', sizeof(name));
	name[201] = '\0';

	config.box_name = name;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	config.box_name = NULL;
	config.oem_icon.label = name;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);

	name[200] = '\0';
	config.box_name = name;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_OK);
	PASS();
}

static void test_config_phone_retries(void)
{
	struct carlinkit_config config;

	TEST(config_phone_retries);
	carlinkit_config_init(&config);
	config.phone_retries = 0;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_OK);
	config.phone_retries = -1;
	ASSERT_EQ(carlinkit_config_validate(&config), CARLINKIT_ERR_CONFIG);
	PASS();
}

void test_config(void)
{
	test_config_defaults();
	test_config_validate_ok();
	test_config_validate_null();
	test_config_width_too_small();
	test_config_width_too_large();
	test_config_height_too_small();
	test_config_height_too_large();
	test_config_fps_too_small();
	test_config_fps_too_large();
	test_config_boundary_values();
	test_config_name_length();
	test_config_phone_retries();
}
