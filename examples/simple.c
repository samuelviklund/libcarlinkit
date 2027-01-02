/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit simple example
 *
 * Demonstrates basic usage: connect to dongle, receive video/audio,
 * send touch events.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

#include <carlinkit/carlinkit.h>

static volatile sig_atomic_t running = 1;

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
 * Video callback - called for each H.264 NAL unit
 */
static void on_video(struct carlinkit_ctx *ctx, const uint8_t *nal_data,
		     size_t nal_len, uint8_t nal_type, void *user)
{
	static unsigned long frame_count = 0;

	(void)ctx;
	(void)nal_data;
	(void)user;

	frame_count++;

	/* Print stats periodically */
	if (frame_count % 100 == 0) {
		printf("Video: %lu NAL units received (last type=%u, len=%zu)\n",
		       frame_count, nal_type, nal_len);
	}
}

/*
 * Audio callback - called for each audio packet
 */
static void on_audio(struct carlinkit_ctx *ctx,
		     const struct carlinkit_audio_info *info,
		     const uint8_t *pcm_data, size_t pcm_len, void *user)
{
	static unsigned long packet_count = 0;

	(void)ctx;
	(void)pcm_data;
	(void)user;

	packet_count++;

	/* Print stats periodically */
	if (packet_count % 100 == 0) {
		const char *channel_names[] = { "Media", "Navigation", "Siri",
						"Phone" };
		printf("Audio: %lu packets (%s, %uHz, %uch, %zu bytes)\n",
		       packet_count, channel_names[info->channel],
		       info->sample_rate, info->channels, pcm_len);
	}
}

/*
 * Audio volume callback - called when the dongle wants a channel lowered or
 * restored, such as media around a navigation prompt
 */
static void on_audio_volume(struct carlinkit_ctx *ctx,
			    enum carlinkit_audio_channel channel, float volume,
			    uint32_t duration_ms, void *user)
{
	const char *channel_names[] = { "Media", "Navigation", "Siri",
					"Phone" };

	(void)ctx;
	(void)user;

	printf("Volume: %s to %.0f%% over %u ms\n", channel_names[channel],
	       volume * 100, duration_ms);
}

/*
 * Command callback - called for each command from the dongle, such as the
 * steps of a wireless connection
 */
static void on_command(struct carlinkit_ctx *ctx, uint32_t command, void *user)
{
	(void)ctx;
	(void)user;

	switch (command) {
	case CARLINKIT_CMD_SCANNING_DEVICE:
		printf("Wireless: scanning\n");
		break;
	case CARLINKIT_CMD_DEVICE_FOUND:
		printf("Wireless: device found\n");
		break;
	case CARLINKIT_CMD_BT_CONNECTED:
		printf("Wireless: Bluetooth connected\n");
		break;
	case CARLINKIT_CMD_BT_DISCONNECTED:
		printf("Wireless: Bluetooth disconnected\n");
		break;
	case CARLINKIT_CMD_WIFI_CONNECTED:
		printf("Wireless: WiFi connected\n");
		break;
	case CARLINKIT_CMD_WIFI_DISCONNECTED:
		printf("Wireless: WiFi disconnected\n");
		break;
	default:
		printf("Command: %u\n", command);
		break;
	}
}

/*
 * Media info callback - called when now-playing info changes
 */
static void on_media(struct carlinkit_ctx *ctx,
		     const struct carlinkit_media_info *info, void *user)
{
	(void)ctx;
	(void)user;

	printf("Now playing: %s - %s (%s, %s)\n",
	       info->artist ? info->artist : "Unknown",
	       info->title ? info->title : "Unknown",
	       info->album ? info->album : "Unknown",
	       info->app_name ? info->app_name : "Unknown");
	printf("  Progress: %u/%u ms, %s\n", info->position_ms,
	       info->duration_ms, info->is_playing ? "playing" : "paused");
}

/*
 * State callback - called on state changes
 */
static void on_state(struct carlinkit_ctx *ctx, enum carlinkit_state state,
		     void *user)
{
	const char *state_names[] = { "Disconnected", "Connecting", "Connected",
				      "Streaming" };

	(void)ctx;
	(void)user;

	printf("State changed: %s\n", state_names[state]);
}

/*
 * Phone callback - called when phone connects/disconnects
 */
static void on_phone(struct carlinkit_ctx *ctx, enum carlinkit_phone_type type,
		     void *user)
{
	static const char *const type_names[] = { "None", "CarPlay",
						  "Android Auto", "Other" };
	size_t count = sizeof(type_names) / sizeof(type_names[0]);

	(void)ctx;
	(void)user;

	printf("Phone: %s\n", (size_t)type < count ? type_names[type] : "?");
}

/*
 * Disconnect callback - called on unexpected disconnection
 */
static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	const char *reason_names[] = { "User", "USB Error", "Timeout",
				       "Protocol", "Unplugged" };

	(void)ctx;
	(void)user;

	printf("Disconnected: %s\n", reason_names[reason]);
	running = 0;
}

/*
 * Hotplug callback
 */
static void on_hotplug(bool connected, void *user)
{
	(void)user;
	printf("Hotplug: dongle %s\n",
	       connected ? "connected" : "disconnected");
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [options]\n", prog);
	printf("\n");
	printf("Options:\n");
	printf("  -w <width>   Display width (default: 800)\n");
	printf("  -h <height>  Display height (default: 480)\n");
	printf("  -f <fps>     Frame rate (default: 30)\n");
	printf("  -b <name>    Box name (default: CarlinKit)\n");
	printf("  -B <name>    Give the dongle this Bluetooth name\n");
	printf("  -N <name>    Give the dongle this WiFi name\n");
	printf("  -r <count>   Dongle resets while waiting for a phone "
	       "(default: 5)\n");
	printf("  -n           Enable night mode\n");
	printf("  -R           Right-hand drive\n");
	printf("  -W           Enable wireless CarPlay and Android Auto\n");
	printf("  -d           Enable debug logging\n");
	printf("  -?           Show this help\n");
}

int main(int argc, char *argv[])
{
	struct carlinkit_config config;
	struct carlinkit_callbacks callbacks = { 0 };
	struct carlinkit_ctx *ctx;
	struct carlinkit_stats stats;
	int ret;
	int opt;
	bool debug = false;

	/* Show each line at once, also when the output is piped */
	setvbuf(stdout, NULL, _IOLBF, 0);

	/* Initialize config with defaults */
	carlinkit_config_init(&config);

	/* Parse arguments */
	while ((opt = getopt(argc, argv, "w:h:f:b:B:N:r:nRWd?")) != -1) {
		switch (opt) {
		case 'w':
			config.display.width = atoi(optarg);
			break;
		case 'h':
			config.display.height = atoi(optarg);
			break;
		case 'f':
			config.display.fps = atoi(optarg);
			break;
		case 'b':
			config.box_name = optarg;
			break;
		case 'B':
			config.bt_name = optarg;
			break;
		case 'N':
			config.wifi_name = optarg;
			break;
		case 'r':
			config.phone_retries = atoi(optarg);
			break;
		case 'n':
			config.night_mode = true;
			break;
		case 'R':
			config.left_hand_drive = false;
			break;
		case 'W':
			config.wireless = true;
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

	printf("libcarlinkit simple example\n");
	printf("Version: %s\n", carlinkit_version());
	printf("\n");

	/* Initialize library */
	ret = carlinkit_init();
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to initialize: %s\n",
			carlinkit_strerror(ret));
		return 1;
	}

	/* Register hotplug callback */
	ret = carlinkit_hotplug_register(on_hotplug, NULL);
	if (ret != CARLINKIT_OK) {
		printf("Hotplug not available: %s\n", carlinkit_strerror(ret));
	}

	/* Create context */
	ctx = carlinkit_ctx_new(&config);
	if (!ctx) {
		fprintf(stderr, "Failed to create context\n");
		carlinkit_exit();
		return 1;
	}

	printf("Connecting to dongle...\n");
	printf("  Resolution: %ux%u@%u\n", config.display.width,
	       config.display.height, config.display.fps);
	if (config.box_name)
		printf("  Box name: %s\n", config.box_name);

	/* Connect to dongle */
	ret = carlinkit_connect(ctx);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to connect: %s\n",
			carlinkit_strerror(ret));
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return 1;
	}

	printf("Connected!\n");

	/* Set up callbacks */
	callbacks.on_video = on_video;
	callbacks.on_audio = on_audio;
	callbacks.on_audio_volume = on_audio_volume;
	callbacks.on_command = on_command;
	callbacks.on_media = on_media;
	callbacks.on_state = on_state;
	callbacks.on_phone = on_phone;
	callbacks.on_disconnect = on_disconnect;
	callbacks.user_data = NULL;

	/* Start streaming */
	ret = carlinkit_start(ctx, &callbacks);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to start: %s\n",
			carlinkit_strerror(ret));
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return 1;
	}

	printf("Streaming started. Press Ctrl+C to stop.\n");
	printf("\n");

	/* Main loop - print stats periodically */
	while (running) {
		/* Sleep in short intervals to respond quickly to Ctrl+C */
		for (int i = 0; i < 50 && running; i++)
			usleep(100000); /* 100ms, total 5 seconds */

		if (!running)
			break;

		ret = carlinkit_get_stats(ctx, &stats);
		if (ret == CARLINKIT_OK) {
			printf("Stats: %llu video frames (%u fps), "
			       "%llu audio packets, "
			       "uptime %llu s\n",
			       (unsigned long long)stats.video_frames,
			       stats.fps_current,
			       (unsigned long long)stats.audio_packets,
			       (unsigned long long)stats.uptime_ms / 1000);
		}
	}

	printf("\nStopping...\n");

	/* Final stats */
	ret = carlinkit_get_stats(ctx, &stats);
	if (ret == CARLINKIT_OK) {
		printf("\nFinal statistics:\n");
		printf("  Video: %llu frames, %llu KB\n",
		       (unsigned long long)stats.video_frames,
		       (unsigned long long)stats.video_bytes / 1024);
		printf("  Audio: %llu packets, %llu KB\n",
		       (unsigned long long)stats.audio_packets,
		       (unsigned long long)stats.audio_bytes / 1024);
		printf("  Errors: USB read=%u, write=%u, protocol=%u\n",
		       stats.usb_read_errors, stats.usb_write_errors,
		       stats.protocol_errors);
	}

	/* Cleanup */
	carlinkit_stop(ctx);
	carlinkit_disconnect(ctx);
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

	printf("Done.\n");

	return 0;
}
