/* SPDX-License-Identifier: MIT */

#include "test.h"
#include <carlinkit/carlinkit.h>
#include <string.h>

static void test_strerror_ok(void)
{
	TEST(strerror_ok);
	ASSERT_STR_EQ(carlinkit_strerror(CARLINKIT_OK), "Success");
	PASS();
}

static void test_strerror_known_errors(void)
{
	TEST(strerror_known_errors);
	ASSERT_TRUE(strlen(carlinkit_strerror(CARLINKIT_ERR_NOMEM)) > 0);
	ASSERT_TRUE(strlen(carlinkit_strerror(CARLINKIT_ERR_TIMEOUT)) > 0);
	ASSERT_TRUE(strlen(carlinkit_strerror(CARLINKIT_ERR_USB)) > 0);
	ASSERT_TRUE(strlen(carlinkit_strerror(CARLINKIT_ERR_NOT_FOUND)) > 0);
	ASSERT_TRUE(strlen(carlinkit_strerror(CARLINKIT_ERR_USB_DISCONNECTED)) >
		    0);
	PASS();
}

static void test_strerror_unknown(void)
{
	TEST(strerror_unknown);
	ASSERT_STR_EQ(carlinkit_strerror(-9999), "Unknown error");
	PASS();
}

static void test_strerror_positive(void)
{
	TEST(strerror_positive);
	ASSERT_STR_EQ(carlinkit_strerror(1), "Success");
	PASS();
}

static void test_version(void)
{
	const char *ver;

	TEST(version_string);
	ver = carlinkit_version();
	ASSERT_NOT_NULL(ver);
	ASSERT_TRUE(strlen(ver) >= 5); /* at least "0.0.0" */
	PASS();
}

void test_errors(void)
{
	test_strerror_ok();
	test_strerror_known_errors();
	test_strerror_unknown();
	test_strerror_positive();
	test_version();
}
