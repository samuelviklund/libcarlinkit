# libcarlinkit — TODO

Roadmap derived from the v0.5.2 architecture review. Bracketed IDs (`H`/`M`/`L`)
reference the finding severities from that review.

Status legend: `[ ]` open · `[~]` in progress · `[x]` done

---

## Phase 1 — Quick wins ✅ shipped in 0.5.3

Implemented in the working tree: clean build, 87/87 tests pass, exported symbols
69 → 33 (public API only).

- [x] **Q1 — Enforce symbol visibility** `[M1]`
  Added `C_VISIBILITY_PRESET hidden` + `VISIBILITY_INLINES_HIDDEN ON` to the
  shared target, plus a non-installed static twin (`carlinkit_testlib`, built
  with default visibility) that the tests link so they still reach internal
  symbols. Verified with `nm`: only the 33 public functions are exported.

- [x] **Q2 — Fix integer-overflow OOB read in `carlinkit_process_video`** `[H2]`
  `src/reader.c` now uses the overflow-safe `video_len > len - sizeof(*vhdr)`.

- [x] **Q3 — Pin libusb + fix static-consumer export** `[M5]`
  `CMakeLists.txt` pins `libusb-1.0>=1.0.16`; `carlinkit.pc.in` carries the same
  `Requires.private` constraint; `carlinkitConfig.cmake.in` resolves libusb via
  `find_dependency` for static consumers (guarded by `BUILD_SHARED_LIBS`).

- [~] **Q4 — Release hygiene** `[L8]`
  - ✓ Added copyright holder (Samuel Viklund) to `LICENSE` and the public header.
  - ☐ Git tags — commands provided; **user to run** (creates shareable refs).

- [x] **Q5 — Dead code + torn read** `[L3, L5]`
  `carlinkit_send_audio` volume simplified to `ahdr.volume = 0.0f;`
  (behavior-preserving); `carlinkit_get_stats` reads `start_time_ms` once under
  `fps_lock`.

- [x] **Q6 — `carlinkit_start` return code** `[M4]` (Soft)
  Returns `CARLINKIT_ERR_NOT_CONNECTED` when not streaming after retries; a
  running stream with no phone yet still returns `CARLINKIT_OK`.

---

## Phase 2 — CI + sanitizers (highest-leverage) `[H1]`

- [ ] Add GitHub Actions: configure + build + `ctest`.
- [ ] Matrix with `-fsanitize=address,undefined` **and** `-fsanitize=thread`
      (directly targets the race/UAF class that dominates the git history).
- [ ] Add a `clang-format --dry-run -Werror` check.

---

## Phase 3 — Testability & fuzzing `[H1, L1, L2]`

- [ ] Introduce a USB transport seam (function-pointer vtable or weak libusb
      stubs) so the reader thread, framing loop, lifecycle, and send path become
      unit-testable (root blocker for ~60% of the code).
- [ ] libFuzzer harness over `carlinkit_process_message` (+ `json_get_*`), run
      under ASan.
- [ ] Add malformed-payload tests (truncated `PLUGGED`/`COMMAND`/`MEDIA`).
- [ ] Make `test_touch.c` call the real `carlinkit_send_touch` (needs the seam);
      replace the tautological `test_json.c:63-73`.
- [ ] Concurrency tests: threaded producer/consumer on the queue; start/stop
      teardown races.

---

## Phase 4 — Correctness refactors `[M2, M3]`

- [ ] Decouple thread-liveness from connection state: on reader/heartbeat
      self-exit, clear the running flag / set a terminal state so `get_state()`
      and `carlinkit_start()` don't report stale `STREAMING`/`BUSY`.
      Document that `stop`/`disconnect` must not be called from `on_disconnect`
      (runs on the reader thread → `pthread_join(self)`).
- [ ] Separate control messages from high-rate media in sync mode, or exempt
      control messages from drop-oldest, so a video flood can't evict
      `DISCONNECT`/`PHONE`/`STATE`.

---

## Phase 5 — ABI, docs, polish `[M6, L9]`

- [ ] ABI policy: bump SONAME per minor while 0.x, or freeze public structs +
      add reserved padding (`SameMinorVersion` in the version file).
- [ ] Add `.clang-tidy` (`clang-analyzer-*`, `bugprone-*`, `concurrency-*`);
      enable `CMAKE_EXPORT_COMPILE_COMMANDS`.
- [ ] README: document the `wireless` field and the sync API; add an
      input-sending example.
- [ ] Consider `-Wconversion`/`-Wsign-conversion` given the wire byte-math.

---

## Backlog / Low

- [x] `[L4]` Touch coord `x * 10000` can overflow `uint32_t`; compute in 64-bit.
- [ ] `[L6]` `carlinkit_strerror` errno path assumes GNU `strerror_r` (breaks on
      musl); rarely hit.
- [ ] `[L7]` `json_get_string`: no internal length bound + substring key match;
      safe only because callers null-terminate.
- [ ] `[L9]` CHANGELOG "20 tests" vs commit "21"; `test_errors.c:47` stale
      "0.4.0" comment.
