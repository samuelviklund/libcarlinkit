/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - H.264 NAL unit parser
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"

#define NAL_PARSER_INITIAL_SIZE	(256 * 1024)

/*
 * Initialize NAL parser
 */
int carlinkit_nal_parser_init(struct carlinkit_nal_parser *parser)
{
	memset(parser, 0, sizeof(*parser));

	parser->buffer = malloc(NAL_PARSER_INITIAL_SIZE);
	if (!parser->buffer)
		return CARLINKIT_ERR_NOMEM;

	parser->buffer_size = NAL_PARSER_INITIAL_SIZE;
	parser->buffer_len = 0;
	parser->scan_pos = 0;

	return CARLINKIT_OK;
}

/*
 * Free NAL parser
 */
void carlinkit_nal_parser_free(struct carlinkit_nal_parser *parser)
{
	if (!parser)
		return;

	free(parser->buffer);
	memset(parser, 0, sizeof(*parser));
}

/*
 * Reset NAL parser state
 */
void carlinkit_nal_parser_reset(struct carlinkit_nal_parser *parser)
{
	if (!parser)
		return;

	parser->buffer_len = 0;
	parser->scan_pos = 0;
}

/*
 * Find start code at position
 * Returns:
 *  3 if 3-byte start code (00 00 01) found
 *  4 if 4-byte start code (00 00 00 01) found
 *  0 if no start code
 */
static int find_start_code_at(const uint8_t *data, size_t len, size_t pos)
{
	if (pos + 4 <= len) {
		if (data[pos] == 0 && data[pos + 1] == 0 &&
		    data[pos + 2] == 0 && data[pos + 3] == 1) {
			return 4;
		}
	}

	if (pos + 3 <= len) {
		if (data[pos] == 0 && data[pos + 1] == 0 && data[pos + 2] == 1) {
			return 3;
		}
	}

	return 0;
}

/*
 * Find next start code starting from pos
 * Returns position of start code, or len if not found
 */
static size_t find_next_start_code(const uint8_t *data, size_t len, size_t pos)
{
	size_t i;

	for (i = pos; i + 2 < len; i++) {
		/* Quick check for 0x00 */
		if (data[i] != 0)
			continue;

		if (find_start_code_at(data, len, i) > 0)
			return i;
	}

	return len;
}

/*
 * Feed data to parser
 */
int carlinkit_nal_parser_feed(struct carlinkit_nal_parser *parser,
			      const uint8_t *data, size_t len)
{
	size_t new_size;
	uint8_t *new_buf;

	if (!parser || !data || len == 0)
		return CARLINKIT_ERR_INVALID_PARAM;

	/* Grow buffer if needed */
	if (parser->buffer_len + len > parser->buffer_size) {
		new_size = parser->buffer_size * 2;
		while (new_size < parser->buffer_len + len)
			new_size *= 2;

		new_buf = realloc(parser->buffer, new_size);
		if (!new_buf) {
			log_error("failed to grow NAL buffer");
			return CARLINKIT_ERR_NOMEM;
		}

		parser->buffer = new_buf;
		parser->buffer_size = new_size;
	}

	/* Append data */
	memcpy(parser->buffer + parser->buffer_len, data, len);
	parser->buffer_len += len;

	return CARLINKIT_OK;
}

/*
 * Get next complete NAL unit
 *
 * Returns:
 *   CARLINKIT_OK if NAL unit found (data/len/type filled in)
 *   CARLINKIT_ERR_TIMEOUT if no complete NAL unit available yet
 *   Other error on failure
 *
 * Note: nal_data points into internal buffer and is valid until next
 *       call to feed() or get_unit()
 */
int carlinkit_nal_parser_get_unit(struct carlinkit_nal_parser *parser,
				  const uint8_t **nal_data, size_t *nal_len,
				  uint8_t *nal_type)
{
	size_t start_code_len;
	size_t nal_start;
	size_t next_start;
	size_t consume_len;

	if (!parser || !nal_data || !nal_len || !nal_type)
		return CARLINKIT_ERR_INVALID_PARAM;

	/* Need at least a start code + 1 byte */
	if (parser->buffer_len < 4)
		return CARLINKIT_ERR_TIMEOUT;

	/* Find first start code */
	while (parser->scan_pos < parser->buffer_len) {
		start_code_len = find_start_code_at(parser->buffer,
						    parser->buffer_len,
						    parser->scan_pos);
		if (start_code_len > 0)
			break;
		parser->scan_pos++;
	}

	/* No start code found */
	if (parser->scan_pos >= parser->buffer_len ||
	    find_start_code_at(parser->buffer, parser->buffer_len,
			       parser->scan_pos) == 0) {
		/* Discard data before scan_pos (it's garbage) */
		if (parser->scan_pos > 0 && parser->scan_pos < parser->buffer_len) {
			memmove(parser->buffer,
				parser->buffer + parser->scan_pos,
				parser->buffer_len - parser->scan_pos);
			parser->buffer_len -= parser->scan_pos;
			parser->scan_pos = 0;
		} else if (parser->scan_pos >= parser->buffer_len) {
			parser->buffer_len = 0;
			parser->scan_pos = 0;
		}
		return CARLINKIT_ERR_TIMEOUT;
	}

	/* Start of NAL data (after start code) */
	start_code_len = find_start_code_at(parser->buffer, parser->buffer_len,
					    parser->scan_pos);
	nal_start = parser->scan_pos + start_code_len;

	/* Need at least one byte after start code */
	if (nal_start >= parser->buffer_len)
		return CARLINKIT_ERR_TIMEOUT;

	/* Find next start code (end of this NAL) */
	next_start = find_next_start_code(parser->buffer, parser->buffer_len,
					  nal_start);

	/* If we didn't find another start code, the NAL is incomplete */
	if (next_start >= parser->buffer_len)
		return CARLINKIT_ERR_TIMEOUT;

	/* Extract NAL unit */
	*nal_data = parser->buffer + nal_start;
	*nal_len = next_start - nal_start;
	*nal_type = parser->buffer[nal_start] & 0x1F;

	/* Remove trailing zeros from NAL */
	while (*nal_len > 1 && (*nal_data)[*nal_len - 1] == 0)
		(*nal_len)--;

	log_trace("NAL unit: type=%u len=%zu", *nal_type, *nal_len);

	/* Move remaining data to front of buffer */
	consume_len = next_start;
	if (consume_len < parser->buffer_len) {
		memmove(parser->buffer,
			parser->buffer + consume_len,
			parser->buffer_len - consume_len);
		parser->buffer_len -= consume_len;
	} else {
		parser->buffer_len = 0;
	}
	parser->scan_pos = 0;

	return CARLINKIT_OK;
}
