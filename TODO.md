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
- [ ] Fuzz the reader's framing and resync through the fake USB.
- [ ] ARM CI job, ideally 32-bit, or a test run on the Raspberry Pi.
- [ ] Malformed-payload tests for truncated `PLUGGED`, `COMMAND` and
      `MEDIA` messages (video and audio are covered).
- [x] Check the bytes that `carlinkit_send_touch` writes; `test_touch.c`
      only tests `normalize_coord`.
- [ ] Replace the tautological `json_get_string_no_closing_quote` test in
      `test_json.c`, which asserts nothing.
- [ ] Threaded producer/consumer test on the queue.
- [ ] `lifecycle_tests` takes 36 s; shorten the timeouts it waits for.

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
- [ ] The library reads message 0x14 as text for the manufacturer of the
      dongle information, where node-CarPlay reads two integers, and the
      tested dongle was not seen to send it. Find out what it holds, or stop
      reporting it.
- [ ] Test repeated reconnects, prolonged streaming and suspend/resume on
      physical dongles. Record dongle models, firmware, phone platforms and
      results, and publish them.
- [x] ABI policy: one SONAME per minor release while 0.x, and
      `SameMinorVersion` in the version file. Decide the policy for 1.0.
- [ ] Wireless CarPlay worked with a known phone and with pairing a new
      one, with and without retries. The dongle gives up an attempt after
      about 32 s, also while the phone shows its pairing code. Test going
      between cable and wireless within a session.
- [ ] Wireless messages seen from the dongle: 0x12 is the paired-device
      list (address and name per line), 0x23 the address of the phone being
      tried, 0x24 the address of the phone that connected, 0x25 the end of
      an attempt, 0x26 unknown (empty, during init). Decide whether to
      report the list and the addresses to the application. Test with two
      paired phones in range first, to see how the dongle chooses.

---

## Backlog / Low

- [ ] `.clang-tidy` (`clang-analyzer-*`, `bugprone-*`, `concurrency-*`)
      and `CMAKE_EXPORT_COMPILE_COMMANDS`.
- [ ] Consider `-Wconversion`/`-Wsign-conversion` given the wire byte-math.
- [ ] Clang with `-Wpedantic` warns about `##__VA_ARGS__` in the logging
      macros (`-Wgnu-zero-variadic-macro-arguments`).
- [ ] `carlinkit_strerror` errno path assumes GNU `strerror_r`
      (breaks on musl); rarely hit.
- [ ] `json_get_string`: no internal length bound, and it matches the
      key anywhere in the text, also inside a string value; safe only because
      callers null-terminate.
- [ ] CHANGELOG says "20 tests" where 19 are listed and the commit
      says 21; stale "0.4.0" comment at `test_errors.c:47`.
