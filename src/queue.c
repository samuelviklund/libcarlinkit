/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Message queue implementation
 */

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>

#include "internal.h"

/*
 * Initialize message queue
 */
int carlinkit_queue_init(struct carlinkit_msg_queue *queue)
{
	pthread_condattr_t cattr;
	int ret;

	memset(queue, 0, sizeof(*queue));

	ret = pthread_mutex_init(&queue->lock, NULL);
	if (ret != 0)
		return CARLINKIT_ERR_THREAD;

	pthread_condattr_init(&cattr);
	pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
	ret = pthread_cond_init(&queue->not_empty, &cattr);
	pthread_condattr_destroy(&cattr);
	if (ret != 0) {
		pthread_mutex_destroy(&queue->lock);
		return CARLINKIT_ERR_THREAD;
	}

	return CARLINKIT_OK;
}

/*
 * Free all pending messages (caller must hold the queue lock)
 */
static void discard_messages(struct carlinkit_msg_queue *queue)
{
	struct carlinkit_msg_node *node;
	struct carlinkit_msg_node *next;

	node = queue->head;
	while (node) {
		next = node->next;
		carlinkit_msg_free(&node->msg);
		free(node);
		node = next;
	}

	queue->head = NULL;
	queue->tail = NULL;
	queue->count = 0;
	queue->overflowing = false;
}

/*
 * Free message queue
 */
void carlinkit_queue_free(struct carlinkit_msg_queue *queue)
{
	if (!queue)
		return;

	pthread_mutex_lock(&queue->lock);
	discard_messages(queue);
	pthread_mutex_unlock(&queue->lock);

	pthread_cond_destroy(&queue->not_empty);
	pthread_mutex_destroy(&queue->lock);
}

/*
 * Wake all receivers.  Until the queue is reset, popping returns what is left
 * and then CARLINKIT_ERR_NOT_CONNECTED instead of waiting.
 */
void carlinkit_queue_close(struct carlinkit_msg_queue *queue)
{
	pthread_mutex_lock(&queue->lock);
	queue->closed = true;
	pthread_cond_broadcast(&queue->not_empty);
	pthread_mutex_unlock(&queue->lock);
}

/*
 * Reopen the queue for a new session, without messages from the last one
 */
void carlinkit_queue_reset(struct carlinkit_msg_queue *queue)
{
	pthread_mutex_lock(&queue->lock);
	discard_messages(queue);
	queue->closed = false;
	queue->drops = 0;
	pthread_mutex_unlock(&queue->lock);
}

/*
 * Start counting dropped messages anew
 */
void carlinkit_queue_reset_drops(struct carlinkit_msg_queue *queue)
{
	pthread_mutex_lock(&queue->lock);
	queue->drops = 0;
	pthread_mutex_unlock(&queue->lock);
}

/*
 * Video and audio data.  There is much of it, and losing some does less harm
 * than losing a notification such as a phone or a disconnect.
 */
static bool is_stream_data(const struct carlinkit_msg *msg)
{
	return msg->type == CARLINKIT_MSG_VIDEO ||
	       msg->type == CARLINKIT_MSG_AUDIO;
}

/*
 * Take the oldest video or audio message out of the queue (caller must hold
 * the queue lock).  Returns NULL when there is none.
 */
static struct carlinkit_msg_node *
take_oldest_stream_data(struct carlinkit_msg_queue *queue)
{
	struct carlinkit_msg_node *prev = NULL;
	struct carlinkit_msg_node *node = queue->head;

	while (node && !is_stream_data(&node->msg)) {
		prev = node;
		node = node->next;
	}
	if (!node)
		return NULL;

	if (prev)
		prev->next = node->next;
	else
		queue->head = node->next;
	if (queue->tail == node)
		queue->tail = prev;
	queue->count--;

	return node;
}

/*
 * Push message to queue
 *
 * A full queue makes room by dropping its oldest video or audio message.  When
 * it only holds other messages, new video or audio is dropped instead, and any
 * other new message replaces the oldest one.
 */
int carlinkit_queue_push(struct carlinkit_msg_queue *queue,
			 const struct carlinkit_msg *msg)
{
	struct carlinkit_msg_node *node;
	struct carlinkit_msg_node *old = NULL;
	bool first_drop = false;

	node = calloc(1, sizeof(*node));
	if (!node)
		return CARLINKIT_ERR_NOMEM;

	/* Copy message */
	node->msg = *msg;
	node->next = NULL;

	pthread_mutex_lock(&queue->lock);

	if (queue->count >= CARLINKIT_QUEUE_MAX_SIZE && queue->head) {
		old = take_oldest_stream_data(queue);
		if (!old && is_stream_data(msg)) {
			old = node;
			node = NULL;
		} else if (!old) {
			old = queue->head;
			queue->head = old->next;
			if (!queue->head)
				queue->tail = NULL;
			queue->count--;
		}
		queue->drops++;
		first_drop = !queue->overflowing;
		queue->overflowing = true;
	}

	if (node) {
		if (queue->tail)
			queue->tail->next = node;
		else
			queue->head = node;
		queue->tail = node;
		queue->count++;
		pthread_cond_signal(&queue->not_empty);
	}

	pthread_mutex_unlock(&queue->lock);

	if (old) {
		carlinkit_msg_free(&old->msg);
		free(old);
	}
	if (first_drop)
		log_warn("message queue full, dropping messages");

	return CARLINKIT_OK;
}

/*
 * Pop message from queue
 */
int carlinkit_queue_pop(struct carlinkit_msg_queue *queue,
			struct carlinkit_msg *msg, int timeout_ms)
{
	struct carlinkit_msg_node *node;
	struct timespec ts;
	int ret;

	pthread_mutex_lock(&queue->lock);

	/* Wait for message */
	if (timeout_ms < 0) {
		while (!queue->head && !queue->closed) {
			ret = pthread_cond_wait(&queue->not_empty,
						&queue->lock);
			if (ret != 0) {
				pthread_mutex_unlock(&queue->lock);
				return CARLINKIT_ERR_THREAD;
			}
		}
	} else if (timeout_ms > 0) {
		clock_gettime(CLOCK_MONOTONIC, &ts);
		ts.tv_sec += timeout_ms / 1000;
		ts.tv_nsec += (timeout_ms % 1000) * 1000000;
		if (ts.tv_nsec >= 1000000000) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000;
		}

		while (!queue->head && !queue->closed) {
			ret = pthread_cond_timedwait(&queue->not_empty,
						     &queue->lock, &ts);
			if (ret == ETIMEDOUT) {
				pthread_mutex_unlock(&queue->lock);
				return CARLINKIT_ERR_TIMEOUT;
			}
			if (ret != 0) {
				pthread_mutex_unlock(&queue->lock);
				return CARLINKIT_ERR_THREAD;
			}
		}
	}

	if (!queue->head) {
		ret = queue->closed ? CARLINKIT_ERR_NOT_CONNECTED :
				      CARLINKIT_ERR_TIMEOUT;
		pthread_mutex_unlock(&queue->lock);
		return ret;
	}

	/* Remove from queue */
	node = queue->head;
	queue->head = node->next;
	if (!queue->head) {
		queue->tail = NULL;
		queue->overflowing = false;
	}
	queue->count--;

	pthread_mutex_unlock(&queue->lock);

	/* Return message */
	*msg = node->msg;
	free(node);

	return CARLINKIT_OK;
}
