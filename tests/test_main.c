/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit unit test runner
 */

#include "test.h"
#include <carlinkit/carlinkit.h>

int test_pass;
int test_fail;
int test_total;

/* Test suites */
extern void test_config(void);
extern void test_protocol(void);
extern void test_queue(void);
extern void test_errors(void);
extern void test_json(void);
extern void test_audio(void);
extern void test_touch(void);
extern void test_msg(void);
extern void test_process(void);

int main(void)
{
	/* Suppress library log output during tests */
	carlinkit_set_log_level(CARLINKIT_LOG_NONE);

	printf("libcarlinkit %s unit tests\n", carlinkit_version());

	RUN_SUITE("Config", test_config);
	RUN_SUITE("Protocol", test_protocol);
	RUN_SUITE("Queue", test_queue);
	RUN_SUITE("Errors", test_errors);
	RUN_SUITE("JSON", test_json);
	RUN_SUITE("Audio", test_audio);
	RUN_SUITE("Touch", test_touch);
	RUN_SUITE("Message", test_msg);
	RUN_SUITE("Process", test_process);

	TEST_SUMMARY();

	return test_fail > 0 ? 1 : 0;
}
