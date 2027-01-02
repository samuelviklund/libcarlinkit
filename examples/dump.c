/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit dump example
 *
 * Dumps video and audio streams to files for analysis.
 * Video: raw H.264 NAL units (can be played with ffplay)
 * Audio: raw PCM (can be converted with sox/ffmpeg)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>

#include <carlinkit/carlinkit.h>

static volatile sig_atomic_t running = 1;

struct dump_context {
	FILE *video_fp;
	FILE *audio_fp;
	unsigned long video_bytes;
	unsigned long audio_bytes;
	unsigned long video_frames;
	unsigned long audio_packets;
	time_t start_time;
};

static void signal_handler(int sig)
{
	(void)sig;
	running = 0;
}

static void setup_signals(void)
{
	struct sigaction sa;
	sa.sa_handler = signal_handler;
	sa.sa_flags = 0; /* No SA_RESTART - allow interruption */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
}

/*
 * Video callback - write raw H.264 data to file
 */
static void on_video(struct carlinkit_ctx *ctx, const uint8_t *data, size_t len,
		     uint8_t nal_type, void *user)
{
	struct dump_context *dump = user;

	(void)ctx;
	(void)nal_type;

	if (dump->video_fp && len > 0) {
		fwrite(data, 1, len, dump->video_fp);
		dump->video_bytes += len;
	}

	dump->video_frames++;
}

/*
 * Audio callback - write PCM to file
 */
static void on_audio(struct carlinkit_ctx *ctx,
		     const struct carlinkit_audio_info *info,
		     const uint8_t *pcm_data, size_t pcm_len, void *user)
{
	struct dump_context *dump = user;

	(void)ctx;
	(void)info;

	if (dump->audio_fp) {
		fwrite(pcm_data, 1, pcm_len, dump->audio_fp);
		dump->audio_bytes += pcm_len;
	}

	dump->audio_packets++;
}

/*
 * State callback
 */
static void on_state(struct carlinkit_ctx *ctx, enum carlinkit_state state,
		     void *user)
{
	const char *state_names[] = { "Disconnected", "Connecting", "Connected",
				      "Streaming" };

	(void)ctx;
	(void)user;

	fprintf(stderr, "State: %s\n", state_names[state]);
}

/*
 * Phone callback
 */
static void on_phone(struct carlinkit_ctx *ctx, enum carlinkit_phone_type type,
		     void *user)
{
	static const char *const type_names[] = { "None", "CarPlay",
						  "Android Auto", "Other" };
	size_t count = sizeof(type_names) / sizeof(type_names[0]);

	(void)ctx;
	(void)user;

	fprintf(stderr, "Phone: %s\n",
		(size_t)type < count ? type_names[type] : "?");
}

/*
 * Disconnect callback
 */
static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	const char *reason_names[] = { "User", "USB Error", "Timeout",
				       "Protocol", "Unplugged" };

	(void)ctx;
	(void)user;

	fprintf(stderr, "Disconnected: %s\n", reason_names[reason]);
	running = 0;
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [options]\n", prog);
	printf("\n");
	printf("Options:\n");
	printf("  -v <file>    Video output file (default: video.h264)\n");
	printf("  -o <file>    Audio output file (default: audio.pcm)\n");
	printf("  -w <width>   Display width (default: 800)\n");
	printf("  -h <height>  Display height (default: 480)\n");
	printf("  -f <fps>     Frame rate (default: 30)\n");
	printf("  -t <secs>    Duration in seconds (default: unlimited)\n");
	printf("  -V           Disable video dump\n");
	printf("  -A           Disable audio dump\n");
	printf("  -d           Enable debug logging\n");
	printf("  -?           Show this help\n");
	printf("\n");
	printf("Output files can be played with:\n");
	printf("  Video: ffplay -f h264 video.h264\n");
	printf("  Audio: ffplay -f s16le -ar 48000 -ac 2 audio.pcm\n");
}

int main(int argc, char *argv[])
{
	struct carlinkit_config config;
	struct carlinkit_callbacks callbacks = { 0 };
	struct carlinkit_ctx *ctx;
	struct dump_context dump = { 0 };
	const char *video_file = "video.h264";
	const char *audio_file = "audio.pcm";
	int duration = 0;
	bool dump_video = true;
	bool dump_audio = true;
	bool debug = false;
	int ret;
	int opt;

	/* Initialize config with defaults */
	carlinkit_config_init(&config);

	/* Parse arguments */
	while ((opt = getopt(argc, argv, "v:o:w:h:f:t:VAd?")) != -1) {
		switch (opt) {
		case 'v':
			video_file = optarg;
			break;
		case 'o':
			audio_file = optarg;
			break;
		case 'w':
			config.display.width = atoi(optarg);
			break;
		case 'h':
			config.display.height = atoi(optarg);
			break;
		case 'f':
			config.display.fps = atoi(optarg);
			break;
		case 't':
			duration = atoi(optarg);
			break;
		case 'V':
			dump_video = false;
			break;
		case 'A':
			dump_audio = false;
			break;
		case 'd':
			debug = true;
			break;
		case '?':
		default:
			print_usage(argv[0]);
			return opt == '?' ? 0 : 1;
		}
	}

	/* Set up signal handler */
	setup_signals();

	/* Configure logging */
	if (debug)
		carlinkit_set_log_level(CARLINKIT_LOG_DEBUG);

	fprintf(stderr, "libcarlinkit dump example\n");
	fprintf(stderr, "Version: %s\n", carlinkit_version());
	fprintf(stderr, "\n");

	/* Open output files */
	if (dump_video) {
		dump.video_fp = fopen(video_file, "wb");
		if (!dump.video_fp) {
			fprintf(stderr, "Failed to open video file: %s\n",
				video_file);
			return 1;
		}
		fprintf(stderr, "Video output: %s\n", video_file);
	}

	if (dump_audio) {
		dump.audio_fp = fopen(audio_file, "wb");
		if (!dump.audio_fp) {
			fprintf(stderr, "Failed to open audio file: %s\n",
				audio_file);
			if (dump.video_fp)
				fclose(dump.video_fp);
			return 1;
		}
		fprintf(stderr, "Audio output: %s\n", audio_file);
	}

	/* Initialize library */
	ret = carlinkit_init();
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to initialize: %s\n",
			carlinkit_strerror(ret));
		goto cleanup_files;
	}

	/* Create context */
	ctx = carlinkit_ctx_new(&config);
	if (!ctx) {
		fprintf(stderr, "Failed to create context\n");
		carlinkit_exit();
		goto cleanup_files;
	}

	fprintf(stderr, "Connecting...\n");

	/* Connect */
	ret = carlinkit_connect(ctx);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to connect: %s\n",
			carlinkit_strerror(ret));
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		goto cleanup_files;
	}

	/* Set up callbacks */
	callbacks.on_video = dump_video ? on_video : NULL;
	callbacks.on_audio = dump_audio ? on_audio : NULL;
	callbacks.on_state = on_state;
	callbacks.on_phone = on_phone;
	callbacks.on_disconnect = on_disconnect;
	callbacks.user_data = &dump;

	/* Start streaming */
	ret = carlinkit_start(ctx, &callbacks);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to start: %s\n",
			carlinkit_strerror(ret));
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		goto cleanup_files;
	}

	fprintf(stderr, "Recording%s. Press Ctrl+C to stop.\n",
		duration > 0 ? "" : " (unlimited)");
	fprintf(stderr, "\n");

	dump.start_time = time(NULL);

	/* Main loop */
	while (running) {
		time_t now = time(NULL);
		time_t elapsed = now - dump.start_time;

		/* Check duration limit */
		if (duration > 0 && elapsed >= duration) {
			fprintf(stderr, "\nDuration limit reached.\n");
			break;
		}

		/* Print stats every second */
		fprintf(stderr,
			"\r[%3lds] Video: %lu frames, %lu KB | "
			"Audio: %lu packets, %lu KB",
			elapsed, dump.video_frames, dump.video_bytes / 1024,
			dump.audio_packets, dump.audio_bytes / 1024);
		fflush(stderr);

		/* Sleep in short intervals to respond quickly to Ctrl+C */
		for (int i = 0; i < 10 && running; i++)
			usleep(100000); /* 100ms */
	}

	fprintf(stderr, "\n\nStopping...\n");

	/* Cleanup */
	carlinkit_stop(ctx);
	carlinkit_disconnect(ctx);
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

cleanup_files:
	if (dump.video_fp)
		fclose(dump.video_fp);
	if (dump.audio_fp)
		fclose(dump.audio_fp);

	fprintf(stderr, "\nSummary:\n");
	fprintf(stderr, "  Video: %lu frames, %lu bytes\n", dump.video_frames,
		dump.video_bytes);
	fprintf(stderr, "  Audio: %lu packets, %lu bytes\n", dump.audio_packets,
		dump.audio_bytes);

	return 0;
}
