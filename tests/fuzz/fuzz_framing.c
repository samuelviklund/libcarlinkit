/* SPDX-License-Identifier: MIT */
/*
 * Fuzz the framing of what the dongle sends
 *
 * The reader thread's own loop runs over the input, which stands for USB
 * transfers: each is a little-endian 16-bit length and that many bytes.  A
 * length of 0 is a read that times out.  When the input ends the device is
 * gone, which ends the loop.  Each transfer is copied to a buffer of its own
 * size, so AddressSanitizer reports any read past its end.  corpus/framing
 * has examples in this form, with made-up contents.
 *
 * The harness takes the place of libusb_bulk_transfer(), so that nothing
 * here touches a device.
 */

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <libusb-1.0/libusb.h>

#include "internal.h"

static const uint8_t *input;
static size_t input_size;

int libusb_bulk_transfer(libusb_device_handle *handle, unsigned char endpoint,
			 unsigned char *data, int length, int *transferred,
			 unsigned int timeout)
{
	size_t len;

	*transferred = 0;
	if (input_size < 2)
		return LIBUSB_ERROR_NO_DEVICE;

	len = MIN((size_t)input[0] | (size_t)input[1] << 8, input_size - 2);
	len = MIN(len, (size_t)length);
	input += 2;
	input_size -= 2;
	if (len == 0)
		return LIBUSB_ERROR_TIMEOUT;

	memcpy(data, input, len);
	input += len;
	input_size -= len;
	*transferred = (int)len;

	return 0;
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	carlinkit_set_log_level(CARLINKIT_LOG_NONE);
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct carlinkit_config config;
	struct carlinkit_ctx *ctx;
	struct carlinkit_msg msg;
	pthread_t reader;
	uint8_t *copy;

	carlinkit_config_init(&config);
	ctx = carlinkit_ctx_new(&config);
	if (!ctx)
		return 0;

	/* Exactly as large as the input, so an overread is reported */
	copy = malloc(size ? size : 1);
	if (!copy) {
		carlinkit_ctx_free(ctx);
		return 0;
	}
	memcpy(copy, data, size);
	input = copy;
	input_size = size;

	/*
	 * Only the handle's address is used, and only as "there is a device".
	 * The loop gets a thread of its own, as in the library: the thread
	 * that ran it may not free the context.
	 */
	ctx->usb.handle = (libusb_device_handle *)ctx;
	atomic_store(&ctx->reader_running, true);
	if (pthread_create(&reader, NULL, carlinkit_reader_thread, ctx) == 0)
		pthread_join(reader, NULL);
	ctx->usb.handle = NULL;

	while (carlinkit_queue_pop(&ctx->msg_queue, &msg, 0) == CARLINKIT_OK)
		carlinkit_msg_free(&msg);

	free(copy);
	carlinkit_ctx_free(ctx);
	return 0;
}
