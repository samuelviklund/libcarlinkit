# libcarlinkit — TODO

Open work. Finished work is in `CHANGELOG.md`.

Status legend: `[ ]` open · `[~]` in progress · `[x]` done

---

## 0.8.2

- [x] `carlinkit_connect` returned `CARLINKIT_OK` when cancelled after the
      dongle was found. `reset_and_reopen` now checks for cancellation before
      it publishes the handle; regression test `disconnect_cancels_connect`.
- [x] The clang-format CI job failed on the logging macros in
      `src/internal.h`, which clang-format 21 (CI) and 23 (local) wrapped
      differently. The macros no longer wrap.
- [x] Git tags: `v0.5.3` to `v0.8.2` are tagged and pushed.

---

## 0.9.x

### Startup without a phone

- [x] With the defaults, `carlinkit_start` waits 6 × 8 s for a phone and
      resets the dongle 5 times in between, so it blocks for about a minute
      when no phone is near, which is the normal case for a head unit. The
      number of resets is now `phone_retries` in `struct carlinkit_config`
      (0.9.0).

### Sync queue

- [x] A full queue (`src/queue.c`, 256 messages) drops its oldest video or
      audio message first, so notifications are kept. When it only holds
      notifications, new video and audio is dropped and a new notification
      replaces the oldest.

### Testing

- [x] libFuzzer harnesses over `carlinkit_process_message` and `json_get_*`
      in `tests/fuzz`, run under ASan and UBSan.
- [x] Run the fuzzers in CI, for a minute each.
- [x] Start the message fuzzer from examples: `tests/fuzz/corpus/process`
      has one made-up input for each kind of message. Three runs of 20 s
      with and without them reached 356, 361 and 360 coverage points against
      341, 354 and 361. The same for the JSON fuzzer made no difference, so
      it has none.
- [x] Replay recorded sessions in the tests. `carlinkit_record` writes what
      the dongle and the library send in a real session, and `test_replay.c`
      feeds what the dongle sent through the fake USB and checks the
      callbacks and what the library writes. Real recordings stay out of
      the repository: the test replays those in the directory that
      `CARLINKIT_RECORDINGS` names, and a made-up one in every run.
- [ ] Replay follows a session in which the phone connects during the
      first wait, also when that wait is extended for a phone on wireless,
      as in a real recording of one. Recordings of a wireless pairing or
      a failed pairing need the replay to keep the recorded timing and to
      follow the library through a reset of the dongle. To be worked out
      against a real recording of one, which there is none of yet.
- [x] `carlinkit_record` also writes what the application was told, and
      the replay compares that in order, so a volume change that is lost or
      two audio commands that change places are noticed.
- [x] The replay reads the whole recording before it compares, so an event
      too many at the end fails it.
- [x] Fuzz the reader's framing and resync: `tests/fuzz/fuzz_framing.c` runs
      the reader's own loop over transfers taken from the input.
- [x] ARM CI job: the tests run on a 64-bit ARM runner. A 32-bit build is
      still not tested anywhere.
- [x] Malformed-payload tests for truncated `PLUGGED`, `COMMAND` and
      `MEDIA` messages (video and audio are covered).
- [x] Check the bytes that `carlinkit_send_touch` writes; `test_touch.c`
      only tests `normalize_coord`.
- [x] Replace the tautological `json_get_string_no_closing_quote` test in
      `test_json.c`, which asserts nothing.
- [x] Threaded producer/consumer test on the queue.
- [~] `lifecycle_tests` took 54 s and takes 32 s since the tests build the
      library with a shorter wait after the reset. What is left is spread
      over tests that wait out a timeout of their own.

### Documentation

- [x] README: document the `wireless` field, the sync API, hotplug, and the
      `CARLINKIT_SANITIZE` and `BUILD_TESTS` options, and list what has been
      tested on hardware.

---

## Before 1.0

- [ ] Media info was worked out from Spotify on CarPlay only. Check other
      applications and Android Auto, in particular that `MediaLyrics` sent
      together with the artist is always the title and never a line of
      lyrics.
- [ ] A phone plugged in after start was accepted 5 times out of 5 with
      `phone_retries = 0`, all within two minutes of starting. Test longer
      waits (20 minutes) and unplugging and replugging within a session.
- [x] The dongle took 10.7 s to return after the reset in one run, against a
      default `connect_ms` of 10000. The default is now 30000.
- [x] Report the dongle's volume messages (ducking) to the application
      through `on_audio_volume`. Seen on hardware: media to 0.2 over 0.5 s
      before a navigation prompt, back to 1.0 after it.
- [ ] Test the microphone in a phone call.
- [x] `carlinkit_send_multitouch()` accepts a finger going down or lifting
      in the same message as others. Tested: a pinch sent that way zoomed
      Google Maps like one sent a finger at a time, so nothing is refused.
- [x] Message 0x14 goes from the host to the dongle and the tested dongle was
      not seen to send it, so the library no longer reports it as the
      manufacturer.
- [ ] Test repeated reconnects, prolonged streaming and suspend/resume on
      physical dongles. Record dongle models, firmware, phone platforms and
      results, and publish them.
- [x] ABI policy: one SONAME per minor release while 0.x, and
      `SameMinorVersion` in the version file. Decide the policy for 1.0.
- [ ] Wireless CarPlay worked with a known phone and with pairing a new
      one, with and without retries. The dongle gives up an attempt after
      about 32 s, also while the phone shows its pairing code. Plugging
      the cable in during a wireless session showed nothing on USB. Not
      tried: a wired session whose cable is pulled.
- [ ] Wireless messages seen from the dongle: 0x12 is the paired-device
      list (address and name per line), 0x23 the address of the phone being
      tried, 0x24 the address of the phone that connected, 0x25 the end of
      an attempt, 0x26 unknown (empty, during init). Decide whether to
      report the list and the addresses to the application. Test with two
      paired phones in range first, to see how the dongle chooses.
- [x] Navigation data (turn-by-turn) from the dongle: looked into, and the
      tested dongle does not send it. See `docs/protocol.md`.
- [x] Changes of state are told in the order they happened (0.18.2). The
      order in the sync queue rests on the same lock and has no test of
      its own: a test cannot hold a push to the queue.
- [x] Hotplug events around the reset in `carlinkit_connect()` (0.19.1,
      0.20.1). The reset's events are told from others by the device they
      are about, whenever they are handled, and other events are reported
      in order. Checked on the dongle: a connect from the callback gives
      one report, a dongle pulled during the reset is reported as gone
      when the connect has given up, and the idle dongle's own restarts
      are each reported as gone and back, with a new address every time.
- [x] A reset right after a close does not restart the dongle, which then
      does not announce its phone (0.19.2): `carlinkit_connect()` waits
      out a second after a close. Found with an endurance run.
- [x] `carlinkit_start()` after `carlinkit_stop()` on the same connection
      waited `phone_ready_ms` for a phone that does not come before it
      reset the dongle. It resets at once (0.19.3). Not tried with a
      phone on wireless.
- [ ] An application that exits and starts again within a second resets
      the dongle too soon, as the time of the close is not known to the
      new process. The retry in `carlinkit_start()` catches it.

### What the dongle says about itself and its phones

- [x] A JSON reader that takes a length and follows objects and arrays,
      `src/json.c`. Media information is read with it.
- [x] Read the settings (0x19) that the dongle sends with it, and the
      paired list (0x12), which is not JSON but an address and a name on
      each line. The kinds of values were read from a wired CarPlay
      session on hardware.
- [x] Keep what is read in three parts that live differently, in
      `src/info.c`: the dongle (for one USB connection), the paired phones,
      and the phone that is connected (until it leaves, is replaced or the
      dongle is reset). A key that is missing changes nothing. 0x02 and
      0x04 still decide whether a phone is there.
- [ ] An empty `DevList` changes nothing, since it may be a list that was
      not filled in. See what the dongle sends when no phone is paired.
- [ ] A phone on a cable has no address, so one that replaces another is
      only noticed by the 0x04 in between. On wireless the address tells
      them apart, which is not tested on hardware.
- [x] Report the fields that were seen on hardware to the application,
      through the callbacks and the sync queue: `on_dongle_info` with more
      fields, `on_phone_info` and `on_paired_phones` (0.18.0). The public
      structs grew, which the new minor version allows.
- [x] Show the box type, the product type, the hardware version and the
      WiFi channel in `carlinkit_dongle_info`.
- [x] What the dongle sends when a session is stopped and started again
      without a reset, seen on hardware: all it says about itself and the
      list of phones again, but no 0x02, and in 12 s no video, audio or
      media information. `carlinkit_stop()` now forgets the phone, so the
      next start waits and resets the dongle (0.18.1).
- [x] All three parts were seen on hardware through
      `carlinkit_dongle_info`, with a CarPlay phone on a cable.
- [x] A phone on wireless has an address and a name in `on_phone_info`,
      seen on hardware, and 0x02 has a second u32 of 1 for it, which is
      reported as `link` (0.20.0).
- [x] Tests with the messages of the made-up recording: 0x02 does not
      clear a link type that came before it, and a 0x19 with an empty
      `DevList` does not empty the list that 0x12 gave.
- [x] A phone of a kind that is not supported was reported as
      `CARLINKIT_PHONE_NONE`, which looks like a phone that left. It is
      `CARLINKIT_PHONE_OTHER` now (0.19.0). No such phone has been tried.

---

## Backlog / Low

- [x] `.clang-tidy` (`clang-analyzer-*`, `bugprone-*`, `concurrency-*`)
      and `CMAKE_EXPORT_COMPILE_COMMANDS`. The file lists the checks that
      are left out and why; with it `clang-tidy -p build src/*.c` is clean.
      The examples and the tests have a shorter list of their own and are
      clean under that. None of it is run in CI.
- [x] `-Wconversion` and `-Wsign-conversion` are on for the library. The
      tests and the examples are built without them.
- [x] Clang with `-Wpedantic` warns about `##__VA_ARGS__` in the logging
      macros (`-Wgnu-zero-variadic-macro-arguments`).
- [~] `carlinkit_strerror` no longer assumes the GNU `strerror_r`: it takes
      whichever kind the C library declares. Not built against musl yet.
- [x] `json_get_string` and `json_get_int` had no length bound and found a
      key in an object inside the one that was asked about. The reader in
      `src/json.c` replaces them.
- [x] CHANGELOG says "20 tests" where 19 are listed; stale "0.4.0" comment
      in `test_errors.c`.
