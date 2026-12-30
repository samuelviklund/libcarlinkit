/* SPDX-License-Identifier: MIT */
/*
 * Record the messages of a session
 *
 * Writes a line for each message that crosses USB:
 *
 *   <ms> <direction> <type> <length> <payload>
 *
 * with the time in ms since the first message, > for a message to the dongle
 * and < for one from it, the type in hex, the length of the payload and the
 * payload in hex.  Unless -a is given, video, audio and album covers are cut
 * down to their headers, so that a line has fewer bytes than its length says,
 * and what could name a phone is replaced by x: the names of the dongle, and
 * from the dongle every message of a type not known to be free of that.
 *
 * After the message from the dongle that led to it comes what the application
 * was told, as a line of the form
 *
 *   <ms> = <event>
 *
 * with the event as record_events.h writes it.
 *
 * Read a recording before sharing it: media information, such as the title of
 * a song, is kept as it is.
 */

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <carlinkit/carlinkit.h>

#include "record_events.h"

/* Message types that are written, at least in part, as they are */
#define TYPE_OPEN      0x01
#define TYPE_PLUGGED   0x02
#define TYPE_PHASE     0x03
#define TYPE_UNPLUGGED 0x04
#define TYPE_VIDEO     0x06
#define TYPE_AUDIO     0x07
#define TYPE_COMMAND   0x08
#define TYPE_BT_NAME   0x0D
#define TYPE_WIFI_NAME 0x0E
#define TYPE_BT_ENDED  0x25
#define TYPE_BT_LISTEN 0x26
#define TYPE_MEDIA     0x2A
#define TYPE_FIRMWARE  0xCC

#define VIDEO_HEADER_LEN 20
#define AUDIO_HEADER_LEN 12
/* An audio header with a command or a volume change after it */
#define AUDIO_EVENT_LEN 16
#define COMMAND_LEN	4
#define MEDIA_COVER	3

static volatile sig_atomic_t running = 1;

struct recorder {
	FILE *out;
	bool all;
	bool started;
	struct timespec start;
	int error; /* errno of the first write that failed, or 0 */
};

static void on_signal(int sig)
{
	(void)sig;
	running = 0;
}

/*
 * How much of a payload is written: *plain bytes as they are, and the rest up
 * to the returned length as x.  From the dongle, only the types known to hold
 * nothing about a phone are written as they are.
 */
static size_t kept_len(bool to_dongle, uint32_t type, const uint8_t *payload,
		       size_t len, size_t *plain)
{
	*plain = len;

	switch (type) {
	case TYPE_VIDEO:
		*plain = len < VIDEO_HEADER_LEN ? len : VIDEO_HEADER_LEN;
		return *plain;
	case TYPE_AUDIO:
		*plain = len <= AUDIO_EVENT_LEN ? len : AUDIO_HEADER_LEN;
		return *plain;
	case TYPE_MEDIA:
		if (len >= 4 && payload[0] == MEDIA_COVER)
			*plain = 4;
		return *plain;
	case TYPE_COMMAND:
		/* Some commands from the dongle have an address after them */
		*plain = len < COMMAND_LEN ? len : COMMAND_LEN;
		return len;
	case TYPE_BT_NAME:
	case TYPE_WIFI_NAME:
		*plain = 0;
		return len;
	case TYPE_OPEN:
	case TYPE_PLUGGED:
	case TYPE_PHASE:
	case TYPE_UNPLUGGED:
	case TYPE_BT_ENDED:
	case TYPE_BT_LISTEN:
	case TYPE_FIRMWARE:
		return len;
	default:
		if (!to_dongle)
			*plain = 0;
		return len;
	}
}

/*
 * Start a line with the time.  Messages and events come from several threads,
 * so the file is locked until end_line().  Returns false, with the file not
 * locked, once a write has failed.
 */
static bool begin_line(struct recorder *rec)
{
	struct timespec now;
	long long ms;

	flockfile(rec->out);
	if (rec->error) {
		funlockfile(rec->out);
		return false;
	}

	clock_gettime(CLOCK_MONOTONIC, &now);
	if (!rec->started) {
		rec->start = now;
		rec->started = true;
	}
	ms = (now.tv_sec - rec->start.tv_sec) * 1000LL +
	     (now.tv_nsec - rec->start.tv_nsec) / 1000000;
	fprintf(rec->out, "%lld ", ms);

	return true;
}

static void end_line(struct recorder *rec)
{
	fputc('\n', rec->out);

	/* Written out line by line, so that a full disk shows at once */
	if (fflush(rec->out) != 0 || ferror(rec->out)) {
		rec->error = errno ? errno : EIO;
		running = 0;
	}

	funlockfile(rec->out);
}

static void on_trace(struct carlinkit_ctx *ctx, bool to_dongle, uint32_t type,
		     const uint8_t *payload, size_t len, void *user)
{
	struct recorder *rec = user;
	size_t plain = len;
	size_t kept = len;
	size_t i;

	(void)ctx;

	if (!rec->all)
		kept = kept_len(to_dongle, type, payload, len, &plain);

	if (!begin_line(rec))
		return;

	fprintf(rec->out, "%c %02x %zu", to_dongle ? '>' : '<', type, len);
	if (kept > 0)
		fputc(' ', rec->out);
	for (i = 0; i < kept; i++) {
		/* The line breaks of the list of phones stay */
		uint8_t byte =
			i >= plain && payload[i] != '\n' ? 'x' : payload[i];

		fprintf(rec->out, "%02x", byte);
	}

	end_line(rec);
}

/* What the application is told, after the message that it came from */
static void on_event(struct event_log *log, const char *text)
{
	struct recorder *rec = log->user;

	if (strncmp(text, "phone ", 6) == 0)
		printf("Phone %s\n",
		       strcmp(text, "phone 0") == 0 ? "gone" : "connected");

	if (!begin_line(rec))
		return;
	fprintf(rec->out, "= %s", text);
	end_line(rec);
}

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	(void)ctx;
	(void)reason;
	(void)user;

	printf("Connection lost\n");
	running = 0;
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [options] <file>\n", prog);
	printf("\n");
	printf("Options:\n");
	printf("  -w <width>   Display width (default: 800)\n");
	printf("  -h <height>  Display height (default: 480)\n");
	printf("  -W           Enable wireless CarPlay and Android Auto\n");
	printf("  -a           Write every payload in full and as it is\n");
	printf("  -?           Show this help\n");
}

int main(int argc, char *argv[])
{
	struct carlinkit_callbacks callbacks = { 0 };
	struct carlinkit_config config;
	struct recorder rec = { 0 };
	struct event_log events = { .line = on_event, .user = &rec };
	struct sigaction sa = { 0 };
	struct carlinkit_ctx *ctx;
	int status = 1;
	int opt;
	int ret;

	setvbuf(stdout, NULL, _IOLBF, 0);

	carlinkit_config_init(&config);

	while ((opt = getopt(argc, argv, "w:h:Wa?")) != -1) {
		switch (opt) {
		case 'w':
			config.display.width = atoi(optarg);
			break;
		case 'h':
			config.display.height = atoi(optarg);
			break;
		case 'W':
			config.wireless = true;
			break;
		case 'a':
			rec.all = true;
			break;
		case '?':
		default:
			print_usage(argv[0]);
			return opt == '?' ? 0 : 1;
		}
	}

	if (optind + 1 != argc) {
		print_usage(argv[0]);
		return 1;
	}

	rec.out = fopen(argv[optind], "w");
	if (!rec.out) {
		perror(argv[optind]);
		return 1;
	}

	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	ret = carlinkit_init();
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to initialize: %s\n",
			carlinkit_strerror(ret));
		fclose(rec.out);
		return 1;
	}

	ctx = carlinkit_ctx_new(&config);
	if (!ctx) {
		fprintf(stderr, "Failed to create context\n");
		goto out;
	}
	carlinkit_set_trace_callback(ctx, on_trace, &rec);

	printf("Connecting to dongle...\n");
	ret = carlinkit_connect(ctx);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to connect: %s\n",
			carlinkit_strerror(ret));
		goto out;
	}

	event_callbacks(&callbacks, &events);
	callbacks.on_disconnect = on_disconnect;

	ret = carlinkit_start(ctx, &callbacks);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to start: %s\n",
			carlinkit_strerror(ret));
		goto out;
	}

	printf("Recording to %s. Press Ctrl+C to stop.\n", argv[optind]);
	while (running)
		usleep(100000);

	status = 0;
out:
	/* Freeing the context ends the session, and with it the trace */
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

	if (fclose(rec.out) != 0 && !rec.error)
		rec.error = errno;
	if (rec.error) {
		fprintf(stderr, "Recording to %s failed: %s\n", argv[optind],
			strerror(rec.error));
		status = 1;
	}

	return status;
}
