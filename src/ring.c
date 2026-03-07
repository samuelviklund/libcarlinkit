/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Ring buffer implementation
 */

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>

#include "internal.h"

/*
 * Initialize ring buffer
 */
int carlinkit_ring_init(struct carlinkit_ring *ring, size_t size)
{
	int ret;

	memset(ring, 0, sizeof(*ring));

	ring->data = malloc(size);
	if (!ring->data)
		return CARLINKIT_ERR_NOMEM;

	ring->size = size;
	ring->head = 0;
	ring->tail = 0;

	ret = pthread_mutex_init(&ring->lock, NULL);
	if (ret != 0) {
		free(ring->data);
		return CARLINKIT_ERR_THREAD;
	}

	ret = pthread_cond_init(&ring->not_empty, NULL);
	if (ret != 0) {
		pthread_mutex_destroy(&ring->lock);
		free(ring->data);
		return CARLINKIT_ERR_THREAD;
	}

	ret = pthread_cond_init(&ring->not_full, NULL);
	if (ret != 0) {
		pthread_cond_destroy(&ring->not_empty);
		pthread_mutex_destroy(&ring->lock);
		free(ring->data);
		return CARLINKIT_ERR_THREAD;
	}

	return CARLINKIT_OK;
}

/*
 * Free ring buffer
 */
void carlinkit_ring_free(struct carlinkit_ring *ring)
{
	if (!ring)
		return;

	pthread_cond_destroy(&ring->not_full);
	pthread_cond_destroy(&ring->not_empty);
	pthread_mutex_destroy(&ring->lock);
	free(ring->data);
	memset(ring, 0, sizeof(*ring));
}

/*
 * Get available data (no lock)
 */
static size_t ring_available_unlocked(struct carlinkit_ring *ring)
{
	if (ring->head >= ring->tail)
		return ring->head - ring->tail;
	else
		return ring->size - ring->tail + ring->head;
}

/*
 * Get available space (no lock)
 */
static size_t ring_space_unlocked(struct carlinkit_ring *ring)
{
	return ring->size - ring_available_unlocked(ring) - 1;
}

/*
 * Write data to ring buffer
 */
size_t carlinkit_ring_write(struct carlinkit_ring *ring, const uint8_t *data,
			    size_t len)
{
	size_t space;
	size_t to_end;
	size_t first;
	size_t second;

	pthread_mutex_lock(&ring->lock);

	space = ring_space_unlocked(ring);
	if (len > space)
		len = space;

	if (len == 0) {
		pthread_mutex_unlock(&ring->lock);
		return 0;
	}

	to_end = ring->size - ring->head;

	if (len <= to_end) {
		memcpy(ring->data + ring->head, data, len);
		ring->head += len;
		if (ring->head >= ring->size)
			ring->head = 0;
	} else {
		first = to_end;
		second = len - first;
		memcpy(ring->data + ring->head, data, first);
		memcpy(ring->data, data + first, second);
		ring->head = second;
	}

	pthread_cond_signal(&ring->not_empty);
	pthread_mutex_unlock(&ring->lock);

	return len;
}

/*
 * Read data from ring buffer
 */
size_t carlinkit_ring_read(struct carlinkit_ring *ring, uint8_t *data,
			   size_t len)
{
	size_t available;
	size_t to_end;
	size_t first;
	size_t second;

	pthread_mutex_lock(&ring->lock);

	available = ring_available_unlocked(ring);
	if (len > available)
		len = available;

	if (len == 0) {
		pthread_mutex_unlock(&ring->lock);
		return 0;
	}

	to_end = ring->size - ring->tail;

	if (len <= to_end) {
		memcpy(data, ring->data + ring->tail, len);
		ring->tail += len;
		if (ring->tail >= ring->size)
			ring->tail = 0;
	} else {
		first = to_end;
		second = len - first;
		memcpy(data, ring->data + ring->tail, first);
		memcpy(data + first, ring->data, second);
		ring->tail = second;
	}

	pthread_cond_signal(&ring->not_full);
	pthread_mutex_unlock(&ring->lock);

	return len;
}

/*
 * Peek data without consuming
 */
size_t carlinkit_ring_peek(struct carlinkit_ring *ring, uint8_t *data,
			   size_t len)
{
	size_t available;
	size_t to_end;
	size_t first;
	size_t second;
	size_t tail;

	pthread_mutex_lock(&ring->lock);

	available = ring_available_unlocked(ring);
	if (len > available)
		len = available;

	if (len == 0) {
		pthread_mutex_unlock(&ring->lock);
		return 0;
	}

	tail = ring->tail;
	to_end = ring->size - tail;

	if (len <= to_end) {
		memcpy(data, ring->data + tail, len);
	} else {
		first = to_end;
		second = len - first;
		memcpy(data, ring->data + tail, first);
		memcpy(data + first, ring->data, second);
	}

	pthread_mutex_unlock(&ring->lock);

	return len;
}

/*
 * Skip data without reading
 */
size_t carlinkit_ring_skip(struct carlinkit_ring *ring, size_t len)
{
	size_t available;

	pthread_mutex_lock(&ring->lock);

	available = ring_available_unlocked(ring);
	if (len > available)
		len = available;

	ring->tail = (ring->tail + len) % ring->size;

	pthread_cond_signal(&ring->not_full);
	pthread_mutex_unlock(&ring->lock);

	return len;
}

/*
 * Get available data
 */
size_t carlinkit_ring_available(struct carlinkit_ring *ring)
{
	size_t available;

	pthread_mutex_lock(&ring->lock);
	available = ring_available_unlocked(ring);
	pthread_mutex_unlock(&ring->lock);

	return available;
}

/*
 * Get available space
 */
size_t carlinkit_ring_space(struct carlinkit_ring *ring)
{
	size_t space;

	pthread_mutex_lock(&ring->lock);
	space = ring_space_unlocked(ring);
	pthread_mutex_unlock(&ring->lock);

	return space;
}

/*
 * Wait for data with timeout
 */
int carlinkit_ring_wait_data(struct carlinkit_ring *ring, int timeout_ms)
{
	struct timespec ts;
	int ret;

	pthread_mutex_lock(&ring->lock);

	if (ring_available_unlocked(ring) > 0) {
		pthread_mutex_unlock(&ring->lock);
		return CARLINKIT_OK;
	}

	if (timeout_ms < 0) {
		/* Wait indefinitely */
		while (ring_available_unlocked(ring) == 0) {
			ret = pthread_cond_wait(&ring->not_empty, &ring->lock);
			if (ret != 0) {
				pthread_mutex_unlock(&ring->lock);
				return CARLINKIT_ERR_THREAD;
			}
		}
	} else {
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += timeout_ms / 1000;
		ts.tv_nsec += (timeout_ms % 1000) * 1000000;
		if (ts.tv_nsec >= 1000000000) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000;
		}

		while (ring_available_unlocked(ring) == 0) {
			ret = pthread_cond_timedwait(&ring->not_empty,
						     &ring->lock, &ts);
			if (ret == ETIMEDOUT) {
				pthread_mutex_unlock(&ring->lock);
				return CARLINKIT_ERR_TIMEOUT;
			}
			if (ret != 0) {
				pthread_mutex_unlock(&ring->lock);
				return CARLINKIT_ERR_THREAD;
			}
		}
	}

	pthread_mutex_unlock(&ring->lock);
	return CARLINKIT_OK;
}
