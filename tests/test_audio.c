/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "internal.h"

static void test_audio_channel_media(void)
{
	TEST(audio_channel_media);
	ASSERT_EQ(map_audio_channel(CARLINKIT_AUDIO_WIRE_MEDIA),
		  CARLINKIT_AUDIO_MEDIA);
	PASS();
}

static void test_audio_channel_nav(void)
{
	TEST(audio_channel_nav);
	ASSERT_EQ(map_audio_channel(CARLINKIT_AUDIO_WIRE_NAV),
		  CARLINKIT_AUDIO_NAVIGATION);
	PASS();
}

static void test_audio_channel_siri(void)
{
	TEST(audio_channel_siri);
	ASSERT_EQ(map_audio_channel(CARLINKIT_AUDIO_WIRE_SIRI),
		  CARLINKIT_AUDIO_SIRI);
	PASS();
}

static void test_audio_channel_phone(void)
{
	TEST(audio_channel_phone);
	ASSERT_EQ(map_audio_channel(CARLINKIT_AUDIO_WIRE_PHONE),
		  CARLINKIT_AUDIO_PHONE_CALL);
	PASS();
}

static void test_audio_channel_unknown(void)
{
	TEST(audio_channel_unknown_defaults_to_media);
	ASSERT_EQ(map_audio_channel(0xFF), CARLINKIT_AUDIO_MEDIA);
	ASSERT_EQ(map_audio_channel(0), CARLINKIT_AUDIO_MEDIA);
	PASS();
}

static void test_audio_cmd_valid_range(void)
{
	TEST(audio_cmd_valid_range);
	ASSERT_EQ(map_audio_command(1), CARLINKIT_AUDIO_OUTPUT_START);
	ASSERT_EQ(map_audio_command(7), CARLINKIT_AUDIO_NAVI_STOP);
	ASSERT_EQ(map_audio_command(13), CARLINKIT_AUDIO_ALERT_STOP);
	PASS();
}

static void test_audio_cmd_all_values(void)
{
	TEST(audio_cmd_all_values);
	ASSERT_EQ(map_audio_command(1), CARLINKIT_AUDIO_OUTPUT_START);
	ASSERT_EQ(map_audio_command(2), CARLINKIT_AUDIO_OUTPUT_STOP);
	ASSERT_EQ(map_audio_command(3), CARLINKIT_AUDIO_INPUT_CONFIG);
	ASSERT_EQ(map_audio_command(4), CARLINKIT_AUDIO_PHONECALL_START);
	ASSERT_EQ(map_audio_command(5), CARLINKIT_AUDIO_PHONECALL_STOP);
	ASSERT_EQ(map_audio_command(6), CARLINKIT_AUDIO_NAVI_START);
	ASSERT_EQ(map_audio_command(7), CARLINKIT_AUDIO_NAVI_STOP);
	ASSERT_EQ(map_audio_command(8), CARLINKIT_AUDIO_SIRI_START);
	ASSERT_EQ(map_audio_command(9), CARLINKIT_AUDIO_SIRI_STOP);
	ASSERT_EQ(map_audio_command(10), CARLINKIT_AUDIO_MEDIA_START);
	ASSERT_EQ(map_audio_command(11), CARLINKIT_AUDIO_MEDIA_STOP);
	ASSERT_EQ(map_audio_command(12), CARLINKIT_AUDIO_ALERT_START);
	ASSERT_EQ(map_audio_command(13), CARLINKIT_AUDIO_ALERT_STOP);
	PASS();
}

static void test_audio_cmd_invalid(void)
{
	TEST(audio_cmd_invalid);
	ASSERT_EQ(map_audio_command(0), -1);
	ASSERT_EQ(map_audio_command(14), -1);
	ASSERT_EQ(map_audio_command(255), -1);
	PASS();
}

void test_audio(void)
{
	test_audio_channel_media();
	test_audio_channel_nav();
	test_audio_channel_siri();
	test_audio_channel_phone();
	test_audio_channel_unknown();
	test_audio_cmd_valid_range();
	test_audio_cmd_all_values();
	test_audio_cmd_invalid();
}
