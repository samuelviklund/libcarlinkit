/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "json.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

/* What a made-up dongle says about itself, with two paired phones */
static const char self_description[] =
	"{\"uuid\":\"0123456789abcdef\",\"boxType\":\"TEST\","
	"\"hwVersion\":\"HW-1.0\",\"WiFiChannel\":36,"
	"\"DevList\":[{\"id\":\"00:11:22:33:44:55\",\"type\":\"CarPlay\","
	"\"name\":\"Phone One\",\"index\":1},"
	"{\"id\":\"66:77:88:99:AA:BB\",\"type\":\"AndroidAuto\","
	"\"name\":\"Phone [Two]\",\"index\":2}],\"name\":\"outer\"}";

static char *json_get_string(const char *json, const char *key)
{
	struct json_value root, member;

	if (!json_root(json, strlen(json), &root) ||
	    !json_member(&root, key, &member))
		return NULL;

	return json_string(&member);
}

static long json_get_int(const char *json, const char *key, long fallback)
{
	struct json_value root, member;
	long value;

	if (!json_root(json, strlen(json), &root) ||
	    !json_member(&root, key, &member) || !json_int(&member, &value))
		return fallback;

	return value;
}

static void test_json_get_string_valid(void)
{
	char *val;

	TEST(json_get_string_valid);
	val = json_get_string("{\"name\":\"hello\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "hello");
	free(val);
	PASS();
}

static void test_json_get_string_missing_key(void)
{
	char *val;

	TEST(json_get_string_missing_key);
	val = json_get_string("{\"name\":\"hello\"}", "missing");
	ASSERT_NULL(val);
	PASS();
}

static void test_json_get_string_empty_value(void)
{
	char *val;

	TEST(json_get_string_empty_value);
	val = json_get_string("{\"name\":\"\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "");
	free(val);
	PASS();
}

static void test_json_get_string_multiple_keys(void)
{
	const char *json =
		"{\"title\":\"Song\",\"artist\":\"Band\",\"album\":\"LP\"}";
	char *title, *artist, *album;

	TEST(json_get_string_multiple_keys);
	title = json_get_string(json, "title");
	artist = json_get_string(json, "artist");
	album = json_get_string(json, "album");

	ASSERT_NOT_NULL(title);
	ASSERT_NOT_NULL(artist);
	ASSERT_NOT_NULL(album);
	ASSERT_STR_EQ(title, "Song");
	ASSERT_STR_EQ(artist, "Band");
	ASSERT_STR_EQ(album, "LP");

	free(title);
	free(artist);
	free(album);
	PASS();
}

static void test_json_get_string_no_closing_quote(void)
{
	char *val;

	TEST(json_get_string_no_closing_quote);
	val = json_get_string("{\"name\":\"unterminated", "name");
	ASSERT_NULL(val);
	PASS();
}

/* A key that only occurs as text inside another value is not found */
static void test_json_get_string_key_in_value(void)
{
	char *val;

	TEST(json_get_string_key_in_value);
	val = json_get_string("{\"title\":\"say \\\"name\\\":\\\"x\\\"\"}",
			      "name");
	ASSERT_NULL(val);
	ASSERT_EQ(json_get_int("{\"title\":\"\\\"count\\\":7\"}", "count", -1),
		  -1);
	PASS();
}

static void test_json_get_string_spaces_in_value(void)
{
	char *val;

	TEST(json_get_string_spaces_in_value);
	val = json_get_string("{\"name\":\"hello world\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "hello world");
	free(val);
	PASS();
}

static void test_json_get_string_empty_json(void)
{
	char *val;

	TEST(json_get_string_empty_json);
	val = json_get_string("{}", "name");
	ASSERT_NULL(val);
	PASS();
}

static void test_json_get_int_valid(void)
{
	TEST(json_get_int_valid);
	ASSERT_EQ(json_get_int("{\"count\":42}", "count", -1), 42);
	PASS();
}

static void test_json_get_int_zero(void)
{
	TEST(json_get_int_zero);
	ASSERT_EQ(json_get_int("{\"count\":0}", "count", -1), 0);
	PASS();
}

static void test_json_get_int_negative(void)
{
	TEST(json_get_int_negative);
	ASSERT_EQ(json_get_int("{\"count\":-5}", "count", 0), -5);
	PASS();
}

static void test_json_get_int_missing_key(void)
{
	TEST(json_get_int_missing_key);
	ASSERT_EQ(json_get_int("{\"count\":42}", "missing", -99), -99);
	PASS();
}

static void test_json_get_int_string_value(void)
{
	TEST(json_get_int_string_value);
	/* Value is a string, not a number — should return fallback */
	ASSERT_EQ(json_get_int("{\"count\":\"hello\"}", "count", -1), -1);
	PASS();
}

static void test_json_get_int_with_whitespace(void)
{
	TEST(json_get_int_with_whitespace);
	ASSERT_EQ(json_get_int("{\"count\": 42}", "count", -1), 42);
	ASSERT_EQ(json_get_int(" {\t\"a\" : 1 ,\r\n\"count\"\n:\t42\n}\n",
			       "count", -1),
		  42);
	PASS();
}

static void test_json_get_int_large_value(void)
{
	TEST(json_get_int_large_value);
	ASSERT_EQ(json_get_int("{\"ms\":300000}", "ms", 0), 300000);
	PASS();
}

static void test_json_get_string_escaped_quote(void)
{
	char *val;

	TEST(json_get_string_escaped_quote);
	val = json_get_string("{\"name\":\"he said \\\"hello\\\"\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "he said \"hello\"");
	free(val);
	PASS();
}

static void test_json_get_string_whitespace_after_colon(void)
{
	char *val;

	TEST(json_get_string_whitespace_after_colon);
	val = json_get_string("{\"name\": \"hello\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "hello");
	free(val);
	PASS();
}

static void test_json_get_string_escaped_backslash(void)
{
	char *val;

	TEST(json_get_string_escaped_backslash);
	/* Two escaped backslashes, then the closing quote */
	val = json_get_string("{\"name\":\"path\\\\\\\\\"}", "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "path\\\\");
	free(val);
	PASS();
}

static void test_json_get_string_escapes(void)
{
	static const struct {
		const char *json;
		const char *value;
	} cases[] = {
		{ "{\"n\":\"AC\\/DC\\n\\t\"}", "AC/DC\n\t" },
		{ "{\"n\":\"Beyonc\\u00e9\"}", "Beyonc\xC3\xA9" },
		{ "{\"n\":\"\\u20AC5\"}", "\xE2\x82\xAC"
					  "5" },
		{ "{\"n\":\"\\ud83c\\udfb5!\"}", "\xF0\x9F\x8E\xB5!" },
		/* Lone surrogate and NUL */
		{ "{\"n\":\"\\ud83cx\"}", "\xEF\xBF\xBDx" },
		{ "{\"n\":\"a\\u0000b\"}", "a\xEF\xBF\xBD"
					   "b" },
		/* Invalid escapes are kept */
		{ "{\"n\":\"\\u12\"}", "\\u12" },
		{ "{\"n\":\"\\q\"}", "\\q" },
	};
	char *val;
	size_t i;

	TEST(json_get_string_escapes);
	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		val = json_get_string(cases[i].json, "n");
		ASSERT_NOT_NULL(val);
		ASSERT_STR_EQ(val, cases[i].value);
		free(val);
	}
	PASS();
}

/* Only whole numbers that fit a long are numbers */
static void test_json_int_not_whole(void)
{
	char text[64];

	TEST(json_int_not_whole);
	ASSERT_EQ(json_get_int("{\"n\":1.5}", "n", -1), -1);
	ASSERT_EQ(json_get_int("{\"n\":1e3}", "n", -1), -1);
	ASSERT_EQ(json_get_int("{\"n\":-}", "n", -1), -1);
	ASSERT_EQ(json_get_int("{\"n\":true}", "n", -1), -1);
	ASSERT_EQ(json_get_int("{\"n\":[1]}", "n", -1), -1);
	ASSERT_EQ(json_get_int("{\"n\":99999999999999999999999}", "n", -1), -1);

	snprintf(text, sizeof(text), "{\"n\":%ld}", LONG_MAX);
	ASSERT_EQ(json_get_int(text, "n", -1), LONG_MAX);
	snprintf(text, sizeof(text), "{\"n\":%ld}", LONG_MIN);
	ASSERT_EQ(json_get_int(text, "n", -1), LONG_MIN);
	snprintf(text, sizeof(text), "{\"n\":%ld0}", LONG_MAX);
	ASSERT_EQ(json_get_int(text, "n", -1), -1);
	PASS();
}

/* A key is found in the object asked about and not in one inside it */
static void test_json_member_nested(void)
{
	char *val;

	TEST(json_member_nested);
	val = json_get_string("{\"a\":{\"name\":\"in\"},\"name\":\"out\"}",
			      "name");
	ASSERT_NOT_NULL(val);
	ASSERT_STR_EQ(val, "out");
	free(val);

	ASSERT_NULL(json_get_string("{\"a\":{\"name\":\"in\"}}", "name"));
	ASSERT_NULL(json_get_string("{\"a\":[{\"name\":\"in\"}]}", "name"));
	ASSERT_EQ(json_get_int("{\"a\":{\"n\":1},\"n\":2}", "n", -1), 2);

	/* Of two with the same key the first is found */
	ASSERT_EQ(json_get_int("{\"n\":1,\"n\":2}", "n", -1), 1);
	PASS();
}

/* Brackets and braces in a string do not count */
static void test_json_member_after_brackets_in_string(void)
{
	TEST(json_member_after_brackets_in_string);
	ASSERT_EQ(json_get_int("{\"a\":{\"b\":\"}]\\\"{[\"},\"n\":3}", "n", -1),
		  3);
	PASS();
}

/* Only an object has members, and only an array has elements */
static void test_json_wrong_kind(void)
{
	struct json_value root, out;
	struct json_value elem = { 0 };

	TEST(json_wrong_kind);
	ASSERT_TRUE(json_root("[1,2]", 5, &root));
	ASSERT_TRUE(!json_member(&root, "n", &out));
	ASSERT_NULL(json_string(&root));

	ASSERT_TRUE(json_root("{\"n\":1}", 7, &root));
	ASSERT_TRUE(!json_next(&root, &elem));

	ASSERT_TRUE(!json_root("", 0, &root));
	ASSERT_TRUE(!json_root("   ", 3, &root));
	ASSERT_TRUE(!json_root("{\"n\":1", 6, &root));
	PASS();
}

/* What follows the first value is ignored */
static void test_json_root_trailing(void)
{
	static const char text[] = "{\"n\":7}\0\0junk";
	struct json_value root, member;
	long n = 0;

	TEST(json_root_trailing);
	ASSERT_TRUE(json_root(text, sizeof(text) - 1, &root));
	ASSERT_EQ(root.len, 7);
	ASSERT_TRUE(json_member(&root, "n", &member));
	ASSERT_TRUE(json_int(&member, &n));
	ASSERT_EQ(n, 7);
	PASS();
}

static void test_json_array(void)
{
	static const char *const want[] = { "1", "\"two\"", "[3,4]",
					    "{\"five\":5}", "null" };
	static const char text[] = "[1, \"two\" ,[3,4],{\"five\":5},\tnull ]";
	struct json_value root;
	struct json_value elem = { 0 };
	size_t n = 0;

	TEST(json_array);
	ASSERT_TRUE(json_root(text, strlen(text), &root));
	while (json_next(&root, &elem)) {
		ASSERT_TRUE(n < sizeof(want) / sizeof(want[0]));
		ASSERT_EQ(elem.len, strlen(want[n]));
		ASSERT_EQ(memcmp(elem.start, want[n], elem.len), 0);
		n++;
	}
	ASSERT_EQ(n, sizeof(want) / sizeof(want[0]));

	memset(&elem, 0, sizeof(elem));
	ASSERT_TRUE(json_root("[ ]", 3, &root));
	ASSERT_TRUE(!json_next(&root, &elem));

	/* Two values without a comma between them end the array */
	memset(&elem, 0, sizeof(elem));
	ASSERT_TRUE(json_root("[1 2]", 5, &root));
	ASSERT_TRUE(json_next(&root, &elem));
	ASSERT_TRUE(!json_next(&root, &elem));
	PASS();
}

/*
 * Walk a self-description.  Returns the number of phones in DevList, and
 * gives the id of the last one.
 */
static size_t walk_description(const char *text, size_t len, char **last_id)
{
	struct json_value root, list, member;
	struct json_value dev = { 0 };
	size_t count = 0;
	long channel;
	char *str;

	*last_id = NULL;
	if (!json_root(text, len, &root))
		return 0;

	if (json_member(&root, "hwVersion", &member)) {
		str = json_string(&member);
		free(str);
	}
	if (json_member(&root, "WiFiChannel", &member))
		json_int(&member, &channel);
	if (!json_member(&root, "DevList", &list))
		return 0;

	while (json_next(&list, &dev)) {
		count++;
		if (json_member(&dev, "id", &member)) {
			free(*last_id);
			*last_id = json_string(&member);
		}
	}

	return count;
}

static void test_json_dev_list(void)
{
	struct json_value root, member;
	char *id, *name;
	long channel = 0;
	size_t len = strlen(self_description);

	TEST(json_dev_list);
	ASSERT_EQ(walk_description(self_description, len, &id), 2);
	ASSERT_NOT_NULL(id);
	ASSERT_STR_EQ(id, "66:77:88:99:AA:BB");
	free(id);

	/* The name of a phone is not taken for that of the dongle */
	ASSERT_TRUE(json_root(self_description, len, &root));
	ASSERT_TRUE(json_member(&root, "name", &member));
	name = json_string(&member);
	ASSERT_NOT_NULL(name);
	ASSERT_STR_EQ(name, "outer");
	free(name);

	ASSERT_TRUE(json_member(&root, "WiFiChannel", &member));
	ASSERT_TRUE(json_int(&member, &channel));
	ASSERT_EQ(channel, 36);
	ASSERT_TRUE(!json_member(&root, "id", &member));
	PASS();
}

/*
 * Cut the text short at every length, in a buffer of exactly that size and
 * without a terminator, so that a read past the end is reported when the
 * tests run under ASan.  Only the whole text has a list.
 */
static void test_json_truncated(void)
{
	size_t len = strlen(self_description);
	size_t cut, count;
	char *text, *id;

	TEST(json_truncated);
	for (cut = 0; cut <= len; cut++) {
		text = malloc(cut ? cut : 1);
		ASSERT_NOT_NULL(text);
		memcpy(text, self_description, cut);
		count = walk_description(text, cut, &id);
		free(id);
		free(text);
		ASSERT_EQ(count, cut == len ? 2 : 0);
	}
	PASS();
}

void test_json(void)
{
	test_json_get_string_valid();
	test_json_get_string_missing_key();
	test_json_get_string_empty_value();
	test_json_get_string_multiple_keys();
	test_json_get_string_no_closing_quote();
	test_json_get_string_key_in_value();
	test_json_get_string_spaces_in_value();
	test_json_get_string_empty_json();
	test_json_get_string_escaped_quote();
	test_json_get_string_whitespace_after_colon();
	test_json_get_string_escaped_backslash();
	test_json_get_string_escapes();
	test_json_get_int_valid();
	test_json_get_int_zero();
	test_json_get_int_negative();
	test_json_get_int_missing_key();
	test_json_get_int_string_value();
	test_json_get_int_with_whitespace();
	test_json_get_int_large_value();
	test_json_int_not_whole();
	test_json_member_nested();
	test_json_member_after_brackets_in_string();
	test_json_wrong_kind();
	test_json_root_trailing();
	test_json_array();
	test_json_dev_list();
	test_json_truncated();
}
