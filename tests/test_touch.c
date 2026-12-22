/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "internal.h"

static void test_touch_origin(void)
{
	TEST(touch_normalize_origin);
	ASSERT_EQ(normalize_coord(0, 800), 0);
	ASSERT_EQ(normalize_coord(0, 480), 0);
	PASS();
}

static void test_touch_center(void)
{
	TEST(touch_normalize_center);
	ASSERT_EQ(normalize_coord(400, 800), 5000);
	ASSERT_EQ(normalize_coord(240, 480), 5000);
	PASS();
}

static void test_touch_max(void)
{
	TEST(touch_normalize_max);
	/* At display boundary the value should be exactly 10000 */
	ASSERT_EQ(normalize_coord(800, 800), 10000);
	ASSERT_EQ(normalize_coord(480, 480), 10000);
	PASS();
}

static void test_touch_beyond_max(void)
{
	TEST(touch_normalize_beyond_max_clamped);
	/* Beyond display bounds should clamp to 10000 */
	ASSERT_EQ(normalize_coord(900, 800), 10000);
	ASSERT_EQ(normalize_coord(600, 480), 10000);
	PASS();
}

static void test_touch_no_overflow(void)
{
	TEST(touch_normalize_no_overflow);
	/* 429497 * 10000 does not fit in 32 bits */
	ASSERT_EQ(normalize_coord(429497, 800), 10000);
	ASSERT_EQ(normalize_coord(UINT32_MAX, 800), 10000);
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
	test_touch_no_overflow();
	test_touch_multitouch_layout();
}
