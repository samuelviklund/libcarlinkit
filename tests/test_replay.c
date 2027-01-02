/* SPDX-License-Identifier: MIT */
/*
 * Replay a recorded session through the fake USB
 *
 * A recording, as carlinkit_record writes it, has what a dongle sent and what
 * the library sent to it, and may have what the application was told.  The
 * dongle's messages are read back in, and the test checks that the
 * application is told the same things in the same order and that the library
 * still sends what it sent then.
 *
 * The recordings directory beside this file has a made-up session.  Real
 * recordings are not part of the repository: the test also replays every
 * .rec file in the directory that CARLINKIT_RECORDINGS names.  A recording
 * must be of a session in which a phone connected during the first wait for
 * one.  A line that starts with # is a comment.
 */

#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include "fake_usb.h"
#include "internal.h"
#include "record_events.h"
#include "test.h"

#define WAIT_MS 10000

/* Messages before the last one of a session with a long ending */
#define LONG_ENDING 16000

enum line_kind {
	TO_DONGLE,
	FROM_DONGLE,
	EVENT,
};

/* A line of a recording: a message, or what the application was told */
struct message {
	enum line_kind kind;
	uint32_t type;
	size_t len;
	size_t kept;	  /* bytes of the payload that the recording has */
	uint8_t *payload; /* len bytes: what was cut off is zero */
	char *event;
};

/* A list of events, as record_events.h writes them */
struct events {
	char **lines;
	size_t count;
};

/* What a recording holds: the messages to the dongle, what the application
 * was told, and of the messages from the dongle the number with video and the
 * phone it ends with */
static struct message *sent;
static size_t sent_count;
static struct events recorded;
static int recorded_incoming;
static int recorded_videos;
static enum carlinkit_phone_type recorded_phone;

/* The thread that hands the dongle's messages to the fake USB */
static atomic_bool feed_stop;
static atomic_bool feed_failed;

/* What the application was told in the replay.  The list is the reader
 * thread's until the connection is closed. */
static struct events told;
static atomic_int told_count;
static atomic_int phone_type;
static atomic_int video_frames;

/* The messages from the dongle that the reader has taken */
static atomic_int read_count;

static void add_event(struct events *events, char *line)
{
	char **grown =
		realloc(events->lines, (events->count + 1) * sizeof(*grown));

	if (!grown || !line)
		abort();
	events->lines = grown;
	events->lines[events->count++] = line;
}

static void free_events(struct events *events)
{
	size_t i;

	for (i = 0; i < events->count; i++)
		free(events->lines[i]);
	free(events->lines);
	events->lines = NULL;
	events->count = 0;
}

static void on_event(struct event_log *log, const char *text)
{
	int type;

	add_event(&told, strdup(text));
	if (strncmp(text, "video ", 6) == 0)
		atomic_fetch_add(&video_frames, 1);
	if (sscanf(text, "phone %d", &type) == 1)
		atomic_store(&phone_type, type);
	atomic_fetch_add(&told_count, 1);
}

static struct event_log event_log = { .line = on_event };

static void on_trace(struct carlinkit_ctx *ctx, bool to_dongle, uint32_t type,
		     const uint8_t *payload, size_t len, void *user)
{
	(void)ctx;
	(void)type;
	(void)payload;
	(void)len;
	(void)user;

	if (!to_dongle)
		atomic_fetch_add(&read_count, 1);
}

static int hex_digit(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

static void free_sent(void)
{
	size_t i;

	for (i = 0; i < sent_count; i++)
		free(sent[i].payload);
	free(sent);
	sent = NULL;
	sent_count = 0;
	free_events(&recorded);
}

/*
 * Read the next line of a recording.  Returns 1 with the line, whose payload
 * or event the caller frees, 0 at the end and -1 if the line is malformed.
 */
static int read_message(FILE *file, struct message *msg)
{
	long long ms;
	char direction;
	int high, low;
	int c;

	/* Skip empty lines and comments */
	for (;;) {
		c = fgetc(file);
		if (c == '#') {
			while (c != '\n' && c != EOF)
				c = fgetc(file);
		}
		if (c == EOF)
			return 0;
		if (c != '\n')
			break;
	}
	ungetc(c, file);

	memset(msg, 0, sizeof(*msg));
	if (fscanf(file, "%lld %c", &ms, &direction) != 2)
		return -1;

	if (direction == '=') {
		char text[256];
		size_t len;

		if (fgetc(file) != ' ' || !fgets(text, sizeof(text), file))
			return -1;
		len = strlen(text);
		if (len > 0 && text[len - 1] == '\n')
			text[--len] = '\0';
		msg->kind = EVENT;
		msg->event = strdup(text);
		return msg->event ? 1 : -1;
	}

	if ((direction != '<' && direction != '>') ||
	    fscanf(file, "%x %zu", &msg->type, &msg->len) != 2)
		return -1;

	msg->kind = direction == '>' ? TO_DONGLE : FROM_DONGLE;
	msg->payload = calloc(1, msg->len + 1);
	if (!msg->payload)
		return -1;

	c = fgetc(file);
	if (c == ' ') {
		for (;;) {
			c = fgetc(file);
			high = hex_digit(c);
			if (high < 0)
				break;
			low = hex_digit(fgetc(file));
			if (low < 0 || msg->kept == msg->len)
				goto malformed;
			msg->payload[msg->kept++] = (uint8_t)(high << 4 | low);
		}
	}
	if (c == '\n' || c == EOF)
		return 1;

malformed:
	free(msg->payload);
	return -1;
}

static uint32_t payload_u32(const struct message *msg, size_t at)
{
	uint32_t value = 0;

	if (at + sizeof(value) <= msg->kept)
		memcpy(&value, msg->payload + at, sizeof(value));

	return le32toh(value);
}

/*
 * Go through a recording once for what the checks need.  Returns false if it
 * cannot be read or is malformed.
 */
static bool scan_recording(const char *path)
{
	FILE *file = fopen(path, "r");
	struct message *grown;
	struct message msg;
	int ret;

	recorded_incoming = 0;
	recorded_videos = 0;
	recorded_phone = CARLINKIT_PHONE_NONE;

	if (!file)
		return false;

	while ((ret = read_message(file, &msg)) == 1) {
		if (msg.kind == EVENT) {
			add_event(&recorded, msg.event);
			continue;
		}
		if (msg.kind == TO_DONGLE) {
			grown = realloc(sent, (sent_count + 1) * sizeof(*sent));
			if (!grown) {
				free(msg.payload);
				ret = -1;
				break;
			}
			sent = grown;
			sent[sent_count++] = msg;
			continue;
		}

		recorded_incoming++;
		if (msg.type == CARLINKIT_WIRE_VIDEO)
			recorded_videos++;
		if (msg.type == CARLINKIT_WIRE_UNPLUGGED)
			recorded_phone = CARLINKIT_PHONE_NONE;
		if (msg.type == CARLINKIT_WIRE_PLUGGED) {
			if (payload_u32(&msg, 0) ==
			    CARLINKIT_PHONE_WIRE_CARPLAY)
				recorded_phone = CARLINKIT_PHONE_CARPLAY;
			else if (payload_u32(&msg, 0) ==
				 CARLINKIT_PHONE_WIRE_AA)
				recorded_phone = CARLINKIT_PHONE_ANDROID_AUTO;
			else
				recorded_phone = CARLINKIT_PHONE_OTHER;
		}
		free(msg.payload);
	}
	fclose(file);

	return ret == 0 && sent_count > 0;
}

/* The configuration the recording was made with, from what was sent then */
static void recorded_config(struct carlinkit_config *config)
{
	size_t i;

	carlinkit_config_init(config);

	for (i = 0; i < sent_count; i++) {
		const struct message *msg = &sent[i];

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

/*
 * Hand the dongle's messages to the fake USB, as fast as they are read.  The
 * recording is read as it goes, so its length does not matter.
 */
static void *feed_thread(void *arg)
{
	FILE *file = fopen(arg, "r");
	struct carlinkit_header hdr;
	struct message msg;
	uint8_t *buf;
	int ret = -1;

	while (file && !atomic_load(&feed_stop) &&
	       (ret = read_message(file, &msg)) == 1) {
		if (msg.kind != FROM_DONGLE) {
			free(msg.payload);
			free(msg.event);
			continue;
		}

		buf = malloc(sizeof(hdr) + msg.len);
		if (!buf)
			abort();
		carlinkit_set_magic(&hdr, CARLINKIT_MAGIC);
		carlinkit_set_type(&hdr, msg.type);
		carlinkit_set_length(&hdr, (uint32_t)msg.len);
		memcpy(buf, &hdr, sizeof(hdr));
		memcpy(buf + sizeof(hdr), msg.payload, msg.len);
		free(msg.payload);

		while (!fake_usb_try_queue_read(buf, sizeof(hdr) + msg.len,
						0) &&
		       !atomic_load(&feed_stop))
			usleep(1000);
		free(buf);
	}
	if (file)
		fclose(file);
	if (ret < 0)
		atomic_store(&feed_failed, true);

	return NULL;
}

/* Where the digits of the time in the settings begin, or len without one */
static size_t sync_time_at(const uint8_t *payload, size_t len)
{
	static const char key[] = "\"syncTime\":";
	size_t key_len = sizeof(key) - 1;
	size_t at;

	for (at = 0; at + key_len <= len; at++) {
		if (memcmp(payload + at, key, key_len) == 0)
			return at + key_len;
	}

	return len;
}

/*
 * Whether two settings are the same.  The time in them differs from run to
 * run, so its digits are left out of the comparison.
 */
static bool same_settings(const uint8_t *a, const uint8_t *b, size_t len)
{
	size_t start = sync_time_at(a, len);
	size_t end = start;

	if (sync_time_at(b, len) != start)
		return false;
	while (end < len && a[end] >= '0' && a[end] <= '9' && b[end] >= '0' &&
	       b[end] <= '9')
		end++;

	return memcmp(a, b, start) == 0 &&
	       memcmp(a + end, b + end, len - end) == 0;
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

	for (i = 0; i < sent_count; i++) {
		struct message *msg = &sent[i];

		if (msg->type == CARLINKIT_WIRE_HEARTBEAT)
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
		if (msg->type == CARLINKIT_WIRE_BOX_SETTINGS ?
			    !same_settings(payload, msg->payload, compared) :
			    memcmp(payload, msg->payload, compared) != 0) {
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
		if (atomic_load(value) >= wanted)
			return true;
		usleep(10000);
	}

	return false;
}

/*
 * Whether the application was told what the recording says it was told then,
 * in the same order.  A recording without events passes.
 */
static bool events_match(void)
{
	size_t i;

	if (recorded.count == 0)
		return true;

	for (i = 0; i < recorded.count && i < told.count; i++) {
		if (strcmp(recorded.lines[i], told.lines[i]) != 0) {
			printf("(event %zu: \"%s\", recorded \"%s\") ", i,
			       told.lines[i], recorded.lines[i]);
			return false;
		}
	}
	if (recorded.count != told.count) {
		printf("(%zu events, recorded %zu) ", told.count,
		       recorded.count);
		return false;
	}

	return true;
}

/*
 * Replay a recording.  Returns NULL if the library did what it did then, or
 * what was different.
 */
static const char *replay_session(char *path)
{
	struct carlinkit_callbacks callbacks = { 0 };
	struct carlinkit_config config;
	struct carlinkit_stats stats = { 0 };
	enum carlinkit_phone_type phone;
	struct carlinkit_ctx *ctx;
	pthread_t feeder;
	bool complete;
	bool matched;
	bool same_events;
	int started;

	free_sent();
	free_events(&told);
	if (!scan_recording(path))
		return "the recording cannot be read";

	atomic_store(&told_count, 0);
	atomic_store(&phone_type, -1);
	atomic_store(&video_frames, 0);
	atomic_store(&read_count, 0);
	atomic_store(&feed_stop, false);
	atomic_store(&feed_failed, false);

	recorded_config(&config);
	if (carlinkit_init() != CARLINKIT_OK)
		return "the library cannot be set up";
	ctx = carlinkit_ctx_new(&config);
	if (!ctx ||
	    carlinkit_set_trace_callback(ctx, on_trace, NULL) != CARLINKIT_OK ||
	    carlinkit_connect(ctx) != CARLINKIT_OK) {
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return "the dongle cannot be connected to";
	}

	/* Everything up to the join runs whatever happens, so that the
	 * thread never outlives the test.  The whole recording is waited
	 * for: a message near its end may be one that tells the application
	 * something it was not told then. */
	event_callbacks(&callbacks, &event_log);
	pthread_create(&feeder, NULL, feed_thread, path);
	started = carlinkit_start(ctx, &callbacks);
	complete = started == CARLINKIT_OK &&
		   wait_for(&read_count, recorded_incoming) &&
		   wait_for(&video_frames, recorded_videos) &&
		   (recorded.count == 0 ||
		    wait_for(&told_count, (int)recorded.count));
	phone = carlinkit_get_phone_type(ctx);
	atomic_store(&feed_stop, true);
	pthread_join(feeder, NULL);

	/* A recording ends with the disconnect, which waits for the reader
	 * to be done with the last message */
	carlinkit_disconnect(ctx);
	carlinkit_get_stats(ctx, &stats);
	matched = writes_match();
	same_events = events_match();
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

	if (started != CARLINKIT_OK)
		return "the session did not start";
	if (atomic_load(&feed_failed))
		return "the recording cannot be read";
	if (!complete) {
		printf("(%d of %d messages read, %d of %zu events) ",
		       atomic_load(&read_count), recorded_incoming,
		       atomic_load(&told_count), recorded.count);
		return "the replay did not reach the end";
	}
	if (atomic_load(&phone_type) != (int)recorded_phone ||
	    phone != recorded_phone)
		return "another phone";
	if (stats.protocol_errors != 0 || stats.usb_read_errors != 0)
		return "errors were counted";
	if (!same_events)
		return "the application was told something else";
	if (!matched)
		return "the library sent something else";

	return NULL;
}

static void replay(char *path)
{
	const char *different = replay_session(path);

	if (different) {
		FAIL("%s", different);
		return;
	}
	PASS();
}

static void replay_directory(const char *dir_path)
{
	char path[1024];
	struct dirent *entry;
	size_t len;
	DIR *dir;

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
	}

	closedir(dir);
}

/*
 * Write a copy of the made-up session in which the dongle, before the
 * disconnect that ends it, sends many messages that the application is told
 * nothing about and then a command.  Returns false if that cannot be done.
 */
static bool write_long_ending(const char *path, bool with_event)
{
	FILE *in = fopen(RECORDINGS_DIR "/wired_start.rec", "r");
	FILE *out = fopen(path, "w");
	char *line = NULL;
	char *last = NULL;
	size_t size = 0;
	bool done = false;
	int i;

	if (!in || !out)
		goto out;

	while (getline(&line, &size, in) > 0) {
		if (last)
			fputs(last, out);
		free(last);
		last = strdup(line);
		if (!last)
			goto out;
	}
	if (!last)
		goto out;

	/* 0x26 is a message the library does nothing with */
	for (i = 0; i < LONG_ENDING; i++)
		fputs("0 < 26 0\n", out);
	fprintf(out, "0 < %x 4 %02x000000\n", CARLINKIT_WIRE_COMMAND,
		CARLINKIT_CMD_MIC);
	if (with_event)
		fprintf(out, "0 = command %d\n", CARLINKIT_CMD_MIC);
	fputs(last, out);
	done = !ferror(out);
out:
	free(line);
	free(last);
	if (in)
		fclose(in);
	if (out && fclose(out) != 0)
		done = false;

	return done;
}

/* A replay that stops when it has seen what it expects would pass both */
static void test_long_ending(bool with_event)
{
	char path[] = "/tmp/carlinkit_replay_XXXXXX";
	const char *different;
	int fd = mkstemp(path);

	ASSERT_TRUE(fd >= 0);
	close(fd);
	if (!write_long_ending(path, with_event)) {
		unlink(path);
		FAIL("%s cannot be written", path);
		return;
	}

	different = replay_session(path);
	unlink(path);
	if (with_event) {
		ASSERT_NULL(different);
	} else {
		ASSERT_NOT_NULL(different);
		ASSERT_STR_EQ(different,
			      "the application was told something else");
	}
	PASS();
}

void test_replay(void)
{
	const char *dir_path = getenv("CARLINKIT_RECORDINGS");

	replay_directory(RECORDINGS_DIR);
	if (dir_path)
		replay_directory(dir_path);

	TEST(unrecorded_command_at_end_fails);
	test_long_ending(false);
	TEST(recorded_command_at_end_passes);
	test_long_ending(true);

	free_sent();
	free_events(&told);
}
