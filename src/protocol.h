/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - Wire protocol definitions
 *
 * Internal header - not part of public API
 */

#ifndef CARLINKIT_PROTOCOL_H
#define CARLINKIT_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>
#include <endian.h>

/*
 * USB identifiers
 */
#define CARLINKIT_USB_VENDOR_ID	     0x1314
#define CARLINKIT_USB_PRODUCT_ID_MIN 0x1520
#define CARLINKIT_USB_PRODUCT_ID_MAX 0x152F

/*
 * Buffer sizes
 */
#define CARLINKIT_USB_BUFFER_SIZE (16 * 1024)

/*
 * Protocol magic values
 */
#define CARLINKIT_MAGIC		  0x55AA55AA
#define CARLINKIT_MAGIC_ENCRYPTED 0x55BB55BB

/*
 * Message header (16 bytes)
 *
 * All fields are little-endian.
 * The type_check field is the bitwise NOT of the type field.
 */
struct carlinkit_header {
	uint32_t magic;
	uint32_t length;
	uint32_t type;
	uint32_t type_check; /* type ^ 0xFFFFFFFF */
} __attribute__((packed));

static inline uint32_t carlinkit_get_magic(const struct carlinkit_header *hdr)
{
	return le32toh(hdr->magic);
}

static inline bool carlinkit_magic_valid(const struct carlinkit_header *hdr)
{
	uint32_t m = carlinkit_get_magic(hdr);

	return m == CARLINKIT_MAGIC || m == CARLINKIT_MAGIC_ENCRYPTED;
}

static inline uint32_t carlinkit_get_length(const struct carlinkit_header *hdr)
{
	return le32toh(hdr->length);
}

static inline uint32_t carlinkit_get_type(const struct carlinkit_header *hdr)
{
	return le32toh(hdr->type);
}

static inline uint32_t
carlinkit_get_type_check(const struct carlinkit_header *hdr)
{
	return le32toh(hdr->type_check);
}

static inline void carlinkit_set_magic(struct carlinkit_header *hdr, uint32_t v)
{
	hdr->magic = htole32(v);
}

static inline void carlinkit_set_length(struct carlinkit_header *hdr,
					uint32_t v)
{
	hdr->length = htole32(v);
}

static inline void carlinkit_set_type(struct carlinkit_header *hdr,
				      uint32_t type)
{
	hdr->type = htole32(type);
	hdr->type_check = htole32(type ^ 0xFFFFFFFF);
}

/*
 * Message types (from node-carplay common.ts)
 */
#define CARLINKIT_WIRE_OPEN		 0x01
#define CARLINKIT_WIRE_PLUGGED		 0x02
#define CARLINKIT_WIRE_PHASE		 0x03
#define CARLINKIT_WIRE_UNPLUGGED	 0x04
#define CARLINKIT_WIRE_TOUCH		 0x05
#define CARLINKIT_WIRE_VIDEO		 0x06
#define CARLINKIT_WIRE_AUDIO		 0x07
#define CARLINKIT_WIRE_COMMAND		 0x08
#define CARLINKIT_WIRE_KEY		 0x09
#define CARLINKIT_WIRE_BT_ADDR		 0x0A
#define CARLINKIT_WIRE_MIC_DATA		 0x0C
#define CARLINKIT_WIRE_BT_DEVICE_NAME	 0x0D
#define CARLINKIT_WIRE_WIFI_DEVICE_NAME	 0x0E
#define CARLINKIT_WIRE_DISCONNECT_PHONE	 0x0F
#define CARLINKIT_WIRE_BT_PAIRED_LIST	 0x12
#define CARLINKIT_WIRE_MANUFACTURER_INFO 0x14
#define CARLINKIT_WIRE_CLOSE_DONGLE	 0x15
#define CARLINKIT_WIRE_MULTITOUCH	 0x17
#define CARLINKIT_WIRE_HICAR_LINK	 0x18
#define CARLINKIT_WIRE_BOX_SETTINGS	 0x19
#define CARLINKIT_WIRE_MEDIA		 0x2A
#define CARLINKIT_WIRE_FILE		 0x99
#define CARLINKIT_WIRE_HEARTBEAT	 0xAA
#define CARLINKIT_WIRE_SOFTWARE_VERSION	 0xCC

/*
 * Open message flags
 */
#define CARLINKIT_OPEN_INIT  0x01
#define CARLINKIT_OPEN_ACK   0x02
#define CARLINKIT_OPEN_START 0x03
#define CARLINKIT_OPEN_STOP  0x04

/*
 * Command values (from node-carplay CommandMapping)
 */
#define CARLINKIT_CMD_INVALID		    0
#define CARLINKIT_CMD_START_RECORD_AUDIO    1
#define CARLINKIT_CMD_STOP_RECORD_AUDIO	    2
#define CARLINKIT_CMD_REQUEST_HOST_UI	    3
#define CARLINKIT_CMD_SIRI		    5
#define CARLINKIT_CMD_MIC		    7
#define CARLINKIT_CMD_FRAME		    12
#define CARLINKIT_CMD_BOX_MIC		    15
#define CARLINKIT_CMD_ENABLE_NIGHT_MODE	    16
#define CARLINKIT_CMD_DISABLE_NIGHT_MODE    17
#define CARLINKIT_CMD_AUDIO_TRANSFER_ON	    22
#define CARLINKIT_CMD_AUDIO_TRANSFER_OFF    23
#define CARLINKIT_CMD_WIFI_24G		    24
#define CARLINKIT_CMD_WIFI_5G		    25
#define CARLINKIT_CMD_LEFT		    100
#define CARLINKIT_CMD_RIGHT		    101
#define CARLINKIT_CMD_SELECT_DOWN	    104
#define CARLINKIT_CMD_SELECT_UP		    105
#define CARLINKIT_CMD_BACK		    106
#define CARLINKIT_CMD_UP		    113
#define CARLINKIT_CMD_DOWN		    114
#define CARLINKIT_CMD_HOME		    200
#define CARLINKIT_CMD_PLAY		    201
#define CARLINKIT_CMD_PAUSE		    202
#define CARLINKIT_CMD_PLAY_OR_PAUSE	    203
#define CARLINKIT_CMD_NEXT		    204
#define CARLINKIT_CMD_PREV		    205
#define CARLINKIT_CMD_ACCEPT_PHONE	    300
#define CARLINKIT_CMD_REJECT_PHONE	    301
#define CARLINKIT_CMD_REQUEST_VIDEO_FOCUS   500
#define CARLINKIT_CMD_RELEASE_VIDEO_FOCUS   501
#define CARLINKIT_CMD_WIFI_ENABLE	    1000
#define CARLINKIT_CMD_AUTO_CONNECT_ENABLE   1001
#define CARLINKIT_CMD_WIFI_CONNECT	    1002
#define CARLINKIT_CMD_SCANNING_DEVICE	    1003
#define CARLINKIT_CMD_DEVICE_FOUND	    1004
#define CARLINKIT_CMD_DEVICE_NOT_FOUND	    1005
#define CARLINKIT_CMD_CONNECT_DEVICE_FAILED 1006
#define CARLINKIT_CMD_BT_CONNECTED	    1007
#define CARLINKIT_CMD_BT_DISCONNECTED	    1008
#define CARLINKIT_CMD_WIFI_CONNECTED	    1009
#define CARLINKIT_CMD_WIFI_DISCONNECTED	    1010
#define CARLINKIT_CMD_BT_PAIR_START	    1011
#define CARLINKIT_CMD_WIFI_PAIR		    1012

/*
 * Audio channel types (flags field of AUDIO message)
 */
#define CARLINKIT_AUDIO_WIRE_MEDIA 0x01
#define CARLINKIT_AUDIO_WIRE_NAV   0x02
#define CARLINKIT_AUDIO_WIRE_SIRI  0x03
#define CARLINKIT_AUDIO_WIRE_PHONE 0x04

/*
 * Audio command values (1-byte payload in AUDIO message)
 */
#define CARLINKIT_AUDIO_CMD_OUTPUT_START    1
#define CARLINKIT_AUDIO_CMD_OUTPUT_STOP	    2
#define CARLINKIT_AUDIO_CMD_INPUT_CONFIG    3
#define CARLINKIT_AUDIO_CMD_PHONECALL_START 4
#define CARLINKIT_AUDIO_CMD_PHONECALL_STOP  5
#define CARLINKIT_AUDIO_CMD_NAVI_START	    6
#define CARLINKIT_AUDIO_CMD_NAVI_STOP	    7
#define CARLINKIT_AUDIO_CMD_SIRI_START	    8
#define CARLINKIT_AUDIO_CMD_SIRI_STOP	    9
#define CARLINKIT_AUDIO_CMD_MEDIA_START	    10
#define CARLINKIT_AUDIO_CMD_MEDIA_STOP	    11
#define CARLINKIT_AUDIO_CMD_ALERT_START	    12
#define CARLINKIT_AUDIO_CMD_ALERT_STOP	    13

/*
 * Phone type values (flags field of PHONE_TYPE message)
 */
#define CARLINKIT_PHONE_WIRE_ANDROID_MIRROR 0x01
#define CARLINKIT_PHONE_WIRE_CARPLAY	    0x03
#define CARLINKIT_PHONE_WIRE_IPHONE_MIRROR  0x04
#define CARLINKIT_PHONE_WIRE_AA		    0x05
#define CARLINKIT_PHONE_WIRE_HICAR	    0x06

/*
 * Configuration payload
 */
struct carlinkit_config_payload {
	uint32_t width;
	uint32_t height;
	uint32_t fps;
	uint32_t format;
	uint32_t packet_max;
	uint32_t ibox_version;
	uint32_t phone_work_mode;
} __attribute__((packed));

/*
 * Video data header (in payload)
 */
struct carlinkit_video_header {
	uint32_t width;
	uint32_t height;
	uint32_t flags;
	uint32_t length;
	uint32_t unknown;
} __attribute__((packed));

/*
 * Audio header in payload (from node-carplay readable.ts)
 * decodeType determines sample rate/channels (see decodeTypeMap)
 */
struct carlinkit_audio_header {
	uint32_t decode_type; /* Audio format type (1-7) */
	float volume;	      /* Volume level */
	uint32_t audio_type;  /* Audio channel type */
} __attribute__((packed));

/*
 * Touch event payload
 */
struct carlinkit_touch_payload {
	uint32_t action;
	uint32_t x;
	uint32_t y;
	uint32_t flags;
} __attribute__((packed));

/*
 * Multi-touch header
 */
struct carlinkit_multitouch_header {
	uint32_t count;
} __attribute__((packed));

/*
 * Multi-touch point
 */
struct carlinkit_multitouch_point {
	uint32_t id;
	uint32_t action;
	uint32_t x;
	uint32_t y;
} __attribute__((packed));

#endif /* CARLINKIT_PROTOCOL_H */
