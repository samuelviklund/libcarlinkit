/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "protocol.h"
#include <string.h>
#include <endian.h>

/*
 * Touch normalization tests verify the math used by
 * carlinkit_send_touch / carlinkit_send_multitouch.
 * We replicate the normalization formula here since the
 * actual functions require a live USB connection.
 */

static uint32_t normalize(uint32_t coord, uint32_t display_dim)
{
	uint32_t norm = (coord * 10000) / display_dim;

	if (norm > 10000)
		norm = 10000;
	return norm;
}

static void test_touch_origin(void)
{
	TEST(touch_normalize_origin);
	ASSERT_EQ(normalize(0, 800), 0);
	ASSERT_EQ(normalize(0, 480), 0);
	PASS();
}

static void test_touch_center(void)
{
	TEST(touch_normalize_center);
	ASSERT_EQ(normalize(400, 800), 5000);
	ASSERT_EQ(normalize(240, 480), 5000);
	PASS();
}

static void test_touch_max(void)
{
	TEST(touch_normalize_max);
	/* At display boundary the value should be exactly 10000 */
	ASSERT_EQ(normalize(800, 800), 10000);
	ASSERT_EQ(normalize(480, 480), 10000);
	PASS();
}

static void test_touch_beyond_max(void)
{
	TEST(touch_normalize_beyond_max_clamped);
	/* Beyond display bounds should clamp to 10000 */
	ASSERT_EQ(normalize(900, 800), 10000);
	ASSERT_EQ(normalize(600, 480), 10000);
	PASS();
}

static void test_touch_multitouch_layout(void)
{
	TEST(multitouch_payload_layout);
	/* Verify packed struct sizes match wire format */
	ASSERT_EQ(sizeof(struct carlinkit_multitouch_header), 4);
	ASSERT_EQ(sizeof(struct carlinkit_multitouch_point), 16);
	PASS();
}

void test_touch(void)
{
	test_touch_origin();
	test_touch_center();
	test_touch_max();
	test_touch_beyond_max();
	test_touch_multitouch_layout();
}
