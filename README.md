# libcarlinkit

[![CI](https://github.com/samuelviklund/libcarlinkit/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/samuelviklund/libcarlinkit/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/samuelviklund/libcarlinkit)](https://github.com/samuelviklund/libcarlinkit/releases/latest)
[![License: MIT](https://img.shields.io/github/license/samuelviklund/libcarlinkit)](LICENSE)

A C library for communicating with Carlinkit USB dongles. It receives the video and audio of a CarPlay session and sends touch and key input back. See [Tested with](#tested-with) for what has been run on real hardware: Android Auto is implemented but untested.

## Features

- USB communication with Carlinkit dongles via libusb-1.0
- H.264 video, passed on as the dongle sends it
- PCM audio stream reception with channel separation (Media, Navigation, Siri, Phone)
- Audio stream commands (start/stop events for media, nav, Siri, phone, alerts)
- Volume changes requested by the dongle (lowering media during a navigation prompt)
- Touch and multi-touch input (up to 10 points)
- Hardware key events
- Media information (now-playing)
- Dongle information (firmware version, BT address, BT/WiFi names, box and product type, hardware version, WiFi channel)
- Phone information (link type, model, system version) and the list of paired phones
- Hotplug detection
- Automatic retry on failed dongle initialization
- Both synchronous and asynchronous APIs
- Thread-safe send functions
- Heartbeat keep-alive
- Disconnect detection and callbacks
- Runtime statistics (FPS, bytes, error counts)
- Configurable timeouts
- Runtime log level control
- No external asset files required

## Requirements

- Linux (run on Arch Linux and on a Raspberry Pi)
- A C11 compiler, also for code that includes the header (it compiles as C++ too)
- libusb-1.0
- CMake 3.10+
- pthread

## Building

```bash
mkdir build && cd build
cmake ..
make
sudo make install
```

### Build Options

- `BUILD_SHARED_LIBS` - Build shared library (default: ON)
- `BUILD_EXAMPLES` - Build example programs (default: ON)
- `BUILD_TESTS` - Build the tests (default: ON)
- `CARLINKIT_SANITIZE` - Build with sanitizers, such as `address,undefined` or `thread` (default: none)
- `CARLINKIT_DEBUG` - Enable debug logging at compile time (default: OFF)
- `CARLINKIT_FUZZ` - Build the libFuzzer harnesses in `tests/fuzz` (default: OFF, needs Clang)

```bash
cmake -DCARLINKIT_DEBUG=ON ..
```

### Tests

The tests use a fake USB layer and need no dongle:

```bash
ctest --test-dir build --output-on-failure
```

The tests replay a made-up session from `tests/recordings`. To replay recordings made with `carlinkit_record` as well, name their directory. Each is read back in through the fake dongle, and the test checks that the library sends what it sent then:

```bash
CARLINKIT_RECORDINGS=~/recordings build/tests/carlinkit_lifecycle_tests
```

### Examples

Built into `build/examples`:

- `carlinkit_simple` - connect and print what the dongle reports
- `carlinkit_player` - show the video, play the audio, and send the mouse as touch, a drag with Ctrl held as a two-finger pinch, the fingers on a touchscreen as multi-touch, and the arrow keys, Enter, Escape, H and Space as key commands. Only built when SDL3 and FFmpeg (libavcodec) are installed
- `carlinkit_dump` - write the video and audio to files
- `carlinkit_record` - write every message that crosses USB, and what the application was told because of it, to a text file, with video, audio and album covers cut down to their headers and what could name a phone replaced. Read the file before sharing it: media information, such as the title of a song, is kept
- `carlinkit_dongle_info` - print what the dongle says about itself and its phones
- `carlinkit_reconnect_test` - repeat connect and disconnect

`carlinkit_simple` and `carlinkit_player` take `-W` to turn on `config.wireless`, and `-?` lists their options.

On Raspberry Pi OS the desktop turns a touchscreen into a mouse, so only one finger reaches `carlinkit_player`. For multi-touch, set `mouseEmulation="no"` for the touchscreen in `~/.config/labwc/rc.xml` and reload with `labwc --reconfigure`.

### Fuzzing

```bash
CC=clang cmake -B build-fuzz -DCARLINKIT_FUZZ=ON -DCARLINKIT_SANITIZE=address,undefined
cmake --build build-fuzz
cd build-fuzz
mkdir -p corpus_process corpus_framing corpus_json
./tests/fuzz/fuzz_process -max_total_time=1200 -jobs=$(nproc) -workers=$(nproc) corpus_process ../tests/fuzz/corpus/process
./tests/fuzz/fuzz_framing -max_total_time=600 -jobs=$(nproc) -workers=$(nproc) corpus_framing ../tests/fuzz/corpus/framing
./tests/fuzz/fuzz_json -max_total_time=300 -jobs=$(nproc) -workers=$(nproc) corpus_json
```

`fuzz_process` gives the library single messages, and `fuzz_framing` gives its reader the raw transfers that messages arrive in, whole, split or damaged. `tests/fuzz/corpus` holds made-up examples of each for the runs to start from. What a run finds goes to `corpus_process` and `corpus_framing`.

Each worker writes its output to `fuzz-N.log`. After a run, this prints nothing
if no problem was found:

```bash
grep -lE "ERROR|SUMMARY" fuzz-*.log; ls crash-* 2>/dev/null
```

## Usage

### Basic Example

```c
#include <carlinkit/carlinkit.h>

void on_video(struct carlinkit_ctx *ctx, const uint8_t *nal_data,
	      size_t nal_len, uint8_t nal_type, void *user)
{
	/* H.264 with start codes, as the dongle sent it; nal_type is 0 */
}

void on_audio(struct carlinkit_ctx *ctx,
	      const struct carlinkit_audio_info *info,
	      const uint8_t *pcm_data, size_t pcm_len, void *user)
{
	/* Process PCM audio */
}

void on_disconnect(struct carlinkit_ctx *ctx,
		   enum carlinkit_disconnect_reason reason, void *user)
{
	/* Handle unexpected disconnection */
}

int main(void)
{
	struct carlinkit_config config;
	struct carlinkit_callbacks callbacks = {0};

	/* Initialize with defaults */
	carlinkit_config_init(&config);
	config.display.width = 800;
	config.display.height = 480;
	config.display.fps = 30;

	/* Optional settings */
	config.box_name = "MyCarPlay"; /* Name of the car on the phone */
	config.screen_dpi = 200;
	config.timeouts.heartbeat_ms = 2000; /* 0 to disable */

	/* Initialize library */
	carlinkit_init();

	/* Set log level (optional) */
	carlinkit_set_log_level(CARLINKIT_LOG_INFO);

	/* Create context */
	struct carlinkit_ctx *ctx = carlinkit_ctx_new(&config);

	/* Connect to dongle */
	carlinkit_connect(ctx);

	/* Set up callbacks */
	callbacks.on_video = on_video;
	callbacks.on_audio = on_audio;
	callbacks.on_disconnect = on_disconnect;

	/* Start streaming */
	carlinkit_start(ctx, &callbacks);

	/* ... main loop ... */

	/* Get statistics */
	struct carlinkit_stats stats;
	carlinkit_get_stats(ctx, &stats);
	printf("FPS: %u, Frames: %llu\n",
	       stats.fps_current, stats.video_frames);

	/* Cleanup */
	carlinkit_stop(ctx);
	carlinkit_disconnect(ctx);
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

	return 0;
}
```

### Threading

Callbacks for data from the dongle run on the thread that reads from USB, and
nothing more is read until they return. Copy the data and do slow work, such as
video decoding, on another thread; otherwise it also delays audio.

Functions that send to the dongle, such as `carlinkit_send_touch`, block until
the data is written, for up to `usb_write_ms`, and wait for each other. Consider
calling them from a thread other than the UI thread.

`carlinkit_start` waits `phone_ready_ms` for a phone. If none connects it resets
the dongle and waits again, up to `phone_retries` times, so with the defaults it
can block for about a minute when no phone is near, and longer while a phone
is connecting over wireless, which extends each wait by up to 30 seconds. Set
`phone_retries` to 0 to
wait only once; a phone that connects later is still reported through
`on_phone`. A start that follows `carlinkit_stop` on the same connection resets
the dongle before it waits, as the dongle does not announce its phone again
without that, unless `phone_retries` or `phone_ready_ms` is 0: then call
`carlinkit_disconnect` and `carlinkit_connect` before starting again.

`on_phone` gives the kind of phone: `CARLINKIT_PHONE_CARPLAY`,
`CARLINKIT_PHONE_ANDROID_AUTO`, or `CARLINKIT_PHONE_OTHER` for a phone in a
mode the library does not know, such as screen mirroring, which has not been
tried. `CARLINKIT_PHONE_NONE` means that the phone left. Check the value
before using it as an index: more kinds may be added.

### Configuration

```c
struct carlinkit_config config;
carlinkit_config_init(&config); /* Initialize with defaults */

/* Display settings */
config.display.width = 1280;    /* 320-3840 */
config.display.height = 720;    /* 240-2160 */
config.display.fps = 60;        /* 1-60: the most the phone sends; a still picture sends nothing */

/* Device settings */
config.box_name = "MyCarPlay";  /* Name of the car on the phone, at most 16 bytes (default: CarlinKit) */
config.bt_name = "My Car";      /* Bluetooth name of the dongle (default: NULL, unchanged) */
config.wifi_name = "My Car";    /* WiFi name of the dongle (default: NULL, unchanged) */
config.screen_dpi = 200;        /* Screen DPI (default: 200) */
config.night_mode = false;
config.left_hand_drive = true;  /* default: true */
config.wireless = false;        /* Wireless CarPlay/Android Auto (default: false) */

/* Timeout settings (milliseconds) */
config.timeouts.usb_read_ms = 100;    /* default: 100 */
config.timeouts.usb_write_ms = 1000;  /* default: 1000 */
config.timeouts.connect_ms = 30000;   /* default: 30000 */
config.timeouts.heartbeat_ms = 2000;  /* default: 2000, 0 to disable */
config.timeouts.phone_ready_ms = 8000; /* default: 8000, 0 to disable */

/* Dongle resets while carlinkit_start() waits for a phone */
config.phone_retries = 5;       /* default: 5, 0 for none */

/* Validate configuration */
int ret = carlinkit_config_validate(&config);
```

The phone lists the car under Settings → General → CarPlay. With the tested dongle it shows `box_name` there for a phone on a cable and the dongle's Bluetooth name for a wireless one, so set both to the same name to have one name.

### Synchronous API

Without callbacks, the library queues what the dongle sends and the application
fetches it. Pass `NULL` to `carlinkit_start`:

```c
struct carlinkit_msg msg;
int ret;

carlinkit_start(ctx, NULL);

for (;;) {
	ret = carlinkit_recv_message(ctx, &msg, 100); /* wait up to 100 ms */
	if (ret == CARLINKIT_ERR_TIMEOUT)
		continue;
	if (ret != CARLINKIT_OK)
		break; /* CARLINKIT_ERR_NOT_CONNECTED after a stop or disconnect */

	switch (msg.type) {
	case CARLINKIT_MSG_VIDEO:
		/* msg.video.nal_data, msg.video.nal_len */
		break;
	case CARLINKIT_MSG_AUDIO:
		/* msg.audio.info, msg.audio.pcm_data, msg.audio.pcm_len */
		break;
	case CARLINKIT_MSG_PHONE:
		/* msg.phone */
		break;
	case CARLINKIT_MSG_DISCONNECT:
		/* msg.disconnect */
		break;
	default:
		break;
	}

	carlinkit_msg_free(&msg);
}
```

A timeout of 0 returns at once and a negative one waits without limit. Every
callback has a message type; see `enum carlinkit_msg_type`.

The queue holds 256 messages. When it is full, the oldest video or audio
message is dropped to make room, so an application that falls behind loses
stream data but keeps notifications such as a phone or a disconnect.
`queue_drops` of `carlinkit_get_stats` counts the drops. A queue that holds
nothing but notifications drops new video and audio, and replaces the oldest
notification with a new one.

### Hotplug

```c
void on_hotplug(bool connected, void *user)
{
	/* A dongle was plugged in or removed */
}

carlinkit_hotplug_register(on_hotplug, NULL);
/* ... */
carlinkit_hotplug_unregister();
```

The callback runs on its own thread and first reports a dongle that is already
present, so an application can connect from it in both cases. It is told of a
change, so never the same thing twice in a row, and a dongle that leaves and
returns while the callback runs is reported after it. The USB reset during
`carlinkit_connect` is not reported, but a dongle that is unplugged during it
is, once the connect has failed. A dongle that no application has
open restarts by itself, the tested one every 13 seconds, which is reported as
a disconnect and a connect.

### Logging

```c
/* Set log level at runtime */
carlinkit_set_log_level(CARLINKIT_LOG_DEBUG);

/* Custom log callback */
void my_log(enum carlinkit_log_level level, const char *func,
	    const char *message, void *user)
{
	printf("[%s] %s\n", func, message);
}
carlinkit_set_log_callback(my_log, NULL);
```

The log names the dongle's Bluetooth and WiFi, and at debug level it shows the
payload of messages the library does not know, which can hold the names and
addresses of phones. Check a log before sharing it.

### Trace

```c
/* Every message that crosses USB, in both directions */
void on_trace(struct carlinkit_ctx *ctx, bool to_dongle, uint32_t type,
	      const uint8_t *payload, size_t len, void *user)
{
	printf("%c 0x%02x %zu bytes\n", to_dongle ? '>' : '<', type, len);
}
carlinkit_set_trace_callback(ctx, on_trace, NULL);
```

The callback runs on the thread that sent or read the message and must not
call the library. The payloads hold what the phone shows and plays, and the
names and addresses of phones. [docs/protocol.md](docs/protocol.md) describes
the messages.

### Touch Events

```c
/* Single touch */
carlinkit_send_touch(ctx, x, y, CARLINKIT_TOUCH_DOWN);
carlinkit_send_touch(ctx, x, y, CARLINKIT_TOUCH_MOVE);
carlinkit_send_touch(ctx, x, y, CARLINKIT_TOUCH_UP);

/* Multi-touch: a second finger goes down, then both move */
struct carlinkit_touch_point second = {
	.id = 1, .x = 300, .y = 400, .action = CARLINKIT_TOUCH_DOWN,
};
carlinkit_send_multitouch(ctx, &second, 1);

struct carlinkit_touch_point both[] = {
	{.id = 0, .x = 110, .y = 210, .action = CARLINKIT_TOUCH_MOVE},
	{.id = 1, .x = 290, .y = 390, .action = CARLINKIT_TOUCH_MOVE},
};
carlinkit_send_multitouch(ctx, both, 2);
```

Send the moves of a touch no faster than the frame rate, as `examples/player.c` does unless `-m` says otherwise. More gain nothing, and from a few hundred a second the tested dongle falls behind and then stops taking data; [docs/protocol.md](docs/protocol.md) has the numbers.

The dongle's own application sends a finger that goes down or lifts in an event of its own, with `CARLINKIT_TOUCH_DOWN` or `CARLINKIT_TOUCH_UP`, and lists every finger that is down, at most 5, for a move. `examples/player.c` does the same. The tested dongle also took two fingers going down in one event, and one going down while another moved.

### Hardware Keys

```c
/* A key is a command */
carlinkit_send_command(ctx, CARLINKIT_CMD_HOME);

/* The select key has a command for the press and one for the release */
carlinkit_send_command(ctx, CARLINKIT_CMD_SELECT_DOWN);
carlinkit_send_command(ctx, CARLINKIT_CMD_SELECT_UP);

/* Request Siri */
carlinkit_request_siri(ctx);
```

### Audio Stream Commands

```c
void on_audio_command(struct carlinkit_ctx *ctx,
		      enum carlinkit_audio_command command,
		      enum carlinkit_audio_channel channel, void *user)
{
	switch (command) {
	case CARLINKIT_AUDIO_NAVI_START:
		/* A navigation prompt starts */
		break;
	case CARLINKIT_AUDIO_NAVI_STOP:
		/* The navigation prompt ended */
		break;
	case CARLINKIT_AUDIO_PHONECALL_START:
		/* Mute media for phone call */
		break;
	case CARLINKIT_AUDIO_PHONECALL_STOP:
		/* Unmute media */
		break;
	default:
		break;
	}
}

callbacks.on_audio_command = on_audio_command;
```

### Audio Volume Changes

The dongle asks for media to be lowered while a navigation prompt plays, and
restored afterwards. Siri and phone calls stop the media instead.

```c
void on_audio_volume(struct carlinkit_ctx *ctx,
		     enum carlinkit_audio_channel channel, float volume,
		     uint32_t duration_ms, void *user)
{
	/* Bring the channel to volume (0.0 to 1.0) over duration_ms */
}

callbacks.on_audio_volume = on_audio_volume;
```

Seen from a dongle: media to 0.2 over 500 ms before the prompt, and back to 1.0
over 500 ms after it. The `volume` of `struct carlinkit_audio_info` is not a
playback volume: it is 0 with normal audio.

### Wireless

With `config.wireless` set, the dongle also accepts a phone over Bluetooth and
WiFi. A new phone is paired by choosing the dongle's Bluetooth name
(`bt_name` of the dongle information) in the phone's Bluetooth settings; a
phone it already knows connects by itself.

`config.bt_name` and `config.wifi_name` give the dongle other names: at most
15 letters, digits, spaces, `-` and `_`. The dongle stores a name it was
given, so it stays after the option is left out again. With the tested dongle
a phone that was already paired showed the new Bluetooth name, and kept
connecting after either name was changed.

```c
void on_command(struct carlinkit_ctx *ctx, uint32_t command, void *user)
{
	switch (command) {
	case CARLINKIT_CMD_BT_CONNECTED:
		/* A phone is connecting */
		break;
	case CARLINKIT_CMD_WIFI_CONNECTED:
		break;
	}
}

config.wireless = true;
callbacks.on_command = on_command;
```

`on_command` reports every command the dongle sends, as its number. Seen from a
dongle while a phone connects: scanning, Bluetooth connected, device found, WiFi
connected, and Bluetooth disconnected once the session runs over WiFi. A step
can be missing, so take `on_phone` as the sign that the phone is connected.

A known phone connected within 5 seconds in tests. While the dongle reports
that a phone is connecting over Bluetooth, `carlinkit_start()` puts off its
reset for up to 30 seconds, so that a pairing prompt on the phone is not cut
off. Between attempts the resets still take the dongle off Bluetooth for a few
seconds each: set `phone_retries` to 0 to avoid that while pairing a new
phone.

### Dongle Information

```c
/* Via callback (received during init) */
void on_dongle_info(struct carlinkit_ctx *ctx,
		    const struct carlinkit_dongle_info *info, void *user)
{
	if (info->firmware_version)
		printf("Firmware: %s\n", info->firmware_version);
	if (info->bt_name)
		printf("BT Name: %s\n", info->bt_name);
}

callbacks.on_dongle_info = on_dongle_info;

/* Or ask for what the connected dongle has sent so far */
struct carlinkit_dongle_info info;
carlinkit_get_dongle_info(ctx, &info);
/* ... use info ... */
carlinkit_dongle_info_free(&info);
```

Besides its names and addresses the dongle tells what it is: `box_type`,
`product_type`, `hw_version` and the `wifi_channel` it uses. These come a
moment after the others, so `on_dongle_info` is called more than once, each
time with all that is known.

### Phones

```c
/* What the dongle says about the phone that is connected */
void on_phone_info(struct carlinkit_ctx *ctx,
		   const struct carlinkit_phone_info *info, void *user)
{
	if (info->link_type)
		printf("Link: %s\n", info->link_type);
	if (info->model)
		printf("Model: %s\n", info->model);
}

/* The phones the dongle is paired with */
void on_paired_phones(struct carlinkit_ctx *ctx,
		      const struct carlinkit_paired_phone *phones,
		      size_t count, void *user)
{
	printf("%zu paired\n", count);
}

callbacks.on_phone_info = on_phone_info;
callbacks.on_paired_phones = on_paired_phones;
```

`on_phone_info` comes in parts: at first often only the link type, and the
model and the system version a few seconds later. The first part can arrive
just before `on_phone`. A phone on a cable has no Bluetooth address or name
here. `link` says whether the phone is on a cable or on wireless, from
`on_phone` on: it is `CARLINKIT_LINK_UNKNOWN` in a part that arrives earlier. The dongle sends its list of paired phones more than once, so
`on_paired_phones` repeats; the `type` of a phone is not in every list. In
sync mode these are `CARLINKIT_MSG_PHONE_INFO` and
`CARLINKIT_MSG_PAIRED_PHONES`. Tested with CarPlay only, on a cable and on
wireless.

### Statistics

```c
struct carlinkit_stats stats;
carlinkit_get_stats(ctx, &stats);

printf("Video: %llu frames, %llu bytes, %u fps\n",
       stats.video_frames, stats.video_bytes,
       stats.fps_current);
printf("Audio: %llu packets, %llu bytes\n",
       stats.audio_packets, stats.audio_bytes);
printf("Errors: read=%u, write=%u, protocol=%u\n",
       stats.usb_read_errors, stats.usb_write_errors,
       stats.protocol_errors);
printf("Uptime: %llu ms\n", stats.uptime_ms);

/* Reset statistics */
carlinkit_reset_stats(ctx);
```

## USB Permissions

On Linux, create a udev rule for non-root access:

```bash
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="1314", ATTR{idProduct}=="152*", MODE="0666"' | \
    sudo tee /etc/udev/rules.d/99-carlinkit.rules
sudo udevadm control --reload-rules
```

## Protocol

[docs/protocol.md](docs/protocol.md) describes what the library sends and receives, and how much of it was seen working on hardware.

## Tested with

| Dongle | USB ID | Firmware | Phone | Connection |
| --- | --- | --- | --- | --- |
| CPC200-AutoKit (sold as CCPW) | 1314:1520 | 2023.10.11.1035CAY | iPhone 16 Pro | CarPlay, wired, with Siri through the microphone, the key commands and a two-finger pinch |
| CPC200-AutoKit (sold as CCPW) | 1314:1520 | 2023.10.11.1035CAY | iPhone 16 Pro | CarPlay, wireless (`config.wireless`), with a known phone and with pairing a new one |

Not tested, though the library has code for them:

- Android Auto, wired and wireless
- Other Carlinkit dongles, such as the CPC200-CCPA. The library opens any device with vendor ID 0x1314 and a product ID from 0x1520 to 0x152F

Reports of what works on other dongles and phones are welcome.

**Note:** Wired-to-wireless adapters (CPC200-CP2A, etc.) are NOT compatible. You need dongles designed for Android head units.

## Error Handling

All functions return error codes from `enum carlinkit_error`:

```c
int ret = carlinkit_connect(ctx);
if (ret != CARLINKIT_OK) {
	fprintf(stderr, "Error: %s\n",
		carlinkit_strerror(ret));
}
```

Disconnect reasons are provided via the `on_disconnect` callback:
- `CARLINKIT_DISCONNECT_USB_ERROR` - USB communication error, or data from
  the dongle that could not be followed
- `CARLINKIT_DISCONNECT_TIMEOUT` - The dongle stopped answering
- `CARLINKIT_DISCONNECT_UNPLUGGED` - USB device was unplugged

`CARLINKIT_DISCONNECT_USER` and `CARLINKIT_DISCONNECT_PROTOCOL` are reserved
and never reported: a disconnect the application asked for is not reported at
all.

## API Reference

See `include/carlinkit/carlinkit.h` for the complete API documentation.

## License

MIT License. See LICENSE file.

## Acknowledgments

This library is based on protocol research from:
- [pycarplay](https://github.com/electric-monk/pycarplay) by electric-monk
- [node-CarPlay](https://github.com/rhysmorgan134/node-CarPlay) by rhysmorgan134
- [Carlink](https://github.com/lvalen91/Carlink) by lvalen91
