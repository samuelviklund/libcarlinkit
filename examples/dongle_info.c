/* SPDX-License-Identifier: MIT */
/*
 * Print what the dongle says about itself (firmware, names, type, hardware)
 * and about its phones: the ones it is paired with and the one connected
 */

#include <stdio.h>
#include <signal.h>
#include <unistd.h>

#include <carlinkit/carlinkit.h>

static volatile sig_atomic_t running = 1;

static void signal_handler(int sig)
{
	(void)sig;
	running = 0;
}

static void on_dongle_info(struct carlinkit_ctx *ctx,
			   const struct carlinkit_dongle_info *info, void *user)
{
	(void)ctx;
	(void)user;

	printf("--- Dongle Info ---\n");
	if (info->firmware_version)
		printf("  Firmware:     %s\n", info->firmware_version);
	if (info->bt_address)
		printf("  BT Address:   %s\n", info->bt_address);
	if (info->bt_name)
		printf("  BT Name:      %s\n", info->bt_name);
	if (info->wifi_name)
		printf("  WiFi Name:    %s\n", info->wifi_name);
	if (info->box_type)
		printf("  Box Type:     %s\n", info->box_type);
	if (info->product_type)
		printf("  Product Type: %s\n", info->product_type);
	if (info->hw_version)
		printf("  HW Version:   %s\n", info->hw_version);
	if (info->wifi_channel)
		printf("  WiFi Channel: %u\n", info->wifi_channel);
	printf("-------------------\n");
}

static void on_phone_info(struct carlinkit_ctx *ctx,
			  const struct carlinkit_phone_info *info, void *user)
{
	(void)ctx;
	(void)user;

	printf("--- Phone Info ---\n");
	if (info->link_type)
		printf("  Link Type:    %s\n", info->link_type);
	if (info->model)
		printf("  Model:        %s\n", info->model);
	if (info->os_version)
		printf("  OS Version:   %s\n", info->os_version);
	if (info->bt_address)
		printf("  BT Address:   %s\n", info->bt_address);
	if (info->bt_name)
		printf("  BT Name:      %s\n", info->bt_name);
	if (info->link == CARLINKIT_LINK_CABLE)
		printf("  Connected by: cable\n");
	else if (info->link == CARLINKIT_LINK_WIRELESS)
		printf("  Connected by: wireless\n");
	printf("------------------\n");
}

static void on_paired_phones(struct carlinkit_ctx *ctx,
			     const struct carlinkit_paired_phone *phones,
			     size_t count, void *user)
{
	size_t i;

	(void)ctx;
	(void)user;

	printf("--- Paired Phones: %zu ---\n", count);
	for (i = 0; i < count; i++)
		printf("  %s  %s%s%s%s\n", phones[i].bt_address,
		       phones[i].name ? phones[i].name : "(no name)",
		       phones[i].type ? " (" : "",
		       phones[i].type ? phones[i].type : "",
		       phones[i].type ? ")" : "");
	printf("------------------------\n");
}

static void on_disconnect(struct carlinkit_ctx *ctx,
			  enum carlinkit_disconnect_reason reason, void *user)
{
	(void)ctx;
	(void)user;
	(void)reason;
	running = 0;
}

int main(void)
{
	struct carlinkit_config config;
	struct carlinkit_callbacks cb = { 0 };
	struct carlinkit_ctx *ctx;
	struct sigaction sa;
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

	carlinkit_config_init(&config);

	ctx = carlinkit_ctx_new(&config);
	if (!ctx) {
		fprintf(stderr, "Failed to create context\n");
		carlinkit_exit();
		return 1;
	}

	ret = carlinkit_connect(ctx);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to connect: %s\n",
			carlinkit_strerror(ret));
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return 1;
	}

	cb.on_dongle_info = on_dongle_info;
	cb.on_phone_info = on_phone_info;
	cb.on_paired_phones = on_paired_phones;
	cb.on_disconnect = on_disconnect;

	ret = carlinkit_start(ctx, &cb);
	if (ret != CARLINKIT_OK) {
		fprintf(stderr, "Failed to start: %s\n",
			carlinkit_strerror(ret));
		carlinkit_disconnect(ctx);
		carlinkit_ctx_free(ctx);
		carlinkit_exit();
		return 1;
	}

	/* Wait for info to arrive, then print cached snapshot */
	sleep(3);

	if (running) {
		struct carlinkit_dongle_info info;

		ret = carlinkit_get_dongle_info(ctx, &info);
		if (ret == CARLINKIT_OK) {
			printf("\nCached dongle info:\n");
			printf("  Firmware:     %s\n",
			       info.firmware_version ? info.firmware_version :
						       "(unknown)");
			printf("  BT Address:   %s\n",
			       info.bt_address ? info.bt_address : "(unknown)");
			printf("  BT Name:      %s\n",
			       info.bt_name ? info.bt_name : "(unknown)");
			printf("  WiFi Name:    %s\n",
			       info.wifi_name ? info.wifi_name : "(unknown)");
			printf("  Box Type:     %s\n",
			       info.box_type ? info.box_type : "(unknown)");
			printf("  Product Type: %s\n",
			       info.product_type ? info.product_type :
						   "(unknown)");
			printf("  HW Version:   %s\n",
			       info.hw_version ? info.hw_version : "(unknown)");
			if (info.wifi_channel)
				printf("  WiFi Channel: %u\n",
				       info.wifi_channel);
			else
				printf("  WiFi Channel: (unknown)\n");
			carlinkit_dongle_info_free(&info);
		}
	}

	carlinkit_disconnect(ctx);
	carlinkit_ctx_free(ctx);
	carlinkit_exit();

	return 0;
}
