# Protocol

What libcarlinkit sends to a Carlinkit dongle and what it makes of the answers.
This describes the library, not the whole protocol: a dongle understands more
than is listed here.

Each entry says how far it is known to be right:

- **hw**: seen working on hardware, see [Tested hardware](#tested-hardware)
- **app**: the dongle's own Android application (AutoKit 2025.03.19) does the
  same
- **host**: taken from another open host, mostly
  [node-CarPlay](https://github.com/rhysmorgan134/node-CarPlay), and not
  checked further

No label means that the library does this and nothing more is known.

Two limits of the labels:

- In the start sequence, **hw** says that a start with this step in it
  worked, not that the step was shown to matter.
- The application is packed. **app** rests on a decrypted copy of its code
  [published by others](https://github.com/lvalen91/CPC200-CCPA_resources),
  read with a decompiler. That copy was not checked against the application
  itself.

A protocol change is not finished until this file is updated.

`carlinkit_record` in `examples` writes the messages of a session to a file.

## Tested hardware

| Dongle | USB ID | Firmware | Phone |
| --- | --- | --- | --- |
| CPC200-AutoKit (sold as CCPW) | 1314:1520 | 2023.10.11.1035CAY | iPhone 16 Pro, iOS 27 |

Everything marked **hw** was seen with this dongle and phone, on CarPlay.
Android Auto has not been run at all.

## USB

The library opens the first device with vendor ID 0x1314 and a product ID from
0x1520 to 0x152F, and uses its first interface with a bulk IN and a bulk OUT
endpoint; both endpoints are of the same interface. `carlinkit_connect()`
resets the device and opens it again before anything is sent.

## Messages

Every message is a 16-byte header, followed by a payload if the length is not
zero. All integers are little-endian.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 4 | magic, 0x55AA55AA |
| 4 | 4 | length of the payload |
| 8 | 4 | type |
| 12 | 4 | type with every bit inverted |

The library accepts 0x55BB55BB as magic too, which other hosts use for
encrypted messages, but it does not decrypt: it leaves such a message out,
with or without a payload, counts it as a protocol error and reads on. The
trace callback still gets it. A header with another magic, a
type that does not match its inverse or a length over 16 MiB is not a header,
and the reader looks for the next magic byte by byte. It gives up the
connection after skipping more than 1 MiB.

## Start sequence

`carlinkit_start()` starts the heartbeat and the reader, and then sends, in this
order:

| # | Message | Content | Known |
| --- | --- | --- | --- |
| 1 | file `/tmp/screen_dpi` | u32, `config.screen_dpi` | hw, app |
| 2 | Open (0x01) | see below | hw |
| 3 | file `/tmp/night_mode` | u32, 0 day or 1 night | app |
| 4 | file `/tmp/hand_drive_mode` | u32, 0 left or 1 right | hw |
| 5 | file `/tmp/charge_mode` | u32, always 1 | host |
| 6 | Bluetooth name (0x0D) | `config.bt_name` if set: 1 to 15 bytes, no terminator | hw, app |
| 7 | WiFi name (0x0E) | `config.wifi_name` if set: 1 to 15 bytes, no terminator | hw, app |
| 8 | file `/etc/box_name` | `config.box_name` or `CarlinKit`: at most 16 bytes, no terminator | hw, app |
| 9 | files for the icon | only if `config.oem_icon` is set, see below | hw |
| 10 | Settings (0x19) | JSON, see below | hw, app |
| 11 | Command 1000 | only if `config.wireless` | hw |
| 12 | Command 25 | 5 GHz WiFi, only if `config.wireless` | hw, app |
| 13 | Command 7 | the microphone is the host's | hw, app |
| 14 | Command 23 | audio transfer off, as node-CarPlay names it | hw, app |
| 15 | Command 1002 | one second later, only if `config.wireless` | hw, app |

Only steps 1 and 2 stop the start when they cannot be sent. A later one is
logged and left out, though a write that the dongle took only part of, or a
lost connection, still ends the start. Heartbeats may fall between the steps.

Differences from the dongle's own application:

- It never writes `/tmp/hand_drive_mode`. It puts `"drivePosition"` (0 left,
  1 right) into the settings JSON. Tested: either one alone moves the dock.
- With night mode it also sends command 16 (night) or 17 (day).
- Its default for `/tmp/charge_mode` is 0.
- Before the icon it sends 0x14 with two u32, the id of a car brand and 0. The
  library does not send 0x14. The tested dongle was not seen to send one
  either: other hosts can read a 0x14 that arrives, the application cannot.
- Its settings JSON also has `"HiCarConnectMode"`, `"GNSSCapability":7`,
  `"DashboardInfo":1` and `"UseBTPhone"` (0 or 1). The library sends none of
  them.

Night mode and the charge mode are not tested.

### Open (0x01)

Seven u32: width, height, frames per second, 5 (H.264), 49152 (largest
packet), 2 and 2. The frames per second are the most the phone sends, see
[What the tested dongle does](#what-the-tested-dongle-does). The meaning of the last two comes from node-CarPlay
(`iBoxVersion` and `phoneWorkMode`); `/etc/box_version` in firmware
2023.10.11.1035 holds a u32 of 2 as well. The dongle answers with an Open of
its own, which the library only logs.

### Files (0x99)

| Size | Field |
| --- | --- |
| 4 | length of the path, with its terminating NUL |
| n | path, NUL-terminated |
| 4 | length of the content |
| m | content |

The icon, when set, goes to `/etc/icon_120x120.png`, `/etc/icon_180x180.png` and
`/etc/icon_256x256.png` unchanged, followed by `/etc/airplay.conf` with the lines
`oemIconVisible = 1`, `name = <box name>`, `oemIconPath = /etc/oem_icon.png` and,
with a label, `oemIconLabel = <label>`. Every line ends in a newline and the
file in a NUL.

The library never writes `/etc/oem_icon.png`, the path it names in
`airplay.conf`. In an unpacked copy of firmware 2023.10.11.1035 that is a file
of its own, 256 by 256, and the three `icon_` names are links to one image of
120 by 120, `/etc/boa/images/carlogo.png`. What the dongle does with an icon
it is sent is not known.

### Settings (0x19)

JSON text without a terminator:

```json
{"mediaDelay":300,"syncTime":1798600000,"androidAutoSizeW":800,"androidAutoSizeH":480}
```

`syncTime` is the time in seconds, the two sizes are the display's. The
dongle's own application sends these four and more.

### Heartbeat (0xAA)

A header alone, every `timeouts.heartbeat_ms` (2000 by default), or never if
that is 0. **hw, app**

## Sent after the start

| Message | Function | Payload | Known |
| --- | --- | --- | --- |
| Touch (0x05) | `carlinkit_send_touch` | 4 u32: action 14 down, 15 move, 16 up; x and y in 0 to 10000 of the display; 0 | hw, app |
| Multi-touch (0x17) | `carlinkit_send_multitouch` | 16 bytes a point, see below | hw, app |
| Audio (0x07) | `carlinkit_send_audio` | microphone, see below | hw at 16 kHz |
| Command (0x08) | `carlinkit_send_command`; `carlinkit_request_siri` sends 5 | u32, see [Commands](#commands) | hw, app |
| file `/tmp/night_mode` | `carlinkit_set_night_mode` | u32, 0 or 1 | app |
| 0x0F | `carlinkit_disconnect_phone` | none | host |

### Multi-touch (0x17)

One point after another with no count before them, at most 5:

| Size | Field |
| --- | --- |
| 4 | x as a float, 0.0 to 1.0 of the display width |
| 4 | y as a float, 0.0 to 1.0 of the display height |
| 4 | action: 0 up, 1 down, 2 move |
| 4 | number of the finger, from 0 |

The dongle's own application sends a finger that goes down or lifts in a
message of its own, and for a move one message with every finger that is
down, all with action 2. The library takes any mix of actions, but refuses two
points with the same finger number. Sent as the application does, a pinch
zooms in Google Maps and a twist turns the map in Apple Maps. A pinch zoomed
Google Maps just the same with both fingers going down in one message and
lifting in one, and with the second finger going down, and lifting, in a
message where the first one moves. Apple Maps did not zoom on a pinch (iOS
27). The dongle's application uses this message for HiCar phones only, and
the single touch above for CarPlay.

### Microphone (0x07)

The audio message with a 12-byte header and 16-bit PCM after it:

| Size | Field |
| --- | --- |
| 4 | format: 3 for 8 kHz mono, 5 for 16 kHz mono, 6 for 24 kHz mono, 1 for 44.1 kHz stereo, 4 for 48 kHz stereo |
| 4 | volume as a float, always 0.0 |
| 4 | 3 |

Siri understood speech sent at 16 kHz. The other rates and a phone call have
not been tried.

## Received

| Type | Meaning | What the library does | Known |
| --- | --- | --- | --- |
| 0x01 | the dongle's Open: the seven u32 the library sent, back unchanged | logs it | hw |
| 0x02 | a phone is there: u32 3 for CarPlay, 5 for Android Auto | `on_phone`; another value is reported as `CARLINKIT_PHONE_OTHER`, and ends the wait for a phone all the same. A phone on a cable came with the u32 alone, one on wireless with a second u32 of 1, which `on_phone_info` reports as `link`; node-CarPlay calls it `wifi`. Other hosts list 1 and 4 for screen mirroring, 6 for HiCar and 7 for ICCOA, none of which was seen | hw for 3, on a cable and on wireless |
| 0x03 | phase, a u32: 8 arrived once CarPlay was up | logs it | hw |
| 0x04 | the phone is gone | `on_phone` with none; forgets what 0x19 said about the phone | hw |
| 0x06 | video | `on_video`, see below | hw |
| 0x07 | audio | `on_audio`, `on_audio_command`, `on_audio_volume`, see below | hw |
| 0x08 | command | `on_command`, or `on_request_host_ui` for 3 | hw |
| 0x0A | the dongle's Bluetooth address, text; the tested dongle did not send it on a cable or on wireless | `on_dongle_info` | host |
| 0x0D | the dongle's Bluetooth name, text | `on_dongle_info` | hw |
| 0x0E | the dongle's WiFi name, text | `on_dongle_info` | hw |
| 0x12 | the phones the dongle is paired with, see below | `on_paired_phones`; logs how many | hw |
| 0x19 | JSON from the dongle, see below | `on_dongle_info`, `on_paired_phones`, `on_phone_info`, see below | hw |
| 0x23 | a wireless attempt begins; the phone's address | keeps waiting for the phone | hw |
| 0x24 | Bluetooth is up; the phone's address | keeps waiting for the phone | hw |
| 0x25 | the wireless attempt ended, no payload | stops the longer wait | hw |
| 0x2A | media information | `on_media`, `on_album_cover`, see below | hw |
| 0xCC | firmware version, text | `on_dongle_info` | hw |

Any other type is logged at debug level with the start of its payload. 0x26
arrives empty during the start; see [Open questions](#open-questions).

The tested dongle sends 0x19 three times in a wired session. During the start
it describes itself: `uuid`, `MFD`, `boxType`, `OemName`, `productType`,
`HiCar`, `hwVersion`, `WiFiChannel`, `CusCode`, `ChannelList` and `DevList`,
the phones it is paired with, each with `id` (its Bluetooth address), `type`,
`name` and `index`. With a phone it sends `MDLinkType`, `MDModel`,
`MDOSVersion`, `MDLinkVersion`, `btMacAddr`, `btName` and `cpuTemp`, first
with only the link type filled in and again when the phone is known. The
first of the two comes right before 0x02.

`WiFiChannel`, `HiCar` and `cpuTemp` are numbers and the rest are strings,
`index` too, which holds a digit. `DevList` is laid out over several lines
with tabs. A phone on a cable has an empty `btMacAddr` and an empty `btName`,
and in the first message about it `MDModel`, `MDOSVersion` and
`MDLinkVersion` are empty as well.

0x12 is text: a line for each phone, its address of 17 characters with its
name right after it, and a zero byte after the last line. It held the same
phones as `DevList`, in the opposite order.

The library keeps `boxType`, `productType`, `hwVersion` and `WiFiChannel`
until the connection to the dongle ends, and with them the list of phones,
which a 0x12 or a `DevList` with phones in it replaces. An empty `DevList`
changes nothing. Of the phone that is connected it keeps `MDLinkType`,
`MDModel`, `MDOSVersion`, `btMacAddr` and `btName`, until 0x04 or until a
0x19 names another address. A key that is missing leaves what was known, and
an empty string clears it.

After a 0x19 the application is told each part that the message had a key of:
the dongle through `on_dongle_info`, the list through `on_paired_phones`
when it was replaced, and the phone through `on_phone_info`. A 0x12 is told
through `on_paired_phones` as well, so the list comes twice at the start.

After a name was set with 0x0D or 0x0E, the dongle sends the same type back
with the new name.

### Video (0x06)

Five u32 (width, height, flags, length of the data, unknown), then H.264 with
start codes. If the length is larger than what arrived, the library takes what
arrived.

### Audio (0x07)

The 12-byte header of the microphone message, where the format also has 2 for
44.1 kHz stereo and 7 for 16 kHz stereo, and the third field is the stream:
1 media, 2 navigation, 3 Siri, 4 phone call. What follows decides the meaning:

| After the header | Meaning |
| --- | --- |
| nothing | ignored |
| 1 byte | a stream command, 1 to 13: `enum carlinkit_audio_command`; another value is ignored |
| 4 bytes | set the volume of the stream to the header's volume, over this many seconds (float) |
| anything else | 16-bit PCM |

Seen: media turned down to 0.2 over 0.5 s before a navigation prompt and back
to 1.0 after it; Siri start and stop. Phone calls have not been tried.

### Media (0x2A)

A u32 and then, for 1, NUL-terminated JSON with any of `MediaSongName`, `MediaArtistName`, `MediaAlbumName`, `MediaAPPName`, `MediaSongDuration`, `MediaSongPlayTime`, `MediaPlayStatus` (1 is playing) and `MediaLyrics`,
or, for 3, the album cover as an image file. A message carries only what
changed, so the library keeps the rest.

One case is not a plain merge. When the track changes, the title can come as
`MediaLyrics`, together with the artist and without `MediaSongName`. The
library then takes the lyrics as the title, if they are not empty and differ
from it, and forgets the album unless the message has one. `MediaLyrics`
without the artist changes nothing.

All of this was worked out with Spotify only.

## Commands

Type 0x08 with one u32, in both directions.

Sent by the application or the library:

| Value | Name | Known |
| --- | --- | --- |
| 5, 6 | Siri button down, up | host |
| 7 | use the host's microphone | hw, app |
| 12 | ask for a key frame | hw |
| 23 | audio transfer off | hw, app |
| 25 | 5 GHz WiFi | hw, app |
| 100 to 103 | left, right, up, down | hw |
| 104, 105 | select down, up | hw |
| 106 | back | hw |
| 200 | home | hw |
| 201, 202 | play, pause | host |
| 203 | play or pause | hw |
| 204, 205 | next, previous | host |
| 300, 301 | accept, reject a call | host |
| 1000 | sent at a wireless start; the dongle sends it too | hw |
| 1002 | connect to a known phone | hw, app |

Received:

| Value | Meaning | Known |
| --- | --- | --- |
| 3 | the user chose the car's icon: show the host's own screen | host |
| 4 | about two seconds after a phone on a cable connects, with 20 more bytes: the phone's Bluetooth address as text, then zeros. The library reads the u32 only | hw |
| 7, 1000, 1001 | sent by the dongle during the start | hw |
| 1003 | looking for a phone | hw |
| 1004 | found one; also arrives when nothing connects | hw |
| 1005, 1006 | found none, could not connect | host |
| 1007, 1008 | Bluetooth connected, disconnected | hw |
| 1009, 1010 | WiFi connected, disconnected | hw |

Known from other hosts, and neither sent nor read by the library:

| Value | Name |
| --- | --- |
| 1, 2 | start, stop recording from the microphone |
| 15 | use the dongle's microphone |
| 16, 17 | night mode on, off |
| 22 | audio transfer on |
| 24 | 2.4 GHz WiFi |
| 500, 501 | ask for, give up the video focus |
| 1001 | automatic connection |
| 1011, 1012 | Bluetooth pairing, WiFi pairing |

The message types 0x15, to close the dongle, and 0x18, a link for HiCar, are
known the same way.

The wireless steps come in no fixed order, 1009 is sometimes missing, and 1008
is normal once WiFi has taken over. Rely on 0x02 for the phone.

## What the tested dongle does

- **Reset.** The reset in `carlinkit_connect()` took 0.3 to 4 s without a phone
  and 10.4 to 11.3 s with one attached (three runs). After being plugged in,
  the dongle takes 11 to 20 s to appear on USB.
- **Waiting for a phone.** With no phone after `timeouts.phone_ready_ms`,
  `carlinkit_start()` resets the dongle and starts again, `phone_retries` times.
  A wireless attempt in progress (0x23 or 0x24 without 0x25) extends the wait
  by up to 30 s, because a reset then makes the phone report a failure.
- **A reset right after a close.** A reset that comes within a second of the
  host closing the dongle after a session does not restart it: it stays on
  the bus, is open again 0.9 s later and never announces the phone, 0 times
  out of 12, also when the host then waits 30 s. In most sessions started
  that way one write of the start sequence timed out. A reset one second or
  more after the close makes the dongle leave the bus and return 3 to 11 s
  later, and the phone is announced 4 s after that, 17 times out of 17 with
  waits of 1 to 10 s. `carlinkit_connect()` therefore waits out that second.
- **Starting again without a reset.** After `carlinkit_stop()` and a second
  `carlinkit_start()` the dongle answered the start sequence as the first
  time, with its names, the list of phones, the firmware version and its
  self-description, all within 0.1 s. It did not send 0x02 for the phone that
  was still attached, and in 12 s no video, audio or media information (one
  run, CarPlay on a cable). The library therefore forgets the phone at a stop,
  and the next start resets the dongle to get it back. It does so before
  it waits for a phone: in 8 starts that waited 8 s first, the phone never
  came without the reset.
- **A wireless session.** In one recorded start 0x23 came after 1.5 s, 0x24
  after 7.1 s, 0x02 with its second u32 after 9.3 s, the first video after
  12.2 s and 0x25 after 13.7 s. 0x19 told of the phone three times, with its
  Bluetooth address and name from the first, at 7.1 s and so before 0x02,
  and its model and system version in the third. Of the commands 1003,
  1001, 1007 and 1004 came before 0x02 and 1008 after it, and 1009 not at
  all. Plugging the phone's cable into the dongle during the session, and
  pulling it again, showed nothing on USB: no 0x04, no second 0x02, and
  video without a gap.
- **Wireless.** A phone the dongle knows connected 3.6 to 4.8 s after the
  start. The dongle gives up an attempt after about 32 s. A new phone is
  paired from the phone's Bluetooth settings; no PIN reached the host.
- **Names.** The dongle stores the Bluetooth and the WiFi name it is given. A
  paired phone kept connecting after either changed. Under Settings, General,
  CarPlay the phone shows the box name for a phone on a cable and the
  Bluetooth name for a wireless one.
- **Frame rate.** The phone sends a frame only when the picture changes, so
  none arrive from a home screen on which nothing moves. While a map was
  dragged, 29 to 31 frames a second arrived with 30 asked for in Open, and 55
  to 58 with 60, about 2 MB a second at 800 by 480. With 120 asked for the
  dongle started as usual and still sent no more than 61.
- **Touch rate.** Moves of a single touch (0x05), sent while dragging a map
  with 60 frames a second asked for:

  | Moves a second | What happened |
  | --- | --- |
  | 58, 108 | nothing unusual; all the writes of a second took 1 to 3 ms |
  | 235 | nothing seen in the numbers; the writes took 6 ms |
  | 300 | the map kept moving after the touch had ended; the writes took 7 to 9 ms |
  | 460 | it kept moving for much longer; the writes took 15 to 32 ms |
  | 570 to 840 | the map followed sluggishly; the writes took 80 to 290 ms, and after four seconds one timed out and the video stopped |

  So the phone falls behind before the writes slow down.
- **Driving side.** With 1 in `/tmp/hand_drive_mode` the CarPlay dock is on
  the right of the picture, with 0 on the left. `"drivePosition":1` in the
  settings of the start sequence does the same without the file. A settings
  message with only `drivePosition`, sent while CarPlay ran, changed nothing.
- **Charging.** The phone called the dongle a slow charger while CarPlay ran
  over the cable, with 0, 1 or 2 in `/tmp/charge_mode`, and stopped saying so
  when the host closed the connection.
- **Navigation data.** Other models are reported to send turn-by-turn data
  as JSON in a Media message (0x2A) with 200 as its u32, once
  `"DashboardInfo"` in the settings has 4 set. The tested dongle did not:
  with `"DashboardInfo":7` and a route active in Maps, the same messages
  arrived as without the key, before and after the dongle was unplugged.
  The dashboard view of CarPlay appears without the key. The dongle's own
  log says why: it reports an error for the value of `"DashboardInfo"`, and
  of the messages a phone can send an accessory it then asks the phone for
  the language, the time and what is playing, and for nothing about a route.
  Only 7 was tried; the dongle's own application sends 1.
- **Without a host.** A dongle that is powered and that no host talks to
  resets its USB side over and over. Its log shows it waiting 10 s and then
  resetting, 148 times in a row and 12.9 s apart. This is what a hotplug
  callback sees as a disconnect and a connect.
- **Command 23.** The dongle's log names the commands it is sent. It has a
  name for 7 and none for 23, which it logs as unknown, so 23 may do nothing
  on this firmware.
- **The dongle's log.** Its web page, at 192.168.50.2 on its own WiFi, hands
  out a log of the firmware. It holds the names and addresses of the phones
  it knows and its WiFi password, so it is not for sharing unread.

## Open questions

- Which value of `/tmp/charge_mode` is fast, and whether it has any effect
  while CarPlay runs.
- Whether night mode needs commands 16 and 17 as well as the file.
- What 0x26 is. Published notes on the firmware of the CPC200-CCPA call it
  `Bluetooth_Listen`: the dongle is waiting for a phone on Bluetooth. That
  fits, but nothing ties it to that on the tested dongle.
- How the dongle chooses between two paired phones in range.
- Whether a `DevList` that is empty means that no phone is paired. The tested
  dongle had two and listed both.
- Whether the phone shows the icon that is sent, or only the label, see
  [Files](#files-0x99).
- Whether a host that connects and does not start within 10 s loses the
  dongle to the reset it does [without a host](#what-the-tested-dongle-does).
- Whether another value of `"DashboardInfo"` than 7 is accepted, and whether
  the dongle then asks the phone for the route.
- Everything about Android Auto.
