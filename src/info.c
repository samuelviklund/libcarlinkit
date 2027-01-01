/* SPDX-License-Identifier: MIT */
/*
 * libcarlinkit - What the dongle says about itself and its phones
 *
 * The dongle describes itself and lists the phones it is paired with in a
 * settings message (0x19), and describes the phone that is connected in
 * further ones.  It also sends the list on its own (0x12).  A settings
 * message holds some of the keys, so each is merged into what is known.
 */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "internal.h"
#include "json.h"

#define ADDRESS_LEN 17

static void set_string(char **field, char *value)
{
	free(*field);
	*field = value;
}

static void free_paired(struct carlinkit_paired_phone *paired, size_t count)
{
	size_t i;

	for (i = 0; i < count; i++) {
		free(paired[i].address);
		free(paired[i].name);
		free(paired[i].type);
	}
	free(paired);
}

/* Caller must hold state_lock */
static void set_paired(struct carlinkit_info *info,
		       struct carlinkit_paired_phone *paired, size_t count)
{
	free_paired(info->paired, info->paired_count);
	info->paired = paired;
	info->paired_count = count;
}

/* Caller must hold state_lock */
static void clear_phone(struct carlinkit_info *info)
{
	set_string(&info->phone_link_type, NULL);
	set_string(&info->phone_model, NULL);
	set_string(&info->phone_os_version, NULL);
	set_string(&info->phone_address, NULL);
	set_string(&info->phone_name, NULL);
}

/*
 * Forget the phone that is connected
 */
void carlinkit_info_phone_reset(struct carlinkit_ctx *ctx)
{
	pthread_mutex_lock(&ctx->state_lock);
	clear_phone(&ctx->info);
	pthread_mutex_unlock(&ctx->state_lock);
}

/*
 * Forget everything, as when the connection to the dongle ends
 */
void carlinkit_info_reset(struct carlinkit_ctx *ctx)
{
	struct carlinkit_info *info = &ctx->info;

	pthread_mutex_lock(&ctx->state_lock);
	set_string(&info->box_type, NULL);
	set_string(&info->product_type, NULL);
	set_string(&info->hw_version, NULL);
	info->wifi_channel = 0;
	set_paired(info, NULL, 0);
	clear_phone(info);
	pthread_mutex_unlock(&ctx->state_lock);
}

/*
 * Take a string from a settings message.  A key that is absent, or holds
 * something else than a string, leaves the field as it is, and an empty
 * string clears it.
 */
static void merge_string(char **field, const struct json_value *json,
			 const char *key)
{
	struct json_value member;
	char *value;

	if (!json_member(json, key, &member))
		return;

	value = json_string(&member);
	if (!value)
		return;

	if (!*value) {
		free(value);
		value = NULL;
	}
	set_string(field, value);
}

static char *member_string(const struct json_value *json, const char *key)
{
	struct json_value member;

	return json_member(json, key, &member) ? json_string(&member) : NULL;
}

/*
 * Read DevList.  Returns the phones in it that have an address, or NULL if
 * there are none.
 */
static struct carlinkit_paired_phone *
read_dev_list(const struct json_value *list, size_t *count)
{
	struct carlinkit_paired_phone *paired;
	struct json_value dev = { 0 };
	char *address;

	*count = 0;
	paired = calloc(CARLINKIT_MAX_PAIRED, sizeof(*paired));
	if (!paired)
		return NULL;

	while (*count < CARLINKIT_MAX_PAIRED && json_next(list, &dev)) {
		address = member_string(&dev, "id");
		if (!address || !*address) {
			free(address);
			continue;
		}
		paired[*count].address = address;
		paired[*count].name = member_string(&dev, "name");
		paired[*count].type = member_string(&dev, "type");
		(*count)++;
	}

	if (*count == 0) {
		free(paired);
		return NULL;
	}

	return paired;
}

/*
 * Process a settings message (0x19): JSON text without a terminator
 */
void carlinkit_info_settings(struct carlinkit_ctx *ctx, const uint8_t *data,
			     size_t len)
{
	struct carlinkit_info *info = &ctx->info;
	struct carlinkit_paired_phone *paired = NULL;
	struct json_value json, member;
	size_t count = 0;
	char *address;
	long channel;

	if (!json_root((const char *)data, len, &json)) {
		log_debug("box settings message without JSON");
		return;
	}

	/* An empty list may be one that was not filled in: it changes nothing */
	if (json_member(&json, "DevList", &member))
		paired = read_dev_list(&member, &count);
	address = member_string(&json, "btMacAddr");

	pthread_mutex_lock(&ctx->state_lock);

	merge_string(&info->box_type, &json, "boxType");
	merge_string(&info->product_type, &json, "productType");
	merge_string(&info->hw_version, &json, "hwVersion");
	if (json_member(&json, "WiFiChannel", &member) &&
	    json_int(&member, &channel) && channel > 0 && channel <= UINT8_MAX)
		info->wifi_channel = (uint8_t)channel;
	if (paired)
		set_paired(info, paired, count);

	/*
	 * Another address is another phone.  A phone on a cable has none, so
	 * an empty one says nothing.
	 */
	if (address && *address && info->phone_address &&
	    strcasecmp(address, info->phone_address) != 0)
		clear_phone(info);
	merge_string(&info->phone_link_type, &json, "MDLinkType");
	merge_string(&info->phone_model, &json, "MDModel");
	merge_string(&info->phone_os_version, &json, "MDOSVersion");
	merge_string(&info->phone_address, &json, "btMacAddr");
	merge_string(&info->phone_name, &json, "btName");

	pthread_mutex_unlock(&ctx->state_lock);

	free(address);
	log_debug("box settings message");
}

static bool is_address(const uint8_t *text)
{
	size_t i;

	for (i = 0; i < ADDRESS_LEN; i++) {
		if (i % 3 == 2 ? text[i] != ':' : !isxdigit(text[i]))
			return false;
	}

	return true;
}

/*
 * Process the list of paired phones (0x12): a line for each, the address
 * with the name right after it.  A line that does not start with an address
 * is left out, such as the zero byte after the last one.
 */
void carlinkit_info_paired(struct carlinkit_ctx *ctx, const uint8_t *data,
			   size_t len)
{
	struct carlinkit_paired_phone *paired;
	const uint8_t *end = data + len;
	const uint8_t *line, *next;
	size_t count = 0;
	size_t line_len;

	paired = calloc(CARLINKIT_MAX_PAIRED, sizeof(*paired));
	if (!paired)
		return;

	for (line = data; line < end; line = next) {
		next = memchr(line, '\n', (size_t)(end - line));
		line_len = (size_t)((next ? next : end) - line);
		next = next ? next + 1 : end;

		if (count == CARLINKIT_MAX_PAIRED || line_len < ADDRESS_LEN ||
		    !is_address(line))
			continue;

		paired[count].address =
			strndup((const char *)line, ADDRESS_LEN);
		if (!paired[count].address)
			break;
		if (line_len > ADDRESS_LEN)
			paired[count].name =
				strndup((const char *)line + ADDRESS_LEN,
					line_len - ADDRESS_LEN);
		count++;
	}

	if (count == 0) {
		free(paired);
		paired = NULL;
	}

	pthread_mutex_lock(&ctx->state_lock);
	set_paired(&ctx->info, paired, count);
	pthread_mutex_unlock(&ctx->state_lock);

	/* Neither a name nor an address belongs in a log */
	log_debug("paired devices: %zu", count);
}
