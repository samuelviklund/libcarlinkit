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
	msg.dongle_info.manufacturer = strdup("ACME");
	msg.dongle_info.bt_address = strdup("AA:BB:CC:DD:EE:FF");
	msg.dongle_info.bt_name = strdup("dongle");
	msg.dongle_info.wifi_name = strdup("wifi");

	carlinkit_msg_free(&msg);
	ASSERT_NULL(msg.dongle_info.firmware_version);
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
	test_msg_free_album_cover();
	test_msg_free_no_alloc();
	test_msg_free_null();
}
