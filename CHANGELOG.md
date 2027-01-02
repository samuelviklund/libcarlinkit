# Changelog

## 0.20.1

### Bug Fixes

- A dongle that leaves and returns while the hotplug callback is busy, as it is during a `carlinkit_connect()` made from it, is reported as gone and as back once the callback returns. Since 0.19.1 neither was reported, and an application waiting for the dongle to come back waited for good
- The reset in `carlinkit_connect()` is not reported whenever its events are handled, also one at a time after the connect has returned. They are told from other events by the device they are about, which returns from a reset with a new address, and no longer by when they are handled
- A message marked as encrypted is left out also when it has no payload. An empty one was handled as what its type said, so it could end the phone's session

### Documentation

- The header and the README say that `phone_ready_ms` at 0 keeps a second session from resetting the dongle, as `phone_retries` at 0 does
- The README no longer lists the two reserved disconnect reasons as reported
- The header says that `carlinkit_get_dongle_info()` gives what was last known after a connection is lost

### Other Changes

- The trace callback gets a message marked as encrypted before it is left out, so a recording shows it

### Tests

- The fake USB gives its device an address that changes when it returns, can take the device off the bus for the length of a connect, can leave it on the bus in a reset, and can hand over hotplug events one per call
- Hotplug, each with the events handed over together and one per call: a dongle that leaves and returns while the callback is busy, a reset from the callback and from another thread, and a dongle unplugged during the reset, where the connect now fails as it does on hardware. Also an unplug after a reset that left the dongle on the bus
- An empty message marked as encrypted does not end the phone's session

## 0.20.0

`struct carlinkit_phone_info` has a field more, and a phone's arrival now also leads to `on_phone_info`. Build applications anew against this version.

### Features

- `on_phone_info` and `CARLINKIT_MSG_PHONE_INFO` say whether the phone is on a cable or on wireless, in the new field `link` of `struct carlinkit_phone_info`, as `CARLINKIT_LINK_CABLE` or `CARLINKIT_LINK_WIRELESS`. The dongle says so when it announces the phone, so `on_phone` is now followed by `on_phone_info`, and a part that arrives before it has `CARLINKIT_LINK_UNKNOWN`. Seen on hardware with CarPlay both ways. The tested firmware marks a phone on wireless and leaves one on a cable unmarked, so a firmware that marks neither has every phone reported as on a cable

### Documentation

- `docs/protocol.md` tells of a wireless session as it was recorded: the order and the times of its messages, that the phone's address and name come before the phone is announced, and that plugging in the phone's cable during it shows nothing on USB
- The header and `docs/protocol.md` say that the tested dongle does not send its Bluetooth address, so `bt_address` of `struct carlinkit_dongle_info` stays NULL with it

### Other Changes

- `carlinkit_dongle_info` prints how the phone is connected, and the recorder writes the link in its `phone_info` events, which the replay test checks

### Tests

- A phone announced with and without the second word, with a second word that is not 1 and with one that is cut short; the link is forgotten with the phone
- The made-up recording has the event that now follows the phone's arrival

## 0.19.4

### Bug Fixes

- A message that is marked as encrypted is left out and counted in `protocol_errors`, with one warning in the log. The library cannot decrypt, and read such a payload as it was, so it would have been taken for video, audio or whatever its type said. The tested dongle was not seen to send one

### Documentation

- The header says that `CARLINKIT_CMD_REJECT_PHONE` also ends a call, that a dongle may drop a media command repeated within 200 ms, and names HiCar and ICCOA among the phones reported as `CARLINKIT_PHONE_OTHER`
- `docs/protocol.md` lists the command values and message types that are known from other hosts and that the library does not use, and the kinds of phone other hosts list

### Other Changes

- Sixteen constants for message types and commands that nothing used are gone from `src/protocol.h`, and the comment that the settings were needed for touch to work, which nothing shows

### Tests

- A message marked as encrypted between two others is left out, and the two arrive

## 0.19.3

### Other Changes

- `carlinkit_start()` after `carlinkit_stop()` on the same connection resets the dongle before it waits for a phone, and no longer after a first wait of `phone_ready_ms`. The tested dongle never announced its phone to such a session, so the wait, 8 seconds by default, was always in vain. The reset does not count as one of the `phone_retries`, and with `phone_retries` or `phone_ready_ms` at 0 nothing changes: the dongle is not reset

### Tests

- A second session on a connection resets the dongle at once and gets its phone without a retry, resets it once more when no phone comes, and does not reset it with `phone_retries` at 0

## 0.19.2

### Bug Fixes

- `carlinkit_connect()` leaves a dongle that this process closed less than a second ago alone for the rest of that second before it resets it. A reset that came sooner did not restart the tested dongle, which then did not announce its phone: after `carlinkit_disconnect()` and `carlinkit_connect()`, `carlinkit_start()` waited in vain and reset the dongle once more, 17 to 24 seconds in all, and with `phone_retries` at 0 the phone did not come back at all

### Documentation

- `docs/protocol.md` tells what the tested dongle does with a reset right after a close, and the header says that `carlinkit_connect()` waits

### Tests

- A connect that follows a disconnect resets the dongle no sooner than the wait allows, which the fake USB measures

## 0.19.1

### Bug Fixes

- A dongle that is unplugged while `carlinkit_connect()` resets it is reported to the hotplug callback as gone. The report was left out with those of the reset, and the application was last told that a dongle was there
- `carlinkit_hotplug_register()` reports a dongle that is present also when another thread is in `carlinkit_connect()` at that moment. That first report was lost
- The reset is not reported when the library hears of it late, after `carlinkit_connect()` has returned. On the tested dongle it was not reported before either, also with the connect made from the hotplug callback

### Other Changes

- The hotplug callback is told when the presence of a dongle changes, not of each event, so it is never told the same thing twice in a row

### Tests

- The fake USB reports a reset as the device leaving and returning, as a real one does. Three tests use it: a connect from the hotplug callback is followed by no report of the reset, an unplug during the reset is reported, and a callback registered during a reset is told of the dongle

## 0.19.0

Check how `enum carlinkit_phone_type` is used before moving to this version: it has a value more, and code that takes one for an index into an array of three reads past its end.

### Features

- A phone in a mode the library does not know, such as screen mirroring or HiCar, is reported as `CARLINKIT_PHONE_OTHER` by `on_phone`, `CARLINKIT_MSG_PHONE` and `carlinkit_get_phone_type()`. It was reported as `CARLINKIT_PHONE_NONE`, which is also what a phone that left looks like. The values that were there are unchanged. No such phone has been tried, so whether video and audio arrive from one is not known

### Other Changes

- The examples `carlinkit_dump`, `carlinkit_simple` and `carlinkit_player` print the kind of phone without reading past their table of names

### Tests

- Each of the modes the library does not know, and two values no dongle is known to send, arrive as `CARLINKIT_PHONE_OTHER` and are told apart from the phone leaving. The replay test expects the same of a recording

## 0.18.3

### Bug Fixes

- A paired phone keeps its type when the dongle sends its list without types (0x12) after one with them. The later list took the place of the earlier one whole, so what `on_paired_phones` said of a phone depended on which kind of list came last
- A name or a type that is empty in the dongle's list of phones is reported as NULL, as the header says, and not as an empty string

### Documentation

- The header says what was left unsaid: the video is passed on as the dongle sends it and `nal_type` is always 0, `CARLINKIT_DISCONNECT_USER` and `CARLINKIT_DISCONNECT_PROTOCOL` are reserved and never reported, and every context must be freed before `carlinkit_exit()`
- `carlinkit_start()` can block for longer than a minute while a phone is connecting over wireless, which the header and the README now say
- The README's feature list no longer claims that NAL units are parsed, lists the phone information and the paired phones, and names C11 as a requirement

### Tests

- `hotplug_during_connect` no longer depends on sleeps. It holds the fake device in its reset, reports the two events and waits until the library has been handed each. Before, the connect could finish ahead of the second event, which was then rightly reported just after the test had looked, and the test failed once in CI
- A test for the types and the empty strings in the list of phones

## 0.18.2

### Bug Fixes

- Changes of state reach the application in the order they happened. Each was told after the lock on the state was released, so when the connection was lost just as `carlinkit_start()` finished, the thread that noticed could tell `DISCONNECTED` and the reason first and the starting thread `STREAMING` after it, which left an application showing a session that was gone. A change and its telling are now one step, in both APIs, and `on_disconnect` follows its `DISCONNECTED` with nothing in between

### Documentation

- The header says that a callback must return without waiting for the thread it asked to stop or disconnect, and that `on_state` must not wait for data from the dongle

### Tests

- A test holds `on_state(STREAMING)`, unplugs the dongle and checks that nothing is told until the callback returns, and then `DISCONNECTED` and the reason in that order

## 0.18.1

### Bug Fixes

- What a dongle said about itself is forgotten when the connection to it ends. The firmware version, the Bluetooth address and the two names were kept until the context was freed, so after a reconnect, or with another dongle, `on_dongle_info` and `carlinkit_get_dongle_info()` gave old values next to new ones
- A write that fails after part of its data was sent ends the connection, whatever the error. Only a timeout or a stall did, and after another error the dongle would have taken the next message for the rest of that one
- `carlinkit_stop()`, `carlinkit_disconnect()` and `carlinkit_ctx_free()` no longer wait for a payload that keeps arriving a little at a time. The reader only looked for the stop when a read timed out
- `carlinkit_stop()` forgets the phone. A session started again without a reset was told at once that the phone was there, and `carlinkit_get_phone_type()` said so after the stop, while the dongle neither announced the phone again nor sent any video. The next `carlinkit_start()` now waits for a phone and resets the dongle as the first one does
- `queue_drops` starts from zero with each session and after `carlinkit_reset_stats()`, as the other statistics do

### Tests

- A test for each of the five, and the fake USB can fail a write partway with an I/O error. The fake USB hands out 256 device handles in a run instead of 128, which the tests had come to use up

## 0.18.0

Applications must be built again: `struct carlinkit_dongle_info`, `struct carlinkit_callbacks` and `struct carlinkit_msg` have grown.

### Features

- `struct carlinkit_dongle_info` also has `box_type`, `product_type`, `hw_version` and `wifi_channel`, which the dongle sends in its settings message (0x19). `on_dongle_info` is called again when they arrive, and `carlinkit_get_dongle_info()` returns them
- `on_phone_info` (`CARLINKIT_MSG_PHONE_INFO`) reports what the dongle says about the phone that is connected: the link type, the model, the system version and, for a wireless phone, its Bluetooth address and name
- `on_paired_phones` (`CARLINKIT_MSG_PAIRED_PHONES`) reports the phones the dongle is paired with, each with its address, its name and, when the dongle says it, its type
- `carlinkit_dongle_info` prints the box type, the product type, the hardware version and the WiFi channel, the phones the dongle is paired with and what it says about the one that is connected; `carlinkit_record` writes `phone_info` and `paired_phones` events, so recordings made before need those lines to replay

### Bug Fixes

- A dongle that hangs but stays on USB is noticed. After three writes in a row that time out the connection ends, and `on_disconnect` gets `CARLINKIT_DISCONNECT_TIMEOUT`. Before, reads from such a dongle looked like those from one with nothing to send, and the state stayed at streaming for good. With the defaults the heartbeat finds it in about 9 seconds; without a heartbeat only what the application sends does
- Media information is read from the object the phone's data is in, and no longer from an object inside it that has a key of the same name. A duration, position or play status that is not a whole number, or does not fit a `long`, is left as it was; before, `1.5` was read as 1

### Other Changes

- The JSON text from the dongle is read by a reader of its own in `src/json.c`, which takes a length, needs no terminator and follows objects and arrays. It replaces `json_get_string` and `json_get_int`, which searched terminated text for a key
- The library keeps what the dongle says about itself in its settings message (0x19): `boxType`, `productType`, `hwVersion` and `WiFiChannel`, the phones it is paired with, from that message or from the list it sends on its own (0x12), and the link type, model, system version, address and name of the phone that is connected. Each lives as long as what it describes, and a message with only some of the keys changes only those

### Tests

- The fake USB can let writes time out. Two tests use it: a dongle that hangs ends the connection, which can be opened again, and timeouts with a write that succeeds in between do not
- The replay test reads a recording to its end before it compares. It stopped once it had counted the frames and events it expected, so a message near the end that told the application something more went unnoticed. Two tests with a made-up long ending hold this in place
- The JSON tests cover nested objects, arrays and a made-up description of a dongle with two paired phones, which is also cut short at every length in a buffer without a terminator. The JSON fuzzer no longer terminates its input and visits the values in it
- Tests for what the dongle says about itself and its phones: keys that are missing or of another kind, both kinds of list and more phones than are kept, a phone that leaves and one that is replaced, and how each part reaches the callbacks, the queue and `carlinkit_get_dongle_info()`. The message fuzzer starts from a made-up settings message as well

### Documentation

- `docs/protocol.md` has the layout of the list of paired phones (0x12), which kinds of values the settings message (0x19) holds, as a wired CarPlay session on hardware showed them, and what the library keeps of both
- `docs/protocol.md` has what the dongle's own log showed: why it sends no navigation data, that it resets its USB side every 13 seconds while no host talks to it, and that it has no name for command 23. The header and the README give that period where they said "every few seconds"
- `docs/protocol.md` lists the other settings the dongle's own application sends, and says that the tested dongle sends no navigation data

## 0.17.6

### Bug Fixes

- The messages logged when a thread or the stop pipe cannot be created take their text from `carlinkit_strerror()`. They used `strerror()`, which is not safe with several threads
- `carlinkit_strerror()` works with either kind of `strerror_r()`. It assumed the one of glibc, so with another C library, such as musl, it would have returned a wrong pointer for a system error

### Other Changes

- The library is built with `-Wconversion` and `-Wsign-conversion`. The 18 places they pointed at now say what they convert; none of them was a fault
- The logging macros no longer use `##__VA_ARGS__`, which clang's `-Wpedantic` warned about
- `.clang-tidy` holds the checks the library is clean under, and every build writes `compile_commands.json` for it

### Tests

- A test with one thread pushing to the queue and one popping, and one for a key that only occurs as text inside a value. The test for an unterminated string now checks its result
- CI builds and tests on 64-bit ARM as well, and uses the current versions of the checkout and upload actions

## 0.17.5

### Tests

- A third fuzzer, `fuzz_framing`, runs the reader's own loop over made-up USB transfers: messages whole, split across transfers, damaged, or with a length that is too large. It runs in CI for a minute like the others
- Messages for a phone, a command and media information that are cut short, and media information that is not terminated or of an unknown kind, are checked not to reach the application
- The lifecycle tests take 32 s where they took 54 s: for the tests the library is built with a wait of 100 ms after the reset of the dongle, where it waits 500 ms

## 0.17.4

### Examples

- `carlinkit_record` also writes what the application was told, on a line after the message from the dongle that led to it: a phone, a video frame and its size, an audio command, a change of volume, media information and so on

### Tests

- The replay test compares what the application is told with those lines, in order, so a lost change of volume or two audio commands that change places no longer pass. A recording without such lines is replayed as before

## 0.17.3

### Examples

- `carlinkit_record` stops at the first line it cannot write, says why, and exits with status 1. It reported nothing and exited with 0, also when the disk was full
- A line for a message without a payload no longer ends in a space

### Tests

- The replay test no longer ends the program on a recording with more than 4096 messages from the dongle. It reads a recording as it goes and hands the fake USB only as much as that holds
- `tests/recordings` has a made-up session, a wired start with a phone and 70 video messages, which is replayed in every run of the tests. With it the order of the whole start sequence is checked for the first time

## 0.17.2

### Examples

- `carlinkit_player` takes `-m` for the most touch moves it sends a second. Without it that is the frame rate, where it was always 60

### Documentation

- The header and the README say to send the moves of a touch no faster than the frame rate. `docs/protocol.md` has what was measured: from about 300 moves a second the picture trails behind the touch, and from 570 the tested dongle stops taking data within seconds
- `docs/protocol.md` records the frame rates measured: the rate asked for is the most the phone sends, 60 at most, and a picture that does not change sends nothing

## 0.17.1

### Documentation

- The header, the README and `docs/protocol.md` no longer say that a finger going down or lifting has to be sent alone. That is what the dongle's own application does; the tested dongle also took both fingers of a pinch going down in one message, and one going down while the other moved

## 0.17.0

### New Features

- `carlinkit_set_trace_callback()` hands every message that crosses USB to the application, those sent and those read, as they are

### Examples

- `carlinkit_record` writes the messages of a session to a text file. Unless `-a` is given, video, audio and album covers are cut down to their headers, and what could name a phone is replaced

### Documentation

- `docs/protocol.md` describes what a recorded session showed: the dongle's own settings message, its copy of Open, the phase message, and command 4 with the phone's Bluetooth address

### Other Changes

- The SONAME is now `libcarlinkit.so.0.17`

### Tests

- The lifecycle tests replay the recordings in the directory that `CARLINKIT_RECORDINGS` names through the fake USB, and check what the application is told and that the library sends what it sent in each recording. No recording is part of the repository
- The message fuzzer starts from an example of each kind of message, in `tests/fuzz/corpus/process`, in CI as well

## 0.16.0

### Breaking Changes

- `manufacturer` is removed from `struct carlinkit_dongle_info`. It was filled from message 0x14, which the host sends to the dongle: the tested dongle never sent it and the dongle's own application cannot read one
- The SONAME is now `libcarlinkit.so.0.16`

## 0.15.3

### Examples

- `carlinkit_simple` and `carlinkit_player` take `-R` for right-hand drive. `carlinkit_simple -l` is removed: it set left-hand drive, which is the default, so right-hand drive could not be chosen

### Documentation

- `docs/protocol.md` records the test of the driving side: `left_hand_drive = false` puts the CarPlay dock on the right, and it cannot be changed during a session

### Tests

- The start sequence is checked to write 0 or 1 to `/tmp/hand_drive_mode` for the driving side

## 0.15.2

### Bug Fixes

- `carlinkit_send_multitouch()` returns `CARLINKIT_ERR_INVALID_PARAM` for two points with the same finger id

### Examples

- `carlinkit_player` keeps running when the connection is lost while `carlinkit_start()` is still trying. It closed its window, which stopped the library before it could connect again

### Tests

- The multi-touch byte test sends fingers as the header says they must be sent: each going down or lifting alone, and both in a move

## 0.15.1

### Bug Fixes

- Take both bulk endpoints from the same USB interface. With IN on one interface and OUT on another, `carlinkit_connect()` succeeded with an endpoint of an interface it had not claimed

### Documentation

- `docs/protocol.md` describes the messages the library sends and receives, with a note for each on whether it was tested on hardware, matches the dongle's own application or comes from another host

## 0.15.0

### New Features

- `config.bt_name` and `config.wifi_name` give the dongle a Bluetooth and a WiFi name: at most 15 letters, digits, spaces, `-` and `_`. `NULL`, the default, leaves the names as they are. The dongle stores a name it was given. `struct carlinkit_config` grew, so applications must be rebuilt. Both were tested on hardware: a phone that was already paired kept connecting

### Behavior Changes

- `box_name` may be at most 16 bytes, down from 200: the dongle's own application sends no more

### Bug Fixes

- The box name is written to `/etc/box_name` on the dongle, as the dongle's own application does, and without a terminating NUL. It was written to `/tmp/box_name`

### Examples

- `carlinkit_simple` takes `-B` and `-N` for the Bluetooth and the WiFi name

### Tests

- Check the bytes of the names sent at start, and the names a configuration may hold

## 0.14.0

### Behavior Changes

- Remove `carlinkit_send_key()`, `enum carlinkit_key` and `enum carlinkit_key_action`. The function sent a message type that the dongle reads as a logo setting, so no key reached the phone. Send a key with `carlinkit_send_command()`; `enum carlinkit_command` gains `CARLINKIT_CMD_LEFT`, `RIGHT`, `UP`, `DOWN`, `SELECT_DOWN`, `SELECT_UP`, `SIRI_RELEASE`, `ACCEPT_PHONE` and `REJECT_PHONE`
- `carlinkit_send_multitouch()` takes at most 5 points, down from 10

### Bug Fixes

- `carlinkit_send_audio()` sends microphone audio as an audio message. It sent a message type that the dongle reads as a Bluetooth PIN and ignores at any other length
- `carlinkit_send_multitouch()` sends 16 bytes a point, with the position as a fraction of the display and no count before the points. The dongle drops a message of any other length. An action that is not a touch action returns `CARLINKIT_ERR_INVALID_PARAM`

All three were tested on hardware: Siri through the microphone, the key commands, and a two-finger pinch, which zooms in Google Maps. Apple Maps turns the map on a twist but did not zoom on a pinch.

### Examples

- `carlinkit_player` sends the arrow keys, Enter, Escape, H and Space as key commands, a drag with Ctrl held as a two-finger pinch, and the fingers on a touchscreen as multi-touch

### Tests

- Check the bytes written for microphone audio, touch, multi-touch and a command

## 0.13.1

### Bug Fixes

- Fix `carlinkit_start()` waiting up to 30 seconds longer for a phone after an earlier start on the same context was stopped while a phone was connecting wirelessly
- Fix a signed integer overflow in the wait for a phone when `phone_ready_ms` is close to `INT_MAX` and a phone is connecting wirelessly

### Improvements

- The debug log no longer shows the Bluetooth addresses of phones or the dongle's list of paired phones, only how many are paired

### Documentation

- README: logs can hold names and addresses, so check one before sharing it

## 0.13.0

### New Features

- `on_command` callback and `CARLINKIT_MSG_COMMAND`: every command the dongle sends is reported as its number, except the request for the host UI, which keeps its own callback. `enum carlinkit_command` names the steps of a wireless connection (`CARLINKIT_CMD_SCANNING_DEVICE` to `CARLINKIT_CMD_WIFI_DISCONNECTED`). `struct carlinkit_callbacks` grew, so applications must be rebuilt

### Bug Fixes

- Fix `carlinkit_start()` resetting the dongle while a phone was connecting wirelessly, which made the phone report that the connection failed. While the dongle reports an open Bluetooth attempt, the wait for a phone is extended by up to 30 seconds
- The retry log line of `carlinkit_start()` no longer gives a wait of `phone_ready_ms`, which was wrong after an extended wait. It reads `phone not connected, retrying`

### Improvements

- The debug log line for a message type the library does not handle shows the first 128 bytes of its payload
- CI builds the libFuzzer harnesses and runs each for a minute under ASan and UBSan
- `carlinkit_simple` and `carlinkit_player` take `-W` to turn on `config.wireless`

### Documentation

- README: wireless CarPlay is tested with a known phone and with a newly paired one
- README: new Wireless section

## 0.12.3

### Bug Fixes

- Fix the retry log line of `carlinkit_start` saying `phone not connected after 8000 ms` when the dongle was lost or could not be reopened. It now says `connection lost, reconnecting` in that case
- Fix `OEM icon sent` being logged when one of its writes failed

### Documentation

- README: note that the tested CPC200-AutoKit dongle was sold as CCPW

## 0.12.2

### Improvements

- `carlinkit_player` holds at most two seconds of video for its main thread. When that falls further behind, it drops what is queued, asks the dongle for a keyframe with `CARLINKIT_CMD_FRAME` and continues from there. The queue had no limit before

## 0.12.1

### Bug Fixes

- Fix the synchronous API losing notifications when the application falls behind: a full queue dropped its oldest message of any type, so 256 audio packets pushed out a phone, state or disconnect message. It now drops the oldest video or audio first

### Documentation

- README: list the hardware the library was tested with, and say that Android Auto and wireless are untested
- README: document the synchronous API, hotplug, the `wireless` field and the `BUILD_TESTS` and `CARLINKIT_SANITIZE` options

## 0.12.0

### Behavior Changes

- The shared library is now `libcarlinkit.so.0.12`: before 1.0 each minor release has its own SONAME, because the public structs changed size between them while every release was `libcarlinkit.so.0`. An application built against an older release no longer loads a newer one, and must be rebuilt
- `find_package(carlinkit)` only accepts a version with the same minor release

### Bug Fixes

- Fix `carlinkit_player` exiting with status 0 when it could not connect or start

## 0.11.1

### Bug Fixes

- Fix `fps_current` of `carlinkit_get_stats` keeping its last value after video stopped. CarPlay only sends frames when the screen changes, so a still screen was reported at the rate of the last animation

## 0.11.0

### New Features

- Add the `on_audio_volume` callback and `CARLINKIT_MSG_AUDIO_VOLUME`: the dongle's requests to lower and restore a channel, such as media around a navigation prompt. They were only logged before

### Behavior Changes

- `struct carlinkit_callbacks` and `struct carlinkit_msg` have a new member, so applications must be recompiled

## 0.10.1

### Behavior Changes

- Raise the default `connect_ms` from 10000 to 30000: a dongle was seen to take 10.7 seconds to return after the USB reset

### New Features

- Add the `carlinkit_player` example, which shows the video, plays the audio and sends mouse input as touch. It is only built when SDL3 and FFmpeg are installed

### Improvements

- Log the raw channel and format of audio commands at debug level
- Document that the `volume` of `struct carlinkit_audio_info` is not a playback volume
- Log the volume and channel of the dongle's volume messages at debug level

## 0.10.0

### Behavior Changes

- Media info is the complete current state: the dongle only sends what changed, and those updates are now merged. Before, every field that an update left out was reported as unknown, zero or not playing

### New Features

- Add `app_name` to `struct carlinkit_media_info`

### Bug Fixes

- Fix paused media being reported as playing
- Take the title of the next track from the dongle's `MediaLyrics` field when it sends no other

### Improvements

- Log the dongle's media JSON at debug level
- Add a `-r` option to the `carlinkit_simple` example to set `phone_retries`, show the album and application, and print each line at once when its output is piped
- Add tests for merging media info

## 0.9.0

### New Features

- Add `phone_retries` to `struct carlinkit_config`: how many times `carlinkit_start` resets the dongle while it waits for a phone (default: 5, as before; 0 for none)

### Improvements

- Document how long `carlinkit_start` can block
- Add tests for starting with and without retries

## 0.8.3

### Improvements

- Add libFuzzer harnesses for message processing and the JSON helpers, built with `CARLINKIT_FUZZ`

## 0.8.2

### Bug Fixes

- Fix `carlinkit_connect` returning success when `carlinkit_disconnect` or `carlinkit_stop` cancelled it after the dongle was found; it now returns `CARLINKIT_ERR_INTERRUPTED`

### Improvements

- Add a test for cancelling a connection during the USB reset
- Define the logging macros so that clang-format versions agree on their layout, which fixes the formatting check in CI

## 0.8.1

### Performance

- Log a queue overflow once until the queue is empty again, and free dropped messages without holding the queue lock
- Remove a system call per message from the reader thread
- Wake the heartbeat thread only to send a heartbeat or to stop, instead of every 100 ms

### Improvements

- Document that callbacks block USB reads and that send functions block until the data is written

## 0.8.0

### Behavior Changes

- Hotplug callbacks run on a separate thread, also for a dongle that is present when registering, and may call any library function

### Bug Fixes

- Fix hotplug events only arriving while a dongle was connected
- Fix hotplug events being ignored for up to 10 seconds after `carlinkit_connect`; only those caused by its USB reset are hidden now
- Fix `carlinkit_start` resetting the dongle repeatedly when a phone of an unsupported type is connected

- Fix `carlinkit_get_stats` leaving `fps_average` unset before streaming
- Clear a stalled USB endpoint instead of reporting the dongle as unplugged
- Count a failed heartbeat once in `usb_write_errors`
- Reject unsupported sample rates in `carlinkit_send_audio` instead of sending the audio as 16 kHz
- Reject box names and icon labels longer than 200 bytes, which could truncate the dongle's configuration
- Fix overflow of very large touch coordinates
- Decode JSON escapes in media titles, artists and albums

### Improvements

- Add tests for hotplug events and unsupported phone types

## 0.7.1

### Improvements

- Deliver all message types through shared helpers and remove unused internal functions
- Add tests for message delivery through callbacks

## 0.7.0

### Improvements

- Raise the maximum display size from 1920x1080 to 3840x2160

## 0.6.1

### Bug Fixes

- Fix `carlinkit_connect` failing with a USB error when the dongle drops off the bus shortly after the USB reset; it now waits for the dongle to return, up to `connect_ms`

### Improvements

- Add a connection test for a dongle that disappears after the reset

## 0.6.0

### Behavior Changes

- `carlinkit_stop` and `carlinkit_disconnect` cancel a `carlinkit_connect` or `carlinkit_start` running in another thread, which returns `CARLINKIT_ERR_INTERRUPTED`, and wait for it to finish
- Connect, disconnect, start and stop return `CARLINKIT_ERR_BUSY` when called from a callback of the same context; `carlinkit_ctx_free` logs an error and does nothing
- The state becomes `CARLINKIT_STATE_DISCONNECTED` when the connection is lost, and `carlinkit_connect` can then be called without disconnecting first
- `carlinkit_recv_message` returns `CARLINKIT_ERR_NOT_CONNECTED` after stop or disconnect once the remaining messages are read
- Sync mode receives `CARLINKIT_MSG_STATE` messages

### Bug Fixes

- Fix `carlinkit_start` reopening a dongle that another thread had disconnected, and using the context after it was freed
- Fix concurrent `carlinkit_stop` and `carlinkit_disconnect` calls joining the same threads twice
- Fix `on_state` only ever reporting `CARLINKIT_STATE_STREAMING`
- Fix `carlinkit_recv_message` waiting forever after stop, and returning messages from the previous session
- Report a disconnect when the reader thread exits because it is out of memory
- End the connection after a partial USB write instead of sending the dongle messages it will misread

### Improvements

- Add session tests for cancellation, state reporting and loss of the connection

## 0.5.5

### Bug Fixes

- Wait up to 2 seconds for the rest of a message instead of dropping it, and usually the connection, after one read timeout
- Keep data received by a USB read that times out, which lost messages whose size is a multiple of the USB packet size
- Fix USB overflow errors when the dongle sends a short transfer in the middle of a message
- Recover from corrupt data by scanning up to 1 MiB for the next valid header instead of disconnecting after 10 bytes
- Treat a header with an oversized length as corrupt instead of discarding that many bytes of the messages that follow

### Improvements

- Add reader framing tests for stalls, partial transfers and resynchronization

## 0.5.4

### Bug Fixes

- Fix use-after-free of the USB handle when a send function runs while another thread disconnects or `carlinkit_start` reconnects
- Fix deadlock in `carlinkit_hotplug_register` when a dongle is already plugged in, and deliver its initial connected event
- Fix `carlinkit_ctx_free` freeing the caller's `oem_icon.data` when `oem_icon.size` is 0, and the caller's `oem_icon.label` being freed when copying it fails

### Improvements

- Add lifecycle tests for contexts, connections and hotplug that run against a fake libusb

## 0.5.3

### Bug Fixes

- Fix a potential out-of-bounds read in `carlinkit_process_video` on 32-bit platforms where a malformed video-header length could overflow the payload size check
- Return `CARLINKIT_ERR_NOT_CONNECTED` from `carlinkit_start` when the context is no longer streaming after exhausting reconnect attempts (a running stream with no phone yet still returns `CARLINKIT_OK`)
- Read `start_time_ms` under `fps_lock` in `carlinkit_get_stats` to avoid a torn read on 32-bit platforms

### Improvements

- Hide internal library symbols so the shared object exports only the public API instead of leaking internal helpers such as `json_get_string` and `carlinkit_process_video`
- Require `libusb-1.0 >= 1.0.16` (minimum for hotplug) and resolve libusb via `find_dependency` for static consumers of the CMake package
- Remove a no-op volume byte-swap in `carlinkit_send_audio`
- Add a copyright holder to `LICENSE` and the public header

## 0.5.2

### Bug Fixes

- Return `CARLINKIT_ERR_NOMEM` from `carlinkit_get_dongle_info` when any `strdup` fails instead of returning partial data
- Use `CLOCK_MONOTONIC` for message queue timed waits to avoid hangs from system clock adjustments
- Reject `box_name` and `oem_icon.label` containing newlines or carriage returns in `carlinkit_config_validate`

## 0.5.1

### Bug Fixes

- Validate type_check field in received message headers (reader thread and `carlinkit_recv_header`)
- Fix data races in all callback dispatch sites by snapshotting callback/user_data under `state_lock`
- Fix `json_get_string` incorrectly handling escaped backslashes before quotes (count consecutive backslashes)
- Deep-copy `oem_icon.data` and `oem_icon.label` in `carlinkit_ctx_new` to prevent use-after-free
- Byte-swap float volume field in `carlinkit_send_audio` for big-endian correctness
- Fix `read_buf_fill` infinite loop when read buffer is full and `need` exceeds capacity
- Use thread-safe `strerror_r` in `carlinkit_strerror` instead of `strerror`

### Improvements

- Use `CARLINKIT_LOG_LEVEL` compile-time define as initial log level (makes `-DCARLINKIT_DEBUG=ON` work)
- Add 19 tests for message processing: video (5), audio (7), and message dispatch (7)
- Add test for `json_get_string` with escaped backslashes

### Performance

- Refactor `update_dongle_info` to separate caching from delivery, reducing redundant strdup/free overhead

## 0.5.0

### Bug Fixes

- Fix data race in `carlinkit_set_state` by snapshotting callback under `state_lock`
- Fix `carlinkit_ctx_free` invoking user callbacks after caller may have freed user_data
- Fix `carlinkit_ctx_free` logging after freeing the context (use-after-free)
- Fix data race in `hotplug_callback` reading globals without holding `g_init_lock`
- Fix reader thread passing stale payload pointer to `carlinkit_process_message` for zero-length messages
- Fix `json_get_string` truncating values containing escaped quotes
- Fix `json_get_string` failing on JSON with whitespace between colon and opening quote
- Fix audio volume float not byte-swapped on big-endian platforms
- Fix memory leak in album cover and dongle info sync queue paths when `carlinkit_queue_push` fails
- Fix potential integer truncation passing `size_t` to `libusb_bulk_transfer` (clamp to `INT_MAX`)

### Improvements

- Add unit tests for touch coordinate normalization (5 tests)
- Add unit tests for `carlinkit_msg_free` for all allocating message types (7 tests)
- Add unit test verifying queue overflow retains newest message
- Add unit tests for JSON escaped quotes and whitespace handling
- Use `long long` in test assertion output to support 64-bit values
- Make OEM icon send error handling consistent (warn on all sizes, no early return)
- Document unsanitized `box_name`/`label` interpolation in airplay.conf

## 0.4.0

### New Features

- Add audio stream command callback (`on_audio_command`) for start/stop events on media, navigation, Siri, phone call, and alert streams
- Expose `volume` field in `struct carlinkit_audio_info` from the dongle audio header
- Add `CARLINKIT_MSG_AUDIO_COMMAND` sync message type
- Expose album cover art via `on_album_cover` callback and `CARLINKIT_MSG_ALBUM_COVER` sync message
- Parse and expose dongle info: firmware version, manufacturer, BT address/name, WiFi name
- Add `on_dongle_info` callback, `CARLINKIT_MSG_DONGLE_INFO` sync message, and `carlinkit_get_dongle_info()` getter

### Bug Fixes

- Cap `pcm_len` in `carlinkit_send_audio` to prevent excessive allocation
- Fix use-after-free in async dongle info callback when concurrent messages arrive
- Fix use-after-free in `carlinkit_get_dongle_info` by returning copies (caller must call `carlinkit_dongle_info_free`)
- Fix data race on `phone_type` in `carlinkit_disconnect` (missing lock)
- Normalize multitouch coordinates to 0-10000 range, matching single-touch behavior
- Zero-initialize all message structs before use
- Fix `fps_lock` mutex leak in `carlinkit_ctx_free`
- Check `pthread_mutex_init` return value in `carlinkit_stats_init`

### Improvements

- Track and expose message queue drops via `queue_drops` in `carlinkit_stats`
- Log warning when message queue overflows and drops oldest message

### Performance

- Poll for device after USB reset instead of fixed 3-second sleep

## 0.3.1

### Bug Fixes

- Fix race condition in `carlinkit_log_internal` where log callback could be freed between check and call
- Fix data race on `phone_type` update in `carlinkit_start` retry path
- Fix race condition in `carlinkit_send_message` where shared `send_buf` was written without holding the write lock
- Reject oversized payloads in reader thread to prevent OOM from malformed headers (cap at 16 MiB)
- Validate null termination of media JSON before parsing to prevent buffer overread

### Performance

- Reduce lock contention in `carlinkit_send_message` for large buffers by preparing them outside the lock

### Improvements

- Remove dead code: `nal.c` and `ring.c`
- Extract duplicated magic validation into `carlinkit_magic_valid()` helper

## 0.3.0

### New Features

- Add `phone_ready_ms` timeout to retry USB resets when the dongle fails to initialize for phone connections (default: 8000 ms, 0 to disable)

### Bug Fixes

- Flush stale USB data on open to prevent "invalid magic" errors on quick restart
- Resync reader on bad magic by scanning one byte at a time instead of discarding full headers

## 0.2.3

### Bug Fixes

- Fix hotplug callback firing spurious disconnect during USB reset
- Fix media info parsing failing on JSON-format payloads from dongle
- Send `DISCONNECT_PHONE` before closing USB to cleanly end phone sessions
- Skip WiFi commands in wired-only mode (new `wireless` config flag, default: off)
- Retry device discovery on connect instead of failing immediately

### Improvements

- Remove unused binary `carlinkit_media_payload` struct

## 0.2.2

### Bug Fixes

- Handle device re-enumeration after USB reset (treat `LIBUSB_ERROR_NOT_FOUND` as success)

## 0.2.1

### Bug Fixes

- Fix USB reset failing with "Entity not found" by detaching kernel driver before reset

## 0.2.0

### New Features

- Add OEM icon support for the "back to car" button in CarPlay (`oem_icon` config field)
- Add `on_request_host_ui` callback fired when the user taps the "back to car" button
- Add `CARLINKIT_MSG_REQUEST_HOST_UI` sync message type

### Bug Fixes

- Perform USB device reset on connect to allow reconnection without physical unplug
- Clear endpoint halt conditions after USB reset to prevent stale endpoint state

## 0.1.1

### Bug Fixes

- Fix use-after-free when finding USB endpoints during device open
- Fix memory leak for dynamically allocated buffers when pool is exhausted
- Fix buffer overread in media info string parsing from malformed packets
- Fix race condition in `carlinkit_version()` on first call
- Fix undefined behavior when joining heartbeat thread that failed to create
- Fix multitouch sending wrong wire type (`TOUCH` instead of `MULTITOUCH`)
- Fix `carlinkit_send_audio()` ignoring the `sample_rate` parameter
- Fix short USB header reads treated as protocol errors instead of retrying
- Fix non-atomic access to global log level from multiple threads

### Performance

- Eliminate per-message `malloc`/`free` in `carlinkit_send_message()` by reusing a send buffer
- Replace per-NAL-unit `memmove` with offset tracking in the H.264 parser
- Remove unused 16 MB ring buffer allocation from context
- Move timestamp formatting outside the log mutex for the default logger

### Improvements

- Add bounded message queue (max 256) to prevent unbounded memory growth in sync mode
- Use `strndup` for media strings to avoid reading past unterminated payloads

## 0.1.0

- Initial release
