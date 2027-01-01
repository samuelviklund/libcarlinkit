/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Reading the JSON text the dongle sends
 *
 * Internal header - not part of public API
 */

#ifndef CARLINKIT_JSON_H
#define CARLINKIT_JSON_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A value where it stands in the text.  Nothing is copied, so it is valid as
 * long as the text is.
 */
struct json_value {
	const char *start;
	size_t len;
};

bool json_root(const char *text, size_t len, struct json_value *root);
bool json_member(const struct json_value *object, const char *key,
		 struct json_value *out);
bool json_next(const struct json_value *array, struct json_value *elem);
char *json_string(const struct json_value *value);
bool json_int(const struct json_value *value, long *out);

#endif /* CARLINKIT_JSON_H */
