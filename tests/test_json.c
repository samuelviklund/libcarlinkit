/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "internal.h"
#include <stdlib.h>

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
}
