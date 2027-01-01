/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Reading the JSON text the dongle sends
 *
 * The text has a length and need not be terminated.  A value is found where
 * it stands and nothing is allocated until a string is taken out.  The text
 * is not checked to be valid JSON: what cannot be followed is not found.
 */

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

static const char *skip_space(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		p++;

	return p;
}

/*
 * Step over the string that starts at p.  Returns what follows its closing
 * quote, or NULL if there is none.
 */
static const char *skip_string(const char *p, const char *end)
{
	for (p++; p < end; p++) {
		if (*p == '"')
			return p + 1;
		if (*p == '\\')
			p++;
	}

	return NULL;
}

/*
 * Step over the object or array that starts at p.  The depth is counted
 * and not kept on a stack, so which bracket closes which is not checked.
 */
static const char *skip_nested(const char *p, const char *end)
{
	size_t depth = 0;

	while (p < end) {
		if (*p == '"') {
			p = skip_string(p, end);
			if (!p)
				return NULL;
			continue;
		}
		if (*p == '{' || *p == '[') {
			depth++;
		} else if (*p == '}' || *p == ']') {
			if (--depth == 0)
				return p + 1;
		}
		p++;
	}

	return NULL;
}

/*
 * Step over the value that starts at p.  Returns what follows it, or NULL
 * if it does not end within the text.
 */
static const char *skip_value(const char *p, const char *end)
{
	const char *start = p;

	if (p >= end)
		return NULL;
	if (*p == '"')
		return skip_string(p, end);
	if (*p == '{' || *p == '[')
		return skip_nested(p, end);

	/* A number, true, false or null */
	while (p < end && !strchr(" \t\n\r,:\"{}[]", *p))
		p++;

	return p > start ? p : NULL;
}

/*
 * Find the first value in the text.  What follows it is ignored.
 */
bool json_root(const char *text, size_t len, struct json_value *root)
{
	const char *end = text + len;
	const char *start = skip_space(text, end);
	const char *after = skip_value(start, end);

	if (!after)
		return false;

	root->start = start;
	root->len = (size_t)(after - start);

	return true;
}

/*
 * Find a member of an object by its key.  Members of the objects inside it
 * are not found, and of two with the same key the first is.
 */
bool json_member(const struct json_value *object, const char *key,
		 struct json_value *out)
{
	const char *p, *end, *name, *value;
	size_t key_len = strlen(key);
	size_t name_len;

	if (!object->len || object->start[0] != '{')
		return false;

	end = object->start + object->len;
	p = skip_space(object->start + 1, end);

	while (p < end && *p == '"') {
		name = p + 1;
		p = skip_string(p, end);
		if (!p)
			return false;
		name_len = (size_t)(p - name) - 1;

		p = skip_space(p, end);
		if (p >= end || *p != ':')
			return false;

		value = skip_space(p + 1, end);
		p = skip_value(value, end);
		if (!p)
			return false;

		if (name_len == key_len && memcmp(name, key, key_len) == 0) {
			out->start = value;
			out->len = (size_t)(p - value);
			return true;
		}

		p = skip_space(p, end);
		if (p >= end || *p != ',')
			return false;
		p = skip_space(p + 1, end);
	}

	return false;
}

/*
 * Step through an array.  Zero *elem before the first call; each call that
 * returns true has put the next element in it.
 */
bool json_next(const struct json_value *array, struct json_value *elem)
{
	const char *p, *end, *after;

	if (!array->len || array->start[0] != '[')
		return false;

	end = array->start + array->len;
	if (!elem->start) {
		p = array->start + 1;
	} else {
		p = skip_space(elem->start + elem->len, end);
		if (p >= end || *p != ',')
			return false;
		p++;
	}

	p = skip_space(p, end);
	if (p >= end || *p == ']')
		return false;

	after = skip_value(p, end);
	if (!after)
		return false;

	elem->start = p;
	elem->len = (size_t)(after - p);

	return true;
}

/*
 * Parse four hex digits of an escaped character.  Returns -1 if invalid.
 */
static long json_hex4(const char *s)
{
	char digits[5] = { 0 };
	int i;

	for (i = 0; i < 4; i++) {
		if (!isxdigit((unsigned char)s[i]))
			return -1;
		digits[i] = s[i];
	}

	return strtol(digits, NULL, 16);
}

static char *put_utf8(char *out, uint32_t c)
{
	if (c < 0x80) {
		*out++ = (char)c;
	} else if (c < 0x800) {
		*out++ = (char)(0xC0 | c >> 6);
		*out++ = (char)(0x80 | (c & 0x3F));
	} else if (c < 0x10000) {
		*out++ = (char)(0xE0 | c >> 12);
		*out++ = (char)(0x80 | (c >> 6 & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	} else {
		*out++ = (char)(0xF0 | c >> 18);
		*out++ = (char)(0x80 | (c >> 12 & 0x3F));
		*out++ = (char)(0x80 | (c >> 6 & 0x3F));
		*out++ = (char)(0x80 | (c & 0x3F));
	}

	return out;
}

/*
 * Decode the escapes of a JSON string in place, which never makes it longer.
 * Invalid escapes are left as they are.
 */
static void json_unescape(char *str)
{
	static const char from[] = "\"\\/bfnrt";
	static const char to[] = "\"\\/\b\f\n\r\t";
	const char *in = str;
	char *out = str;
	const char *esc;
	long c, low;

	while (*in) {
		if (in[0] != '\\' || !in[1]) {
			*out++ = *in++;
			continue;
		}

		esc = strchr(from, in[1]);
		if (esc) {
			*out++ = to[esc - from];
			in += 2;
			continue;
		}

		c = in[1] == 'u' ? json_hex4(in + 2) : -1;
		if (c < 0) {
			*out++ = *in++;
			continue;
		}
		in += 6;

		/* Characters above U+FFFF are sent as two surrogates */
		if (c >= 0xD800 && c < 0xDC00 && in[0] == '\\' &&
		    in[1] == 'u') {
			low = json_hex4(in + 2);
			if (low >= 0xDC00 && low < 0xE000) {
				c = 0x10000 + ((c - 0xD800) << 10) +
				    (low - 0xDC00);
				in += 6;
			}
		}

		/* NUL would end the string; lone surrogates are not valid */
		if (c == 0 || (c >= 0xD800 && c < 0xE000))
			c = 0xFFFD;
		out = put_utf8(out, (uint32_t)c);
	}

	*out = '\0';
}

/*
 * Take a string out of the text.  Returns an allocated string with escapes
 * decoded, which may be empty, or NULL if the value is not a string.
 */
char *json_string(const struct json_value *value)
{
	char *str;

	if (value->len < 2 || value->start[0] != '"')
		return NULL;

	str = strndup(value->start + 1, value->len - 2);
	if (str)
		json_unescape(str);

	return str;
}

/*
 * Read a whole number.  Returns false if the value is anything else, a
 * number with a fraction or an exponent included, or does not fit a long.
 */
bool json_int(const struct json_value *value, long *out)
{
	const char *p = value->start;
	const char *end = p + value->len;
	bool negative = false;
	long n = 0;
	int digit;

	if (p < end && *p == '-') {
		negative = true;
		p++;
	}
	if (p >= end)
		return false;

	/* Counted below zero, where a long reaches one further */
	for (; p < end; p++) {
		if (*p < '0' || *p > '9')
			return false;
		digit = *p - '0';
		if (n < (LONG_MIN + digit) / 10)
			return false;
		n = n * 10 - digit;
	}

	if (!negative) {
		if (n == LONG_MIN)
			return false;
		n = -n;
	}

	*out = n;
	return true;
}
