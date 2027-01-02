/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit player example
 *
 * Shows the video in a window, plays the audio and sends input: the mouse as
 * touch, the fingers on a touchscreen as multi-touch and some keys as
 * commands.  Needs SDL3 and FFmpeg (libavcodec).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <libavcodec/avcodec.h>

#include <carlinkit/carlinkit.h>

#define AUDIO_CHANNEL_COUNT 4

/* The most touch moves a second that -m takes: enough to see the dongle fall
 * behind */
#define MAX_TOUCH_MOVES 1000

/* Video that may wait for the main thread: two seconds at 30 fps */
#define VIDEO_QUEUE_MAX 60

/* As many as a multi-touch event takes */
#define MAX_FINGERS 5

/* H.264 data on its way from the USB reader thread to the main thread */
struct video_packet {
	struct video_packet *next;
	bool resync; /* the first after a gap: the decoder must start over */
	size_t len;
	uint8_t data[];
};

/* A finger on a touchscreen; the position is 0.0 to 1.0 of the window */
struct finger {
	bool down;
	SDL_FingerID id;
	float x;
	float y;
};

/* The volume of a channel on its way to the one the dongle asked for */
struct volume_ramp {
	float gain;
	float target;
	float step; /* for each sample frame */
};

struct player {
	struct carlinkit_ctx *ctx;
	struct carlinkit_callbacks callbacks;

	SDL_Renderer *renderer;
	SDL_Texture *texture;
	Uint32 video_event;
	/* A mouse reports far more often than the picture changes, and the
	 * phone lags behind when it gets every position */
	Uint64 touch_move_interval_ns;
	Uint64 last_touch_move_ns;
	struct finger fingers[MAX_FINGERS];
	bool pinching; /* the mouse went down with Ctrl held */

	/* carlinkit_start() has not returned yet */
	SDL_AtomicInt starting;
	uint32_t width;
	uint32_t height;

	SDL_Mutex *queue_lock;
	struct video_packet *queue_head;
	struct video_packet *queue_tail;
	size_t queue_count;

	AVCodecContext *decoder;
	AVPacket *packet;
	AVFrame *frame;

	/* Only used on the USB reader thread, apart from setup and cleanup */
	bool waiting_keyframe;
	unsigned int skipped;
	SDL_AudioStream *streams[AUDIO_CHANNEL_COUNT];
	SDL_AudioSpec specs[AUDIO_CHANNEL_COUNT];
	struct volume_ramp ramps[AUDIO_CHANNEL_COUNT];
};

static void push_event(Uint32 type)
{
	SDL_Event event = { 0 };

	event.type = type;
	SDL_PushEvent(&event);
}

static struct video_packet *take_queue(struct player *player)
{
	struct video_packet *head;

	SDL_LockMutex(player->queue_lock);
	head = player->queue_head;
	player->queue_head = NULL;
	player->queue_tail = NULL;
	player->queue_count = 0;
	SDL_UnlockMutex(player->queue_lock);

	return head;
}

static void free_queue(struct video_packet *pkt)
{
	while (pkt) {
		struct video_packet *next = pkt->next;

		free(pkt);
		pkt = next;
	}
}

/*
 * Whether H.264 data starts with a parameter set, as a keyframe from the
 * dongle does.  The decoder can start from such a frame.
 */
static bool starts_keyframe(const uint8_t *data, size_t len)
{
	size_t i;

	for (i = 0; i + 3 < len; i++) {
		if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
			return (data[i + 3] & 0x1f) == 7;
	}

	return false;
}

/*
 * Video callback - decoding here would hold up the audio, so only queue the
 * data for the main thread.
 *
 * When the main thread falls too far behind, the queue is dropped.  A frame
 * needs the ones before it, so video is then skipped up to a keyframe, which
 * the dongle sends when asked.
 */
static void on_video(struct carlinkit_ctx *ctx, const uint8_t *nal_data,
		     size_t nal_len, uint8_t nal_type, void *user)
{
	struct player *player = user;
	struct video_packet *dropped = NULL;
	struct video_packet *pkt;
	bool resync = false;

	(void)nal_type;

	SDL_LockMutex(player->queue_lock);
	if (player->queue_count >= VIDEO_QUEUE_MAX) {
		dropped = player->queue_head;
		player->queue_head = NULL;
		player->queue_tail = NULL;
		player->queue_count = 0;
	}
	SDL_UnlockMutex(player->queue_lock);

	if (dropped) {
		fprintf(stderr, "Video is behind, skipping to a keyframe\n");
		free_queue(dropped);
		player->waiting_keyframe = true;
		player->skipped = 0;
	}

	if (player->waiting_keyframe) {
		if (!starts_keyframe(nal_data, nal_len)) {
			/* Ask again now and then: a request may get lost */
			if (player->skipped++ % VIDEO_QUEUE_MAX == 0)
				carlinkit_send_command(ctx,
						       CARLINKIT_CMD_FRAME);
			return;
		}
		player->waiting_keyframe = false;
		resync = true;
	}

	/* The decoder reads a few bytes past the end, which must be zero */
	pkt = calloc(1, sizeof(*pkt) + nal_len + AV_INPUT_BUFFER_PADDING_SIZE);
	if (!pkt)
		return;
	pkt->resync = resync;
	pkt->len = nal_len;
	memcpy(pkt->data, nal_data, nal_len);

	SDL_LockMutex(player->queue_lock);
	if (player->queue_tail)
		player->queue_tail->next = pkt;
	else
		player->queue_head = pkt;
	player->queue_tail = pkt;
	player->queue_count++;
	SDL_UnlockMutex(player->queue_lock);

	push_event(player->video_event);
}

/*
 * Play audio at the volume of its channel, moving it towards the target with
 * each sample frame so that the change is not heard as a jump
 */
static void put_audio_scaled(SDL_AudioStream *stream, struct volume_ramp *ramp,
			     int channels, const uint8_t *pcm_data,
			     size_t pcm_len)
{
	int16_t buf[1024];
	size_t samples = pcm_len / sizeof(buf[0]);

	while (samples > 0) {
		size_t count = SDL_min(samples, SDL_arraysize(buf));
		size_t i;

		memcpy(buf, pcm_data, count * sizeof(buf[0]));
		for (i = 0; i < count; i++) {
			int16_t sample = (int16_t)SDL_Swap16LE(buf[i]);

			if (i % channels == 0) {
				if (ramp->gain < ramp->target)
					ramp->gain =
						SDL_min(ramp->gain + ramp->step,
							ramp->target);
				else
					ramp->gain =
						SDL_max(ramp->gain - ramp->step,
							ramp->target);
			}
			sample = (int16_t)(sample * ramp->gain);
			buf[i] = (int16_t)SDL_Swap16LE(sample);
		}
		SDL_PutAudioStreamData(stream, buf,
				       (int)(count * sizeof(buf[0])));

		pcm_data += count * sizeof(buf[0]);
		samples -= count;
	}
}

/*
 * Audio callback - each channel has its own stream, and SDL converts and
 * mixes them
 */
static void on_audio(struct carlinkit_ctx *ctx,
		     const struct carlinkit_audio_info *info,
		     const uint8_t *pcm_data, size_t pcm_len, void *user)
{
	struct player *player = user;
	struct volume_ramp *ramp;
	SDL_AudioSpec *spec;

	(void)ctx;

	if (info->channel >= AUDIO_CHANNEL_COUNT ||
	    info->bits_per_sample != 16 || info->channels == 0)
		return;

	/* The format of a channel changes, such as when Siri starts */
	spec = &player->specs[info->channel];
	if (spec->freq != (int)info->sample_rate ||
	    spec->channels != info->channels) {
		spec->freq = info->sample_rate;
		spec->channels = info->channels;
		SDL_SetAudioStreamFormat(player->streams[info->channel], spec,
					 NULL);
	}

	ramp = &player->ramps[info->channel];
	if (ramp->gain == 1.0f && ramp->target == 1.0f)
		SDL_PutAudioStreamData(player->streams[info->channel], pcm_data,
				       (int)pcm_len);
	else
		put_audio_scaled(player->streams[info->channel], ramp,
				 info->channels, pcm_data, pcm_len);
}

/*
 * Audio volume callback - the dongle lowers media around a navigation prompt.
 * on_audio moves the volume there over duration_ms of that channel's audio.
 */
static void on_audio_volume(struct carlinkit_ctx *ctx,
			    enum carlinkit_audio_channel channel, float volume,
			    uint32_t duration_ms, void *user)
{
	struct player *player = user;
	struct volume_ramp *ramp;
	float frames;

	(void)ctx;

	if (channel >= AUDIO_CHANNEL_COUNT)
		return;

	ramp = &player->ramps[channel];
	frames = duration_ms * (player->specs[channel].freq / 1000.0f);
	ramp->target = volume;
	if (frames < 1.0f)
		ramp->gain = volume;
	else if (volume > ramp->gain)
		ramp->step = (volume - ramp->gain) / frames;
	else
		ramp->step = (ramp->gain - volume) / frames;
}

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

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	const char *reason_names[] = { "User", "USB Error", "Timeout",
				       "Protocol", "Unplugged" };
	struct player *player = user;

	(void)ctx;

	/* While it starts, the library tries again by itself */
	if (SDL_GetAtomicInt(&player->starting)) {
		printf("Connection lost (%s), retrying...\n",
		       reason_names[reason]);
		return;
	}

	printf("Disconnected: %s\n", reason_names[reason]);
	push_event(SDL_EVENT_QUIT);
}

/*
 * Connecting and starting can take a minute, so they run on their own thread
 * and the window stays responsive.  carlinkit_disconnect() cancels them.
 * If the connection is lost while starting, the library tries again and what
 * carlinkit_start() returns tells how it went.  Returns the exit status of the
 * program.
 */
static int connect_thread(void *data)
{
	struct player *player = data;
	int ret;

	printf("Connecting to dongle...\n");
	ret = carlinkit_connect(player->ctx);
	if (ret == CARLINKIT_OK) {
		printf("Connected, waiting for a phone...\n");
		SDL_SetAtomicInt(&player->starting, 1);
		ret = carlinkit_start(player->ctx, &player->callbacks);
		SDL_SetAtomicInt(&player->starting, 0);
	}

	if (ret == CARLINKIT_OK) {
		printf("Streaming. Close the window to stop.\n");
	} else if (ret != CARLINKIT_ERR_INTERRUPTED) {
		fprintf(stderr, "Failed: %s\n", carlinkit_strerror(ret));
		push_event(SDL_EVENT_QUIT);
		return 1;
	}

	return 0;
}

static void upload_frame(struct player *player)
{
	AVFrame *frame = player->frame;
	float w, h;

	if (frame->format != AV_PIX_FMT_YUV420P &&
	    frame->format != AV_PIX_FMT_YUVJ420P)
		return;

	/* The size is not known until the first frame, and may change */
	if (player->texture &&
	    (!SDL_GetTextureSize(player->texture, &w, &h) ||
	     (int)w != frame->width || (int)h != frame->height)) {
		SDL_DestroyTexture(player->texture);
		player->texture = NULL;
	}
	if (!player->texture) {
		player->texture = SDL_CreateTexture(
			player->renderer, SDL_PIXELFORMAT_IYUV,
			SDL_TEXTUREACCESS_STREAMING, frame->width,
			frame->height);
		if (!player->texture)
			return;
	}

	SDL_UpdateYUVTexture(player->texture, NULL, frame->data[0],
			     frame->linesize[0], frame->data[1],
			     frame->linesize[1], frame->data[2],
			     frame->linesize[2]);
}

/*
 * Decode everything that is queued.  The dongle sends whole frames, so they
 * go to the decoder as they are.  Returns whether there was anything.
 */
static bool decode_queue(struct player *player)
{
	struct video_packet *head = take_queue(player);
	struct video_packet *pkt;

	for (pkt = head; pkt; pkt = pkt->next) {
		if (pkt->resync)
			avcodec_flush_buffers(player->decoder);
		player->packet->data = pkt->data;
		player->packet->size = (int)pkt->len;
		if (avcodec_send_packet(player->decoder, player->packet) < 0)
			continue;
		while (avcodec_receive_frame(player->decoder, player->frame) ==
		       0)
			upload_frame(player);
	}

	free_queue(head);

	return head != NULL;
}

static void render(struct player *player)
{
	SDL_RenderClear(player->renderer);
	if (player->texture)
		SDL_RenderTexture(player->renderer, player->texture, NULL,
				  NULL);
	SDL_RenderPresent(player->renderer);
}

/* The window has the size of the display, so the coordinates are the same */
static void send_touch(struct player *player, float x, float y,
		       enum carlinkit_touch_action action)
{
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	carlinkit_send_touch(player->ctx, (uint32_t)x, (uint32_t)y, action);
}

/* The fingers of a pinch made with the mouse */
#define MOUSE_FINGER  ((SDL_FingerID) - 1)
#define MIRROR_FINGER ((SDL_FingerID) - 2)

static struct finger *find_finger(struct player *player, SDL_FingerID id,
				  bool add)
{
	size_t i;

	for (i = 0; i < MAX_FINGERS; i++) {
		if (player->fingers[i].down && player->fingers[i].id == id)
			return &player->fingers[i];
	}
	for (i = 0; add && i < MAX_FINGERS; i++) {
		if (!player->fingers[i].down)
			return &player->fingers[i];
	}

	return NULL;
}

/*
 * Multi-touch, sent as the dongle's own application sends it: a finger that
 * goes down or up is sent alone, and a move sends every finger that is down
 */
static void finger_event(struct player *player, SDL_FingerID id, float x,
			 float y, Uint64 timestamp,
			 enum carlinkit_touch_action action)
{
	struct carlinkit_touch_point points[MAX_FINGERS];
	struct finger *finger;
	size_t count = 0;
	size_t i;

	/* One finger too many, or one that was not seen going down */
	finger = find_finger(player, id, action == CARLINKIT_TOUCH_DOWN);
	if (!finger)
		return;

	finger->down = true;
	finger->id = id;
	finger->x = SDL_clamp(x, 0.0f, 1.0f);
	finger->y = SDL_clamp(y, 0.0f, 1.0f);

	if (action == CARLINKIT_TOUCH_MOVE) {
		if (timestamp - player->last_touch_move_ns <
		    player->touch_move_interval_ns)
			return;
		player->last_touch_move_ns = timestamp;
	}

	for (i = 0; i < MAX_FINGERS; i++) {
		if (!player->fingers[i].down ||
		    (action != CARLINKIT_TOUCH_MOVE &&
		     &player->fingers[i] != finger))
			continue;
		points[count].id = (uint32_t)i;
		points[count].x =
			(uint32_t)(player->fingers[i].x * (float)player->width);
		points[count].y = (uint32_t)(player->fingers[i].y *
					     (float)player->height);
		points[count].action = action;
		count++;
	}

	if (action == CARLINKIT_TOUCH_UP)
		finger->down = false;

	carlinkit_send_multitouch(player->ctx, points, count);
}

/*
 * A pinch with the mouse: one finger under the cursor and one opposite it,
 * on the other side of the centre of the window
 */
static void pinch_event(struct player *player, float x, float y,
			Uint64 timestamp, enum carlinkit_touch_action action)
{
	struct finger *mirror;

	x /= (float)player->width;
	y /= (float)player->height;

	switch (action) {
	case CARLINKIT_TOUCH_DOWN:
		finger_event(player, MOUSE_FINGER, x, y, timestamp, action);
		finger_event(player, MIRROR_FINGER, 1.0f - x, 1.0f - y,
			     timestamp, action);
		break;
	case CARLINKIT_TOUCH_MOVE:
		mirror = find_finger(player, MIRROR_FINGER, false);
		if (mirror) {
			mirror->x = SDL_clamp(1.0f - x, 0.0f, 1.0f);
			mirror->y = SDL_clamp(1.0f - y, 0.0f, 1.0f);
		}
		finger_event(player, MOUSE_FINGER, x, y, timestamp, action);
		break;
	case CARLINKIT_TOUCH_UP:
		finger_event(player, MIRROR_FINGER, 1.0f - x, 1.0f - y,
			     timestamp, action);
		finger_event(player, MOUSE_FINGER, x, y, timestamp, action);
		break;
	}
}

/* The commands that keys are sent as; select has one more for the release */
static const struct {
	SDL_Keycode key;
	uint32_t command;
} key_commands[] = {
	{ SDLK_LEFT, CARLINKIT_CMD_LEFT },
	{ SDLK_RIGHT, CARLINKIT_CMD_RIGHT },
	{ SDLK_UP, CARLINKIT_CMD_UP },
	{ SDLK_DOWN, CARLINKIT_CMD_DOWN },
	{ SDLK_RETURN, CARLINKIT_CMD_SELECT_DOWN },
	{ SDLK_ESCAPE, CARLINKIT_CMD_BACK },
	{ SDLK_H, CARLINKIT_CMD_HOME },
	{ SDLK_SPACE, CARLINKIT_CMD_PLAY_PAUSE },
};

static void send_key(struct player *player, SDL_Keycode key, bool down)
{
	size_t i;

	if (!down) {
		if (key == SDLK_RETURN)
			carlinkit_send_command(player->ctx,
					       CARLINKIT_CMD_SELECT_UP);
		return;
	}

	for (i = 0; i < SDL_arraysize(key_commands); i++) {
		if (key_commands[i].key == key)
			carlinkit_send_command(player->ctx,
					       key_commands[i].command);
	}
}

static void event_loop(struct player *player)
{
	SDL_Event event;

	while (SDL_WaitEvent(&event)) {
		if (event.type == SDL_EVENT_QUIT)
			return;

		if (event.type == player->video_event) {
			/* One call takes all that is queued, so the events
			 * for the rest find nothing */
			if (decode_queue(player))
				render(player);
			continue;
		}

		switch (event.type) {
		case SDL_EVENT_WINDOW_EXPOSED:
			render(player);
			break;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			if (event.button.button != SDL_BUTTON_LEFT)
				break;
			player->pinching = SDL_GetModState() & SDL_KMOD_CTRL;
			if (player->pinching)
				pinch_event(player, event.button.x,
					    event.button.y,
					    event.button.timestamp,
					    CARLINKIT_TOUCH_DOWN);
			else
				send_touch(player, event.button.x,
					   event.button.y,
					   CARLINKIT_TOUCH_DOWN);
			break;
		case SDL_EVENT_MOUSE_MOTION:
			if (!(event.motion.state & SDL_BUTTON_LMASK))
				break;
			if (player->pinching) {
				pinch_event(player, event.motion.x,
					    event.motion.y,
					    event.motion.timestamp,
					    CARLINKIT_TOUCH_MOVE);
				break;
			}
			if (event.motion.timestamp -
				    player->last_touch_move_ns <
			    player->touch_move_interval_ns)
				break;
			player->last_touch_move_ns = event.motion.timestamp;
			send_touch(player, event.motion.x, event.motion.y,
				   CARLINKIT_TOUCH_MOVE);
			break;
		case SDL_EVENT_MOUSE_BUTTON_UP:
			if (event.button.button != SDL_BUTTON_LEFT)
				break;
			if (player->pinching)
				pinch_event(player, event.button.x,
					    event.button.y,
					    event.button.timestamp,
					    CARLINKIT_TOUCH_UP);
			else
				send_touch(player, event.button.x,
					   event.button.y, CARLINKIT_TOUCH_UP);
			player->pinching = false;
			break;
		case SDL_EVENT_FINGER_DOWN:
			finger_event(player, event.tfinger.fingerID,
				     event.tfinger.x, event.tfinger.y,
				     event.tfinger.timestamp,
				     CARLINKIT_TOUCH_DOWN);
			break;
		case SDL_EVENT_FINGER_MOTION:
			finger_event(player, event.tfinger.fingerID,
				     event.tfinger.x, event.tfinger.y,
				     event.tfinger.timestamp,
				     CARLINKIT_TOUCH_MOVE);
			break;
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
			finger_event(player, event.tfinger.fingerID,
				     event.tfinger.x, event.tfinger.y,
				     event.tfinger.timestamp,
				     CARLINKIT_TOUCH_UP);
			break;
		case SDL_EVENT_KEY_DOWN:
			if (!event.key.repeat)
				send_key(player, event.key.key, true);
			break;
		case SDL_EVENT_KEY_UP:
			send_key(player, event.key.key, false);
			break;
		}
	}
}

static bool open_decoder(struct player *player)
{
	const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);

	if (!codec)
		return false;

	player->decoder = avcodec_alloc_context3(codec);
	player->packet = av_packet_alloc();
	player->frame = av_frame_alloc();
	if (!player->decoder || !player->packet || !player->frame)
		return false;

	/* Show each frame at once: the next may not come for a long time */
	player->decoder->flags |= AV_CODEC_FLAG_LOW_DELAY;
	player->decoder->thread_count = 1;

	return avcodec_open2(player->decoder, codec, NULL) == 0;
}

static bool open_audio(struct player *player)
{
	SDL_AudioDeviceID device;
	int i;

	device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, NULL);
	if (!device)
		return false;

	for (i = 0; i < AUDIO_CHANNEL_COUNT; i++) {
		player->specs[i].format = SDL_AUDIO_S16LE;
		player->specs[i].channels = 2;
		player->specs[i].freq = 44100;
		player->ramps[i].gain = 1.0f;
		player->ramps[i].target = 1.0f;
		player->streams[i] =
			SDL_CreateAudioStream(&player->specs[i], NULL);
		if (!player->streams[i] ||
		    !SDL_BindAudioStream(device, player->streams[i]))
			return false;
	}

	return true;
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [options]\n", prog);
	printf("\n");
	printf("Options:\n");
	printf("  -w <width>   Display width (default: 800)\n");
	printf("  -h <height>  Display height (default: 480)\n");
	printf("  -f <fps>     Frame rate (default: 30)\n");
	printf("  -m <moves>   Touch moves sent a second, at most "
	       "(default: the frame rate)\n");
	printf("  -r <count>   Dongle resets while waiting for a phone "
	       "(default: 5)\n");
	printf("  -R           Right-hand drive\n");
	printf("  -W           Enable wireless CarPlay and Android Auto\n");
	printf("  -d           Enable debug logging\n");
	printf("  -?           Show this help\n");
	printf("\n");
	printf("Keys: arrows, Enter (select), Escape (back), H (home), "
	       "Space (play or pause)\n");
	printf("Mouse: drag for one finger, hold Ctrl and drag to pinch\n");
}

int main(int argc, char *argv[])
{
	struct carlinkit_config config;
	struct player player = { 0 };
	SDL_Window *window;
	SDL_Thread *thread;
	int touch_moves = 0;
	int status = 1;
	int opt;

	/* Show each line at once, also when the output is piped */
	setvbuf(stdout, NULL, _IOLBF, 0);

	carlinkit_config_init(&config);

	while ((opt = getopt(argc, argv, "w:h:f:m:r:RWd?")) != -1) {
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
		case 'm':
			touch_moves = atoi(optarg);
			if (touch_moves < 1 || touch_moves > MAX_TOUCH_MOVES) {
				fprintf(stderr, "-m takes 1 to %d\n",
					MAX_TOUCH_MOVES);
				return 1;
			}
			break;
		case 'r':
			config.phone_retries = atoi(optarg);
			break;
		case 'R':
			config.left_hand_drive = false;
			break;
		case 'W':
			config.wireless = true;
			break;
		case 'd':
			carlinkit_set_log_level(CARLINKIT_LOG_DEBUG);
			break;
		case '?':
		default:
			print_usage(argv[0]);
			return opt == '?' ? 0 : 1;
		}
	}

	player.width = config.display.width;
	player.height = config.display.height;
	if (touch_moves == 0)
		touch_moves = (int)config.display.fps;
	if (touch_moves > 0)
		player.touch_move_interval_ns =
			SDL_NS_PER_SECOND / (Uint64)touch_moves;

	/* Fingers are sent as multi-touch, so not as a mouse as well */
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");

	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
		fprintf(stderr, "Failed to initialize SDL: %s\n",
			SDL_GetError());
		return 1;
	}

	player.video_event = SDL_RegisterEvents(1);
	player.queue_lock = SDL_CreateMutex();
	if (!player.video_event || !player.queue_lock ||
	    !SDL_CreateWindowAndRenderer(
		    "libcarlinkit player", (int)config.display.width,
		    (int)config.display.height, 0, &window, &player.renderer)) {
		fprintf(stderr, "Failed to create window: %s\n",
			SDL_GetError());
		goto out_sdl;
	}

	if (!open_audio(&player)) {
		fprintf(stderr, "Failed to open audio: %s\n", SDL_GetError());
		goto out_sdl;
	}

	if (!open_decoder(&player)) {
		fprintf(stderr, "Failed to open H.264 decoder\n");
		goto out_decoder;
	}

	if (carlinkit_init() != CARLINKIT_OK) {
		fprintf(stderr, "Failed to initialize libcarlinkit\n");
		goto out_decoder;
	}

	player.ctx = carlinkit_ctx_new(&config);
	if (!player.ctx) {
		fprintf(stderr, "Failed to create context\n");
		goto out_lib;
	}

	player.callbacks.on_video = on_video;
	player.callbacks.on_audio = on_audio;
	player.callbacks.on_audio_volume = on_audio_volume;
	player.callbacks.on_phone = on_phone;
	player.callbacks.on_disconnect = on_disconnect;
	player.callbacks.user_data = &player;

	thread = SDL_CreateThread(connect_thread, "connect", &player);
	if (!thread) {
		fprintf(stderr, "Failed to create thread: %s\n",
			SDL_GetError());
		goto out_ctx;
	}

	render(&player);
	event_loop(&player);

	/* The second call is for a thread that had not started connecting */
	carlinkit_disconnect(player.ctx);
	SDL_WaitThread(thread, &status);
	carlinkit_disconnect(player.ctx);

out_ctx:
	carlinkit_ctx_free(player.ctx);
out_lib:
	carlinkit_exit();
out_decoder:
	free_queue(take_queue(&player));
	av_frame_free(&player.frame);
	av_packet_free(&player.packet);
	avcodec_free_context(&player.decoder);
out_sdl:
	/* Closes the audio device and its streams, and the window */
	SDL_Quit();

	return status;
}
