/* SPDX-License-Identifier: MIT */
/*
 * Fuzz the JSON reader
 *
 * The input is a key, a zero byte and the JSON text, which is not
 * terminated.  Of an object the member with that key is visited, of an
 * array every element.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

static volatile size_t sink;

/* As deep as the values go; deeper ones are stepped over */
#define MAX_DEPTH 16

static void visit(const struct json_value *value, const char *key, int depth)
{
	struct json_value elem = { 0 };
	struct json_value member;
	char *str;
	long n;

	str = json_string(value);
	if (str)
		sink = sink + strlen(str);
	free(str);
	if (json_int(value, &n))
		sink = sink + (size_t)n;

	if (depth == MAX_DEPTH)
		return;
	if (json_member(value, key, &member))
		visit(&member, key, depth + 1);
	while (json_next(value, &elem))
		visit(&elem, key, depth + 1);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct json_value root;
	const uint8_t *zero = memchr(data, 0, size);
	size_t key_len = zero ? (size_t)(zero - data) : size;
	size_t json_len = zero ? size - key_len - 1 : 0;
	char *key, *json;

	/* Exactly as large as needed, so an overread is reported */
	key = malloc(key_len + 1);
	json = malloc(json_len ? json_len : 1);
	if (key && json) {
		memcpy(key, data, key_len);
		key[key_len] = '\0';
		if (json_len)
			memcpy(json, data + key_len + 1, json_len);

		if (json_root(json, json_len, &root))
			visit(&root, key, 0);
	}

	free(key);
	free(json);
	return 0;
}
