/* SPDX-License-Identifier: MIT */
/*
 * What the library tells an application, as lines of text
 *
 * carlinkit_record writes these lines into a recording, and the replay test
 * forms them again from the replayed session and compares.  A line holds only
 * what survives when a recording cuts payloads short and hides names: of
 * video and audio the size, of media information the length of each text.
 * Changes of state and the loss of the connection are left out, because they
 * do not come from a message of the dongle.
 */

#ifndef CARLINKIT_RECORD_EVENTS_H
#define CARLINKIT_RECORD_EVENTS_H

#include <stdio.h>
#include <string.h>

#include <carlinkit/carlinkit.h>

/* Where the lines go; set as user_data of the callbacks */
struct event_log {
	void (*line)(struct event_log *log, const char *text);
	void *user;
};

static inline int event_text_len(const char *text)
{
	return text ? (int)strlen(text) : -1;
}

static inline void event_on_video(struct carlinkit_ctx *ctx,
				  const uint8_t *nal_data, size_t nal_len,
				  uint8_t nal_type, void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;
	(void)nal_data;
	(void)nal_type;

	snprintf(text, sizeof(text), "video %zu", nal_len);
	log->line(log, text);
}

static inline void event_on_audio(struct carlinkit_ctx *ctx,
				  const struct carlinkit_audio_info *info,
				  const uint8_t *pcm_data, size_t pcm_len,
				  void *user)
{
	struct event_log *log = user;
	char text[96];

	(void)ctx;
	(void)pcm_data;

	snprintf(text, sizeof(text), "audio channel=%d rate=%u channels=%u %zu",
		 (int)info->channel, info->sample_rate, info->channels,
		 pcm_len);
	log->line(log, text);
}

static inline void event_on_audio_command(struct carlinkit_ctx *ctx,
					  enum carlinkit_audio_command command,
					  enum carlinkit_audio_channel channel,
					  void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;

	snprintf(text, sizeof(text), "audio_command %d channel=%d",
		 (int)command, (int)channel);
	log->line(log, text);
}

static inline void event_on_audio_volume(struct carlinkit_ctx *ctx,
					 enum carlinkit_audio_channel channel,
					 float volume, uint32_t duration_ms,
					 void *user)
{
	struct event_log *log = user;
	char text[96];

	(void)ctx;

	snprintf(text, sizeof(text), "audio_volume channel=%d %g over %u ms",
		 (int)channel, (double)volume, duration_ms);
	log->line(log, text);
}

static inline void event_on_media(struct carlinkit_ctx *ctx,
				  const struct carlinkit_media_info *info,
				  void *user)
{
	struct event_log *log = user;
	char text[160];

	(void)ctx;

	/* The length of each text, or -1 without one */
	snprintf(text, sizeof(text),
		 "media title=%d artist=%d album=%d app=%d duration=%u "
		 "position=%u playing=%d",
		 event_text_len(info->title), event_text_len(info->artist),
		 event_text_len(info->album), event_text_len(info->app_name),
		 info->duration_ms, info->position_ms, (int)info->is_playing);
	log->line(log, text);
}

static inline void event_on_album_cover(struct carlinkit_ctx *ctx,
					const uint8_t *data, size_t size,
					void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;
	(void)data;

	snprintf(text, sizeof(text), "album_cover %zu", size);
	log->line(log, text);
}

static inline void event_on_phone(struct carlinkit_ctx *ctx,
				  enum carlinkit_phone_type type, void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;

	snprintf(text, sizeof(text), "phone %d", (int)type);
	log->line(log, text);
}

static inline void event_on_command(struct carlinkit_ctx *ctx, uint32_t command,
				    void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;

	snprintf(text, sizeof(text), "command %u", command);
	log->line(log, text);
}

static inline void event_on_request_host_ui(struct carlinkit_ctx *ctx,
					    void *user)
{
	struct event_log *log = user;

	(void)ctx;

	log->line(log, "host_ui");
}

static inline void
event_on_dongle_info(struct carlinkit_ctx *ctx,
		     const struct carlinkit_dongle_info *info, void *user)
{
	struct event_log *log = user;

	(void)ctx;
	(void)info;

	log->line(log, "dongle_info");
}

static inline void event_on_phone_info(struct carlinkit_ctx *ctx,
				       const struct carlinkit_phone_info *info,
				       void *user)
{
	struct event_log *log = user;

	char text[64];

	(void)ctx;

	snprintf(text, sizeof(text), "phone_info %d", (int)info->link);
	log->line(log, text);
}

static inline void
event_on_paired_phones(struct carlinkit_ctx *ctx,
		       const struct carlinkit_paired_phone *phones,
		       size_t count, void *user)
{
	struct event_log *log = user;
	char text[64];

	(void)ctx;
	(void)phones;

	snprintf(text, sizeof(text), "paired_phones %zu", count);
	log->line(log, text);
}

/* Have every event that comes from a message of the dongle go to log */
static inline void event_callbacks(struct carlinkit_callbacks *callbacks,
				   struct event_log *log)
{
	callbacks->on_video = event_on_video;
	callbacks->on_audio = event_on_audio;
	callbacks->on_audio_command = event_on_audio_command;
	callbacks->on_audio_volume = event_on_audio_volume;
	callbacks->on_media = event_on_media;
	callbacks->on_album_cover = event_on_album_cover;
	callbacks->on_phone = event_on_phone;
	callbacks->on_command = event_on_command;
	callbacks->on_request_host_ui = event_on_request_host_ui;
	callbacks->on_dongle_info = event_on_dongle_info;
	callbacks->on_phone_info = event_on_phone_info;
	callbacks->on_paired_phones = event_on_paired_phones;
	callbacks->user_data = log;
}

#endif /* CARLINKIT_RECORD_EVENTS_H */
