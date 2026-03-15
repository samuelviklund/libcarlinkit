/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "protocol.h"
#include <string.h>

static void test_header_magic(void)
{
	struct carlinkit_header hdr;

	TEST(header_magic);
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	ASSERT_EQ(carlinkit_get_magic(&hdr), CARLINKIT_MAGIC);
	PASS();
}

static void test_header_magic_encrypted(void)
{
	struct carlinkit_header hdr;

	TEST(header_magic_encrypted);
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC_ENCRYPTED);
	ASSERT_EQ(carlinkit_get_magic(&hdr), CARLINKIT_MAGIC_ENCRYPTED);
	PASS();
}

static void test_header_length(void)
{
	struct carlinkit_header hdr;

	TEST(header_length);
	carlinkit_set_length(&hdr, 12345);
	ASSERT_EQ(carlinkit_get_length(&hdr), 12345);
	PASS();
}

static void test_header_length_zero(void)
{
	struct carlinkit_header hdr;

	TEST(header_length_zero);
	carlinkit_set_length(&hdr, 0);
	ASSERT_EQ(carlinkit_get_length(&hdr), 0);
	PASS();
}

static void test_header_type(void)
{
	struct carlinkit_header hdr;

	TEST(header_type);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_VIDEO);
	ASSERT_EQ(carlinkit_get_type(&hdr), CARLINKIT_WIRE_VIDEO);
	PASS();
}

static void test_header_type_check(void)
{
	struct carlinkit_header hdr;

	TEST(header_type_check);
	carlinkit_set_type(&hdr, 0x06);
	ASSERT_EQ(carlinkit_get_type_check(&hdr), 0x06 ^ 0xFFFFFFFF);
	PASS();
}

static void test_magic_valid(void)
{
	struct carlinkit_header hdr;

	TEST(magic_valid);
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	ASSERT_TRUE(carlinkit_magic_valid(&hdr));

	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC_ENCRYPTED);
	ASSERT_TRUE(carlinkit_magic_valid(&hdr));
	PASS();
}

static void test_magic_invalid(void)
{
	struct carlinkit_header hdr;

	TEST(magic_invalid);
	carlinkit_set_magic(&hdr, 0xDEADBEEF);
	ASSERT_TRUE(!carlinkit_magic_valid(&hdr));

	carlinkit_set_magic(&hdr, 0);
	ASSERT_TRUE(!carlinkit_magic_valid(&hdr));
	PASS();
}

static void test_header_roundtrip(void)
{
	struct carlinkit_header hdr;

	TEST(header_roundtrip);
	memset(&hdr, 0, sizeof(hdr));
	carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
	carlinkit_set_length(&hdr, 4096);
	carlinkit_set_type(&hdr, CARLINKIT_WIRE_AUDIO);

	ASSERT_EQ(carlinkit_get_magic(&hdr), CARLINKIT_MAGIC);
	ASSERT_EQ(carlinkit_get_length(&hdr), 4096);
	ASSERT_EQ(carlinkit_get_type(&hdr), CARLINKIT_WIRE_AUDIO);
	ASSERT_TRUE(carlinkit_magic_valid(&hdr));
	PASS();
}

static void test_header_size(void)
{
	TEST(header_size_16_bytes);
	ASSERT_EQ(sizeof(struct carlinkit_header), 16);
	PASS();
}

void test_protocol(void)
{
	test_header_magic();
	test_header_magic_encrypted();
	test_header_length();
	test_header_length_zero();
	test_header_type();
	test_header_type_check();
	test_magic_valid();
	test_magic_invalid();
	test_header_roundtrip();
	test_header_size();
}
