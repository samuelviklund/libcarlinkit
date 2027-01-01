/* SPDX-License-Identifier: MIT */

#include "test.h"
#include <carlinkit/carlinkit.h>
#include <stdlib.h>
#include <string.h>

static void test_msg_free_video(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_video);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_VIDEO;
	msg.video.nal_data = malloc(64);
	msg.video.nal_len = 64;
	msg.video.nal_type = 5;

	carlinkit_msg_free(&msg);
	ASSERT_EQ(msg.video.nal_data, NULL);
	PASS();
}

static void test_msg_free_audio(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_audio);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_AUDIO;
	msg.audio.pcm_data = malloc(128);
	msg.audio.pcm_len = 128;

	carlinkit_msg_free(&msg);
	ASSERT_EQ(msg.audio.pcm_data, NULL);
	PASS();
}

static void test_msg_free_media(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_media);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_MEDIA;
	msg.media.title = strdup("Song");
	msg.media.artist = strdup("Artist");
	msg.media.album = strdup("Album");

	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.media.title);
	PASS();
}

static void test_msg_free_dongle_info(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_dongle_info);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_DONGLE_INFO;
	msg.dongle_info.firmware_version = strdup("1.0");
	msg.dongle_info.bt_address = strdup("AA:BB:CC:DD:EE:FF");
	msg.dongle_info.bt_name = strdup("dongle");
	msg.dongle_info.wifi_name = strdup("wifi");
	msg.dongle_info.box_type = strdup("XX");
	msg.dongle_info.product_type = strdup("Test_Box");
	msg.dongle_info.hw_version = strdup("HW-1.0");
	msg.dongle_info.wifi_channel = 36;

	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.dongle_info.firmware_version);
	ASSERT_NULL(msg.dongle_info.hw_version);
	PASS();
}

static void test_msg_free_phone_info(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_phone_info);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_PHONE_INFO;
	msg.phone_info.link_type = strdup("CarPlay");
	msg.phone_info.model = strdup("Model-1");
	msg.phone_info.os_version = strdup("1.2.3");
	msg.phone_info.bt_address = strdup("AA:BB:CC:DD:EE:FF");
	msg.phone_info.bt_name = strdup("Phone");

	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.phone_info.link_type);
	PASS();
}

static void test_msg_free_paired_phones(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_paired_phones);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_PAIRED_PHONES;
	msg.paired_phones.phones = calloc(2, sizeof(*msg.paired_phones.phones));
	ASSERT_NOT_NULL(msg.paired_phones.phones);
	msg.paired_phones.count = 2;
	msg.paired_phones.phones[0].bt_address = strdup("AA:BB:CC:DD:EE:FF");
	msg.paired_phones.phones[0].name = strdup("Phone");
	msg.paired_phones.phones[0].type = strdup("CarPlay");
	msg.paired_phones.phones[1].bt_address = strdup("00:11:22:33:44:55");

	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.paired_phones.phones);

	/* An empty list */
	msg.type = CARLINKIT_MSG_PAIRED_PHONES;
	carlinkit_msg_free(&msg);
	PASS();
}

static void test_msg_free_album_cover(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_album_cover);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_ALBUM_COVER;
	msg.album_cover.data = malloc(256);
	msg.album_cover.size = 256;

	carlinkit_msg_free(&msg);
	ASSERT_EQ(msg.album_cover.data, NULL);
	PASS();
}

static void test_msg_free_no_alloc(void)
{
	struct carlinkit_msg msg;

	TEST(msg_free_no_alloc_type);
	memset(&msg, 0, sizeof(msg));
	msg.type = CARLINKIT_MSG_STATE;
	msg.state = CARLINKIT_STATE_CONNECTED;

	/* Should not crash */
	carlinkit_msg_free(&msg);
	PASS();
}

static void test_msg_free_null(void)
{
	TEST(msg_free_null);
	/* Should not crash */
	carlinkit_msg_free(NULL);
	PASS();
}

void test_msg(void)
{
	test_msg_free_video();
	test_msg_free_audio();
	test_msg_free_media();
	test_msg_free_dongle_info();
	test_msg_free_phone_info();
	test_msg_free_paired_phones();
	test_msg_free_album_cover();
	test_msg_free_no_alloc();
	test_msg_free_null();
}
