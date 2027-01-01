/* SPDX-License-Identifier: MIT */

#include "test.h"
#include "internal.h"
#include <pthread.h>
#include <stdlib.h>

static void test_queue_push_pop(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in, out;

	TEST(queue_push_pop);
	carlinkit_queue_init(&queue);

	in.type = CARLINKIT_MSG_PHONE;
	in.phone = CARLINKIT_PHONE_CARPLAY;

	ASSERT_EQ(carlinkit_queue_push(&queue, &in), CARLINKIT_OK);
	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
	ASSERT_EQ(out.type, CARLINKIT_MSG_PHONE);
	ASSERT_EQ(out.phone, CARLINKIT_PHONE_CARPLAY);

	carlinkit_queue_free(&queue);
	PASS();
}

static void test_queue_empty_pop(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg out;

	TEST(queue_empty_pop);
	carlinkit_queue_init(&queue);

	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_ERR_TIMEOUT);

	carlinkit_queue_free(&queue);
	PASS();
}

static void test_queue_fifo_order(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in, out;

	TEST(queue_fifo_order);
	carlinkit_queue_init(&queue);

	in.type = CARLINKIT_MSG_STATE;
	in.state = CARLINKIT_STATE_CONNECTING;
	carlinkit_queue_push(&queue, &in);

	in.state = CARLINKIT_STATE_CONNECTED;
	carlinkit_queue_push(&queue, &in);

	in.state = CARLINKIT_STATE_STREAMING;
	carlinkit_queue_push(&queue, &in);

	carlinkit_queue_pop(&queue, &out, 0);
	ASSERT_EQ(out.state, CARLINKIT_STATE_CONNECTING);

	carlinkit_queue_pop(&queue, &out, 0);
	ASSERT_EQ(out.state, CARLINKIT_STATE_CONNECTED);

	carlinkit_queue_pop(&queue, &out, 0);
	ASSERT_EQ(out.state, CARLINKIT_STATE_STREAMING);

	carlinkit_queue_free(&queue);
	PASS();
}

static void test_queue_overflow_drops(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in, out;
	int i;

	TEST(queue_overflow_drops);
	carlinkit_queue_init(&queue);

	/* Fill queue to max */
	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE; i++) {
		in.type = CARLINKIT_MSG_STATE;
		in.state = (enum carlinkit_state)(i % 4);
		carlinkit_queue_push(&queue, &in);
	}

	ASSERT_EQ(queue.count, CARLINKIT_QUEUE_MAX_SIZE);
	ASSERT_EQ(queue.drops, 0);

	/* Push one more — should drop oldest */
	in.type = CARLINKIT_MSG_DISCONNECT;
	in.disconnect = CARLINKIT_DISCONNECT_USER;
	carlinkit_queue_push(&queue, &in);

	ASSERT_EQ(queue.count, CARLINKIT_QUEUE_MAX_SIZE);
	ASSERT_EQ(queue.drops, 1);

	/* Pop and verify oldest was dropped (first item was state 0,
	 * so now first should be state 1) */
	carlinkit_queue_pop(&queue, &out, 0);
	ASSERT_EQ(out.type, CARLINKIT_MSG_STATE);
	ASSERT_EQ(out.state, CARLINKIT_STATE_CONNECTING);

	carlinkit_queue_free(&queue);
	PASS();
}

/* An audio message that owns its data and carries a number */
static void push_audio(struct carlinkit_msg_queue *queue, size_t number)
{
	struct carlinkit_msg in = { 0 };

	in.type = CARLINKIT_MSG_AUDIO;
	in.audio.pcm_data = malloc(4);
	in.audio.pcm_len = number;
	carlinkit_queue_push(queue, &in);
}

/*
 * A phone notification followed by more audio than the queue holds: the
 * notification stays and the oldest audio goes
 */
static void test_queue_overflow_keeps_notifications(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in = { 0 };
	struct carlinkit_msg out;
	size_t i;

	TEST(queue_overflow_keeps_notifications);
	carlinkit_queue_init(&queue);

	in.type = CARLINKIT_MSG_PHONE;
	in.phone = CARLINKIT_PHONE_CARPLAY;
	carlinkit_queue_push(&queue, &in);
	for (i = 1; i <= CARLINKIT_QUEUE_MAX_SIZE + 1; i++)
		push_audio(&queue, i);

	ASSERT_EQ(queue.count, CARLINKIT_QUEUE_MAX_SIZE);
	ASSERT_EQ(queue.drops, 2);

	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
	ASSERT_EQ(out.type, CARLINKIT_MSG_PHONE);
	ASSERT_EQ(out.phone, CARLINKIT_PHONE_CARPLAY);

	/* The rest is audio 3 and up, in order */
	for (i = 3; i <= CARLINKIT_QUEUE_MAX_SIZE + 1; i++) {
		ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
		ASSERT_EQ(out.type, CARLINKIT_MSG_AUDIO);
		ASSERT_EQ(out.audio.pcm_len, i);
		carlinkit_msg_free(&out);
	}
	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_ERR_TIMEOUT);

	carlinkit_queue_free(&queue);
	PASS();
}

/* Audio is dropped from the middle and the end of the queue as well */
/* A new session does not count what the last one dropped */
static void test_queue_reset_forgets_drops(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg msg = { .type = CARLINKIT_MSG_VIDEO };
	size_t i;

	TEST(queue_reset_forgets_drops);
	ASSERT_EQ(carlinkit_queue_init(&queue), CARLINKIT_OK);
	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE + 3; i++)
		carlinkit_queue_push(&queue, &msg);
	ASSERT_EQ(queue.drops, 3);

	carlinkit_queue_reset(&queue);
	ASSERT_EQ(queue.drops, 0);

	carlinkit_queue_free(&queue);
	PASS();
}

static void test_queue_overflow_drops_audio_anywhere(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in = { 0 };
	struct carlinkit_msg out;
	int i;

	TEST(queue_overflow_drops_audio_anywhere);
	carlinkit_queue_init(&queue);

	in.type = CARLINKIT_MSG_STATE;
	in.state = CARLINKIT_STATE_STREAMING;
	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE - 1; i++)
		carlinkit_queue_push(&queue, &in);
	push_audio(&queue, 1);

	/* The audio at the end makes room for a notification */
	in.type = CARLINKIT_MSG_DISCONNECT;
	in.disconnect = CARLINKIT_DISCONNECT_UNPLUGGED;
	carlinkit_queue_push(&queue, &in);
	ASSERT_EQ(queue.count, CARLINKIT_QUEUE_MAX_SIZE);
	ASSERT_EQ(queue.drops, 1);

	/* With only notifications left, new audio is dropped */
	push_audio(&queue, 2);
	ASSERT_EQ(queue.count, CARLINKIT_QUEUE_MAX_SIZE);
	ASSERT_EQ(queue.drops, 2);

	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE - 1; i++) {
		ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
		ASSERT_EQ(out.type, CARLINKIT_MSG_STATE);
	}
	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
	ASSERT_EQ(out.type, CARLINKIT_MSG_DISCONNECT);
	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_ERR_TIMEOUT);

	/* The queue still works after dropping its last message */
	push_audio(&queue, 3);
	ASSERT_EQ(carlinkit_queue_pop(&queue, &out, 0), CARLINKIT_OK);
	ASSERT_EQ(out.audio.pcm_len, 3);
	carlinkit_msg_free(&out);

	carlinkit_queue_free(&queue);
	PASS();
}

static void test_queue_free_pending(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in;
	int i;

	TEST(queue_free_pending);
	carlinkit_queue_init(&queue);

	/* Push several messages then free without popping */
	for (i = 0; i < 10; i++) {
		in.type = CARLINKIT_MSG_STATE;
		in.state = CARLINKIT_STATE_CONNECTED;
		carlinkit_queue_push(&queue, &in);
	}

	carlinkit_queue_free(&queue);
	/* No crash = pass */
	PASS();
}

static void test_queue_overflow_newest_retained(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg in, out;
	int i;

	TEST(queue_overflow_newest_retained);
	carlinkit_queue_init(&queue);

	/* Fill queue */
	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE; i++) {
		in.type = CARLINKIT_MSG_STATE;
		in.state = CARLINKIT_STATE_DISCONNECTED;
		carlinkit_queue_push(&queue, &in);
	}

	/* Push a distinctive message that should be retained as newest */
	in.type = CARLINKIT_MSG_DISCONNECT;
	in.disconnect = CARLINKIT_DISCONNECT_UNPLUGGED;
	carlinkit_queue_push(&queue, &in);

	/* Drain to the last message */
	for (i = 0; i < CARLINKIT_QUEUE_MAX_SIZE - 1; i++)
		carlinkit_queue_pop(&queue, &out, 0);

	/* Last message should be our distinctive one */
	carlinkit_queue_pop(&queue, &out, 0);
	ASSERT_EQ(out.type, CARLINKIT_MSG_DISCONNECT);
	ASSERT_EQ(out.disconnect, CARLINKIT_DISCONNECT_UNPLUGGED);

	carlinkit_queue_free(&queue);
	PASS();
}

#define THREADED_MESSAGES 20000

static void *producer_thread(void *arg)
{
	struct carlinkit_msg_queue *queue = arg;
	struct carlinkit_msg msg = { 0 };
	uint32_t i;

	msg.type = CARLINKIT_MSG_COMMAND;
	for (i = 1; i <= THREADED_MESSAGES; i++) {
		msg.command = i;
		carlinkit_queue_push(queue, &msg);
	}
	carlinkit_queue_close(queue);

	return NULL;
}

/*
 * One thread pushes while another pops.  What arrives is in order, and with
 * what the full queue dropped it adds up to what was pushed.
 */
static void test_queue_threads(void)
{
	struct carlinkit_msg_queue queue;
	struct carlinkit_msg msg;
	pthread_t producer;
	uint32_t received = 0;
	uint32_t last = 0;
	bool in_order = true;

	TEST(queue_threads);
	carlinkit_queue_init(&queue);
	pthread_create(&producer, NULL, producer_thread, &queue);

	/* A closed queue hands out what it holds and then says so */
	while (carlinkit_queue_pop(&queue, &msg, 1000) == CARLINKIT_OK) {
		if (msg.type != CARLINKIT_MSG_COMMAND || msg.command <= last)
			in_order = false;
		last = msg.command;
		received++;
	}
	pthread_join(producer, NULL);

	ASSERT_TRUE(in_order);
	ASSERT_EQ(last, THREADED_MESSAGES);
	ASSERT_EQ(received + queue.drops, THREADED_MESSAGES);

	carlinkit_queue_free(&queue);
	PASS();
}

void test_queue(void)
{
	test_queue_push_pop();
	test_queue_empty_pop();
	test_queue_fifo_order();
	test_queue_overflow_drops();
	test_queue_reset_forgets_drops();
	test_queue_overflow_newest_retained();
	test_queue_overflow_keeps_notifications();
	test_queue_overflow_drops_audio_anywhere();
	test_queue_free_pending();
	test_queue_threads();
}
