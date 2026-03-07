# Changelog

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
