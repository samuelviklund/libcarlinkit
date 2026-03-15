/* SPDX-License-Identifier: MIT */
/*
 * Minimal test harness
 */

#ifndef CARLINKIT_TEST_H
#define CARLINKIT_TEST_H

#include <stdio.h>
#include <string.h>

extern int test_pass;
extern int test_fail;
extern int test_total;

#define TEST(name)                                            \
	do {                                                  \
		test_total++;                                 \
		printf("  %-50s ", #name);                    \
	} while (0)

#define PASS()                       \
	do {                         \
		test_pass++;         \
		printf("PASS\n");    \
	} while (0)

#define FAIL(fmt, ...)                                  \
	do {                                            \
		test_fail++;                            \
		printf("FAIL: " fmt "\n", ##__VA_ARGS__); \
	} while (0)

#define ASSERT_EQ(a, b)                                              \
	do {                                                         \
		if ((a) != (b)) {                                    \
			FAIL("%s != %s (%d != %d)", #a, #b, (int)(a), \
			     (int)(b));                              \
			return;                                      \
		}                                                    \
	} while (0)

#define ASSERT_NE(a, b)                                        \
	do {                                                   \
		if ((a) == (b)) {                              \
			FAIL("%s == %s", #a, #b);              \
			return;                                \
		}                                              \
	} while (0)

#define ASSERT_NULL(a)                                         \
	do {                                                   \
		if ((a) != NULL) {                             \
			FAIL("%s is not NULL", #a);            \
			return;                                \
		}                                              \
	} while (0)

#define ASSERT_NOT_NULL(a)                                     \
	do {                                                   \
		if ((a) == NULL) {                             \
			FAIL("%s is NULL", #a);                \
			return;                                \
		}                                              \
	} while (0)

#define ASSERT_STR_EQ(a, b)                                    \
	do {                                                   \
		if (strcmp((a), (b)) != 0) {                    \
			FAIL("%s != %s (\"%s\" != \"%s\")",    \
			     #a, #b, (a), (b));                \
			return;                                \
		}                                              \
	} while (0)

#define ASSERT_TRUE(a)                                         \
	do {                                                   \
		if (!(a)) {                                    \
			FAIL("%s is false", #a);               \
			return;                                \
		}                                              \
	} while (0)

#define RUN_SUITE(name, func)                                  \
	do {                                                   \
		printf("\n%s:\n", name);                        \
		func();                                        \
	} while (0)

#define TEST_SUMMARY()                                              \
	do {                                                        \
		printf("\n%d/%d passed", test_pass, test_total);     \
		if (test_fail > 0)                                  \
			printf(", %d FAILED", test_fail);           \
		printf("\n");                                       \
	} while (0)

#endif /* CARLINKIT_TEST_H */
