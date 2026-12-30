/* SPDX-License-Identifier: MIT */
/*
 * Replay a recorded session through the fake USB
 *
 * A recording, as carlinkit_record writes it, has what a dongle sent and what
 * the library sent to it.  The dongle's messages are read back in, and the
 * test checks what the application is told and that the library still sends
 * what it sent then.
 *
 * Recordings are not part of the repository.  The test replays every .rec
 * file in the directory that CARLINKIT_RECORDINGS names, and does nothing
 * without it.  A recording must be of a session in which a phone connected
 * during the first wait for one.
 */

#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "fake_usb.h"
#include "internal.h"
#include "test.h"

#define WAIT_MS 10000

struct message {
	bool to_dongle;
	uint32_t type;
	size_t len;
	size_t kept;	  /* bytes of the payload that the recording has */
	uint8_t *payload; /* len bytes: what was cut off is zero */
};

static struct message *messages;
static size_t message_count;

/* What the application was told */
static atomic_int phone_type;
static atomic_int video_frames;

static void on_phone(struct carlinkit_ctx *ctx, enum carlinkit_phone_type type,
		     void *user)
{
	atomic_store(&phone_type, (int)type);
}

static void on_video(struct carlinkit_ctx *ctx, const uint8_t *nal_data,
		     size_t nal_len, uint8_t nal_type, void *user)
{
	atomic_fetch_add(&video_frames, 1);
}

static const struct carlinkit_callbacks callbacks = {
	.on_phone = on_phone,
	.on_video = on_video,
};

static int hex_digit(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

static void free_messages(void)
{
	size_t i;

	for (i = 0; i < message_count; i++)
		free(messages[i].payload);
	free(messages);
	messages = NULL;
	message_count = 0;
}

/* Read a recording.  Returns false if it cannot be read or is malformed. */
static bool load_recording(const char *path)
{
	FILE *file = fopen(path, "r");
	struct message *msg;
	struct message *grown;
	struct message read;
	long long ms;
	char direction;
	int high, low;

	if (!file)
		return false;

	for (;;) {
		if (fscanf(file, "%lld %c %x %zu", &ms, &direction, &read.type,
			   &read.len) != 4)
			break;
		if (fgetc(file) != ' ')
			break;

		grown = realloc(messages,
				(message_count + 1) * sizeof(*messages));
		if (!grown)
			break;
		messages = grown;
		msg = &messages[message_count];
		*msg = read;
		msg->to_dongle = direction == '>';
		msg->payload = calloc(1, msg->len + 1);
		if (!msg->payload)
			break;
		message_count++;

		for (msg->kept = 0; msg->kept < msg->len; msg->kept++) {
			high = hex_digit(fgetc(file));
			if (high < 0)
				break;
			low = hex_digit(fgetc(file));
			if (low < 0)
				goto out;
			msg->payload[msg->kept] = (uint8_t)(high << 4 | low);
		}
		/* A full payload is still followed by the line break */
		if (msg->kept == msg->len && fgetc(file) != '\n')
			goto out;
	}
out:
	high = feof(file);
	fclose(file);

	return high && message_count > 0;
}

static size_t count_messages(bool to_dongle, uint32_t type)
{
	size_t count = 0;
	size_t i;

	for (i = 0; i < message_count; i++) {
		if (messages[i].to_dongle == to_dongle &&
		    messages[i].type == type)
			count++;
	}

	return count;
}

static uint32_t payload_u32(const struct message *msg, size_t at)
{
	uint32_t value = 0;

	if (at + sizeof(value) <= msg->kept)
		memcpy(&value, msg->payload + at, sizeof(value));

	return le32toh(value);
}

/* The configuration the recording was made with, from what was sent then */
static void recorded_config(struct carlinkit_config *config)
{
	size_t i;

	carlinkit_config_init(config);

	for (i = 0; i < message_count; i++) {
		const struct message *msg = &messages[i];

		if (!msg->to_dongle)
			continue;
		if (msg->type == CARLINKIT_WIRE_OPEN) {
			config->display.width = payload_u32(msg, 0);
			config->display.height = payload_u32(msg, 4);
			config->display.fps = payload_u32(msg, 8);
		}
		if (msg->type == CARLINKIT_WIRE_COMMAND &&
		    payload_u32(msg, 0) == CARLINKIT_CMD_WIFI_ENABLE)
			config->wireless = true;
	}
}

/* The phone the recording ends with */
static enum carlinkit_phone_type recorded_phone(void)
{
	enum carlinkit_phone_type type = CARLINKIT_PHONE_NONE;
	size_t i;

	for (i = 0; i < message_count; i++) {
		const struct message *msg = &messages[i];

		if (msg->to_dongle)
			continue;
		if (msg->type == CARLINKIT_WIRE_UNPLUGGED)
			type = CARLINKIT_PHONE_NONE;
		if (msg->type != CARLINKIT_WIRE_PLUGGED)
			continue;
		if (payload_u32(msg, 0) == CARLINKIT_PHONE_WIRE_CARPLAY)
			type = CARLINKIT_PHONE_CARPLAY;
		else if (payload_u32(msg, 0) == CARLINKIT_PHONE_WIRE_AA)
			type = CARLINKIT_PHONE_ANDROID_AUTO;
	}

	return type;
}

static void queue_from_dongle(void)
{
	struct carlinkit_header hdr;
	uint8_t *buf;
	size_t i;

	for (i = 0; i < message_count; i++) {
		struct message *msg = &messages[i];

		if (msg->to_dongle)
			continue;

		buf = malloc(sizeof(hdr) + msg->len);
		if (!buf)
			abort();
		carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
		carlinkit_set_type(&hdr, msg->type);
		carlinkit_set_length(&hdr, (uint32_t)msg->len);
		memcpy(buf, &hdr, sizeof(hdr));
		memcpy(buf + sizeof(hdr), msg->payload, msg->len);
		fake_usb_queue_read(buf, sizeof(hdr) + msg->len, 0);
		free(buf);
	}
}

/* The time in the settings differs from run to run: make its digits 0 */
static void blank_sync_time(uint8_t *payload, size_t len)
{
	static const char key[] = "\"syncTime\":";
	size_t at;

	for (at = 0; at + sizeof(key) - 1 <= len; at++) {
		if (memcmp(payload + at, key, sizeof(key) - 1) == 0)
			break;
	}
	for (at += sizeof(key) - 1; at < len; at++) {
		if (payload[at] < '0' || payload[at] > '9')
			break;
		payload[at] = '0';
	}
}

/*
 * Whether the library wrote the recorded messages, in the recorded order.
 * Heartbeats are left out on both sides: when they fall depends on the time.
 * Of a payload, the bytes that both the recording and the fake USB kept are
 * compared.
 */
static bool writes_match(void)
{
	uint8_t buf[256];
	uint8_t *payload = buf + sizeof(struct carlinkit_header);
	struct carlinkit_header hdr;
	size_t written = 0;
	size_t compared;
	size_t total;
	size_t i;

	for (i = 0; i < message_count; i++) {
		struct message *msg = &messages[i];

		if (!msg->to_dongle || msg->type == CARLINKIT_WIRE_HEARTBEAT)
			continue;

		do {
			total = fake_usb_write_at(written++, buf, sizeof(buf));
			if (total < sizeof(hdr)) {
				printf("(0x%02x was not written) ", msg->type);
				return false;
			}
			memcpy(&hdr, buf, sizeof(hdr));
		} while (carlinkit_get_type(&hdr) == CARLINKIT_WIRE_HEARTBEAT);

		if (carlinkit_get_type(&hdr) != msg->type ||
		    total != sizeof(hdr) + msg->len) {
			printf("(write %zu: type 0x%02x of %zu bytes, recorded 0x%02x of %zu) ",
			       written - 1, carlinkit_get_type(&hdr), total,
			       msg->type, sizeof(hdr) + msg->len);
			return false;
		}
		compared = MIN(msg->kept, sizeof(buf) - sizeof(hdr));
		if (msg->type == CARLINKIT_WIRE_BOX_SETTINGS) {
			blank_sync_time(payload, compared);
			blank_sync_time(msg->payload, compared);
		}
		if (memcmp(payload, msg->payload, compared) != 0) {
			printf("(write %zu: payload of 0x%02x differs) ",
			       written - 1, msg->type);
			return false;
		}
	}

	/* And nothing but heartbeats after them */
	while ((total = fake_usb_write_at(written++, buf, sizeof(buf))) > 0) {
		memcpy(&hdr, buf, sizeof(hdr));
		if (total < sizeof(hdr) ||
		    carlinkit_get_type(&hdr) != CARLINKIT_WIRE_HEARTBEAT) {
			printf("(write %zu: 0x%02x was not recorded) ",
			       written - 1, carlinkit_get_type(&hdr));
			return false;
		}
	}

	return true;
}

static bool wait_for(atomic_int *value, int wanted)
{
	int waited_ms;

	for (waited_ms = 0; waited_ms < WAIT_MS; waited_ms += 10) {
		if (atomic_load(value) == wanted)
			return true;
		usleep(10000);
	}

	return false;
}

static void replay(const char *path)
{
	struct carlinkit_config config;
	struct carlinkit_stats stats;
	struct carlinkit_ctx *ctx;

	ASSERT_TRUE(load_recording(path));

	atomic_store(&phone_type, -1);
	atomic_store(&video_frames, 0);

	recorded_config(&config);
	ASSERT_EQ(carlinkit_init(), CARLINKIT_OK);
	ctx = carlinkit_ctx_new(&config);
	ASSERT_NOT_NULL(ctx);
	ASSERT_EQ(carlinkit_connect(ctx), CARLINKIT_OK);

	queue_from_dongle();
	ASSERT_EQ(carlinkit_start(ctx, &callbacks), CARLINKIT_OK);
	ASSERT_TRUE(wait_for(&video_frames,
			     (int)count_messages(false, CARLINKIT_WIRE_VIDEO)));

	ASSERT_EQ(atomic_load(&phone_type), (int)recorded_phone());
	ASSERT_EQ(carlinkit_get_phone_type(ctx), recorded_phone());
	ASSERT_EQ(carlinkit_get_stats(ctx, &stats), CARLINKIT_OK);
	ASSERT_EQ(stats.protocol_errors, 0);
	ASSERT_EQ(stats.usb_read_errors, 0);

	/* A recording ends with the disconnect */
	carlinkit_disconnect(ctx);
	ASSERT_TRUE(writes_match());

	carlinkit_ctx_free(ctx);
	carlinkit_exit();
	PASS();
}

void test_replay(void)
{
	const char *dir_path = getenv("CARLINKIT_RECORDINGS");
	char path[1024];
	struct dirent *entry;
	size_t len;
	DIR *dir;

	if (!dir_path) {
		printf("  none: CARLINKIT_RECORDINGS names no directory\n");
		return;
	}

	dir = opendir(dir_path);
	if (!dir) {
		test_total++;
		printf("  %-50s ", dir_path);
		FAIL("cannot be opened");
		return;
	}

	while ((entry = readdir(dir)) != NULL) {
		len = strlen(entry->d_name);
		if (len < 4 || strcmp(entry->d_name + len - 4, ".rec") != 0)
			continue;

		test_total++;
		printf("  %-50s ", entry->d_name);
		snprintf(path, sizeof(path), "%s/%s", dir_path, entry->d_name);
		replay(path);
		free_messages();
	}

	closedir(dir);
}
