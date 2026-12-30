/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Statistics implementation
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"

/*
 * Initialize statistics
 */
int carlinkit_stats_init(struct carlinkit_stats_internal *stats)
{
	int ret;

	memset(stats, 0, sizeof(*stats));
	ret = pthread_mutex_init(&stats->fps_lock, NULL);
	if (ret != 0)
		return CARLINKIT_ERR_THREAD;
	return CARLINKIT_OK;
}

/*
 * Reset statistics
 */
void carlinkit_stats_reset(struct carlinkit_stats_internal *stats)
{
	atomic_store(&stats->video_bytes, 0);
	atomic_store(&stats->audio_bytes, 0);
	atomic_store(&stats->video_frames, 0);
	atomic_store(&stats->audio_packets, 0);
	atomic_store(&stats->usb_read_errors, 0);
	atomic_store(&stats->usb_write_errors, 0);
	atomic_store(&stats->protocol_errors, 0);

	pthread_mutex_lock(&stats->fps_lock);
	stats->start_time_ms = carlinkit_get_time_ms();
	stats->fps_frame_count = 0;
	stats->fps_last_time_ms = stats->start_time_ms;
	stats->fps_current = 0;
	stats->fps_total_frames = 0;
	pthread_mutex_unlock(&stats->fps_lock);
}

/*
 * Record video frame
 */
void carlinkit_stats_video_frame(struct carlinkit_stats_internal *stats,
				 size_t bytes)
{
	uint64_t now;
	uint64_t elapsed;

	atomic_fetch_add(&stats->video_bytes, bytes);
	atomic_fetch_add(&stats->video_frames, 1);

	/* Update FPS */
	pthread_mutex_lock(&stats->fps_lock);

	stats->fps_frame_count++;
	stats->fps_total_frames++;

	now = carlinkit_get_time_ms();
	elapsed = now - stats->fps_last_time_ms;

	if (elapsed >= CARLINKIT_FPS_WINDOW_MS) {
		stats->fps_current =
			(uint32_t)((stats->fps_frame_count * 1000) / elapsed);
		stats->fps_frame_count = 0;
		stats->fps_last_time_ms = now;
	}

	pthread_mutex_unlock(&stats->fps_lock);
}

/*
 * Current frame rate.  The caller holds fps_lock.
 *
 * fps_current is only updated when a frame arrives, so it is out of date once
 * the window it was to be followed by has run its full length.  From then on
 * the rate is that of the frames since, which falls to zero when video stops.
 */
uint32_t
carlinkit_stats_fps_current(const struct carlinkit_stats_internal *stats,
			    uint64_t now)
{
	uint64_t elapsed;

	if (now <= stats->fps_last_time_ms)
		return stats->fps_current;

	elapsed = now - stats->fps_last_time_ms;
	if (elapsed < CARLINKIT_FPS_WINDOW_MS)
		return stats->fps_current;

	return (uint32_t)(((uint64_t)stats->fps_frame_count * 1000) / elapsed);
}

/*
 * Record audio packet
 */
void carlinkit_stats_audio_packet(struct carlinkit_stats_internal *stats,
				  size_t bytes)
{
	atomic_fetch_add(&stats->audio_bytes, bytes);
	atomic_fetch_add(&stats->audio_packets, 1);
}

/*
 * Record USB read error
 */
void carlinkit_stats_usb_read_error(struct carlinkit_stats_internal *stats)
{
	atomic_fetch_add(&stats->usb_read_errors, 1);
}

/*
 * Record USB write error
 */
void carlinkit_stats_usb_write_error(struct carlinkit_stats_internal *stats)
{
	atomic_fetch_add(&stats->usb_write_errors, 1);
}

/*
 * Record protocol error
 */
void carlinkit_stats_protocol_error(struct carlinkit_stats_internal *stats)
{
	atomic_fetch_add(&stats->protocol_errors, 1);
}
