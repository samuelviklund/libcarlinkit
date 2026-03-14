/* SPDX-License-Identifier: MIT */
/*
 * Reconnection stress test
 *
 * Connects to the dongle, waits for phone pairing, disconnects,
 * and repeats.  The library handles phone connection retries
 * internally via the phone_ready_ms timeout.
 */

#include <stdio.h>
#include <signal.h>
#include <unistd.h>
#include <stdatomic.h>
#include <string.h>

#include <carlinkit/carlinkit.h>

#define TARGET_SUCCESSES 10
#define INTER_CYCLE_MS   1000

static volatile sig_atomic_t g_running = 1;
static atomic_int g_phone_connected;

static void signal_handler(int sig)
{
	(void)sig;
	g_running = 0;
}

static void on_phone(struct carlinkit_ctx *ctx, enum carlinkit_phone_type type,
		     void *user)
{
	(void)ctx;
	(void)user;

	if (type != CARLINKIT_PHONE_NONE)
		atomic_store(&g_phone_connected, 1);
}

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	(void)ctx;
	(void)user;
	(void)reason;
}

/*
 * Run a single connect -> wait-for-phone -> disconnect cycle.
 * Returns 0 on success, -1 on failure.
 */
static int run_cycle(int iteration)
{
	struct carlinkit_config config;
	struct carlinkit_callbacks cb;
	struct carlinkit_ctx *ctx;
	int ret;

	fprintf(stderr, "[%d] connecting...\n", iteration);

	carlinkit_config_init(&config);
	config.display.width = 1280;
	config.display.height = 720;
	config.display.fps = 60;

	ctx = carlinkit_ctx_new(&config);
	if (!ctx) {
		fprintf(stderr, "[%d] FAIL: ctx_new\n", iteration);
		return -1;
	}

	ret = carlinkit_connect(ctx);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "[%d] FAIL: connect: %s\n", iteration,
			carlinkit_strerror(ret));
		carlinkit_ctx_free(ctx);
		return -1;
	}

	atomic_store(&g_phone_connected, 0);
	memset(&cb, 0, sizeof(cb));
	cb.on_phone = on_phone;
	cb.on_disconnect = on_disconnect;

	/* carlinkit_start will internally retry USB resets if the
	 * phone does not connect within phone_ready_ms. */
	ret = carlinkit_start(ctx, &cb);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "[%d] FAIL: start: %s\n", iteration,
			carlinkit_strerror(ret));
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		return -1;
	}

	if (!g_running) {
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		return -1;
	}

	if (!atomic_load(&g_phone_connected)) {
		fprintf(stderr, "[%d] FAIL: phone did not connect\n",
			iteration);
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		return -1;
	}

	fprintf(stderr, "[%d] OK\n", iteration);

	carlinkit_disconnect(ctx);
	carlinkit_ctx_free(ctx);

	return 0;
}

int main(void)
{
	struct sigaction sa;
	int successes = 0;
	int total = 0;
	int ret;

	sa.sa_handler = signal_handler;
	sa.sa_flags = 0;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	ret = carlinkit_init();
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "carlinkit_init: %s\n",
			carlinkit_strerror(ret));
		return 1;
	}

	fprintf(stderr, "reconnect test: target %d consecutive successes\n\n",
		TARGET_SUCCESSES);

	while (g_running && successes < TARGET_SUCCESSES) {
		total++;
		ret = run_cycle(total);
		if (!g_running)
			break;

		if (ret == 0) {
			successes++;
		} else {
			if (successes > 0)
				fprintf(stderr,
					"=== streak broken at %d ===\n",
					successes);
			successes = 0;
		}

		if (successes < TARGET_SUCCESSES && g_running)
			usleep(INTER_CYCLE_MS * 1000);
	}

	fprintf(stderr, "\n--- results: %d/%d, streak %d ---\n", successes,
		total, successes);

	carlinkit_exit();
	return successes >= TARGET_SUCCESSES ? 0 : 1;
}
