/* SPDX-License-Identifier: MIT */
/*
 * Fuzz the JSON helpers
 *
 * The input is a key, a zero byte and the JSON text.
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static volatile size_t sink;
	const char *json;
	char *value;
	char *text;

	/* Exactly as large as needed, so an overread is reported */
	text = malloc(size + 1);
	if (!text)
		return 0;
	memcpy(text, data, size);
	text[size] = '\0';

	json = text + strlen(text);
	if (json < text + size)
		json++;

	value = json_get_string(json, text);
	if (value)
		sink = sink + strlen(value);
	free(value);
	sink = sink + (size_t)json_get_int(json, text, 0);

	free(text);
	return 0;
}
