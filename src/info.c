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

void carlinkit_info_paired_free(struct carlinkit_paired_phone *paired,
				size_t count)
{
	size_t i;

	for (i = 0; i < count; i++) {
		free((void *)paired[i].bt_address);
		free((void *)paired[i].name);
		free((void *)paired[i].type);
	}
	free(paired);
}

/* Caller must hold state_lock */
static void set_paired(struct carlinkit_info *info,
		       struct carlinkit_paired_phone *paired, size_t count)
{
	carlinkit_info_paired_free(info->paired, info->paired_count);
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
	info->phone_link = CARLINKIT_LINK_UNKNOWN;
}

/*
 * Keep how the phone that was announced reaches the dongle
 */
void carlinkit_info_phone_link(struct carlinkit_ctx *ctx,
			       enum carlinkit_phone_link link)
{
	pthread_mutex_lock(&ctx->state_lock);
	ctx->info.phone_link = link;
	pthread_mutex_unlock(&ctx->state_lock);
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
 * Forget what the settings messages and the list of phones said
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
 * Forget everything one dongle said, the strings it sent in messages of
 * their own included, as when the connection to it ends
 */
void carlinkit_info_connection_reset(struct carlinkit_ctx *ctx)
{
	pthread_mutex_lock(&ctx->state_lock);
	set_string(&ctx->dongle_firmware_version, NULL);
	set_string(&ctx->dongle_bt_address, NULL);
	set_string(&ctx->dongle_bt_name, NULL);
	set_string(&ctx->dongle_wifi_name, NULL);
	pthread_mutex_unlock(&ctx->state_lock);

	carlinkit_info_reset(ctx);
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

/* As member_string(), with NULL for an empty string too */
static char *member_text(const struct json_value *json, const char *key)
{
	char *value = member_string(json, key);

	if (value && !*value) {
		free(value);
		value = NULL;
	}

	return value;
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
		address = member_text(&dev, "id");
		if (!address)
			continue;
		paired[*count].bt_address = address;
		paired[*count].name = member_text(&dev, "name");
		paired[*count].type = member_text(&dev, "type");
		(*count)++;
	}

	if (*count == 0) {
		free(paired);
		return NULL;
	}

	return paired;
}

static bool has_any(const struct json_value *json, const char *const *keys,
		    size_t count)
{
	struct json_value member;
	size_t i;

	for (i = 0; i < count; i++) {
		if (json_member(json, keys[i], &member))
			return true;
	}

	return false;
}

/*
 * Process a settings message (0x19): JSON text without a terminator.
 * Returns which parts it was about, as CARLINKIT_INFO_ flags.
 */
unsigned int carlinkit_info_settings(struct carlinkit_ctx *ctx,
				     const uint8_t *data, size_t len)
{
	static const char *const dongle_keys[] = { "boxType", "productType",
						   "hwVersion", "WiFiChannel" };
	static const char *const phone_keys[] = { "MDLinkType", "MDModel",
						  "MDOSVersion", "btMacAddr",
						  "btName" };
	unsigned int about = 0;
	struct carlinkit_info *info = &ctx->info;
	struct carlinkit_paired_phone *paired = NULL;
	struct json_value json, member;
	size_t count = 0;
	char *address;
	long channel;

	if (!json_root((const char *)data, len, &json)) {
		log_debug("box settings message without JSON");
		return 0;
	}

	if (has_any(&json, dongle_keys, ARRAY_SIZE(dongle_keys)))
		about |= CARLINKIT_INFO_DONGLE;
	if (has_any(&json, phone_keys, ARRAY_SIZE(phone_keys)))
		about |= CARLINKIT_INFO_PHONE;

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
	if (paired) {
		set_paired(info, paired, count);
		about |= CARLINKIT_INFO_PAIRED;
	}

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

	return about;
}

/*
 * This list has no types.  Give each phone the type that the list before
 * had for its address, so that what is known of a phone does not depend on
 * which kind of list came last.  Caller must hold state_lock.
 */
static void keep_types(const struct carlinkit_info *info,
		       struct carlinkit_paired_phone *paired, size_t count)
{
	const struct carlinkit_paired_phone *old;
	size_t i, j;

	for (i = 0; i < count; i++) {
		for (j = 0; j < info->paired_count; j++) {
			old = &info->paired[j];
			if (!old->type || strcasecmp(old->bt_address,
						     paired[i].bt_address) != 0)
				continue;
			paired[i].type = strdup(old->type);
			break;
		}
	}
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
 * is left out, such as the zero byte after the last one.  The list takes
 * the place of the one before, of which only the types are kept.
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

		paired[count].bt_address =
			strndup((const char *)line, ADDRESS_LEN);
		if (!paired[count].bt_address)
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
	keep_types(&ctx->info, paired, count);
	set_paired(&ctx->info, paired, count);
	pthread_mutex_unlock(&ctx->state_lock);

	/* Neither a name nor an address belongs in a log */
	log_debug("paired devices: %zu", count);
}

/* Returns false if there is no memory for the copy */
static bool dup_string(const char **out, const char *str)
{
	*out = str ? strdup(str) : NULL;

	return !str || *out;
}

/*
 * Copy what is known of the dongle.  Returns false if memory ran out, with
 * the copy in part; free it either way.
 */
bool carlinkit_info_dongle_snapshot(struct carlinkit_ctx *ctx,
				    struct carlinkit_dongle_info *out)
{
	const struct carlinkit_info *info = &ctx->info;
	bool ok;

	memset(out, 0, sizeof(*out));

	pthread_mutex_lock(&ctx->state_lock);
	ok = dup_string(&out->firmware_version, ctx->dongle_firmware_version);
	ok = dup_string(&out->bt_address, ctx->dongle_bt_address) && ok;
	ok = dup_string(&out->bt_name, ctx->dongle_bt_name) && ok;
	ok = dup_string(&out->wifi_name, ctx->dongle_wifi_name) && ok;
	ok = dup_string(&out->box_type, info->box_type) && ok;
	ok = dup_string(&out->product_type, info->product_type) && ok;
	ok = dup_string(&out->hw_version, info->hw_version) && ok;
	out->wifi_channel = info->wifi_channel;
	pthread_mutex_unlock(&ctx->state_lock);

	return ok;
}

/*
 * Copy what is known of the phone that is connected, as above
 */
bool carlinkit_info_phone_snapshot(struct carlinkit_ctx *ctx,
				   struct carlinkit_phone_info *out)
{
	const struct carlinkit_info *info = &ctx->info;
	bool ok;

	memset(out, 0, sizeof(*out));

	pthread_mutex_lock(&ctx->state_lock);
	ok = dup_string(&out->link_type, info->phone_link_type);
	ok = dup_string(&out->model, info->phone_model) && ok;
	ok = dup_string(&out->os_version, info->phone_os_version) && ok;
	ok = dup_string(&out->bt_address, info->phone_address) && ok;
	ok = dup_string(&out->bt_name, info->phone_name) && ok;
	out->link = info->phone_link;
	pthread_mutex_unlock(&ctx->state_lock);

	return ok;
}

/*
 * Copy the list of paired phones, as above
 */
bool carlinkit_info_paired_snapshot(struct carlinkit_ctx *ctx,
				    struct carlinkit_paired_phone **phones,
				    size_t *count)
{
	const struct carlinkit_info *info = &ctx->info;
	const struct carlinkit_paired_phone *from;
	struct carlinkit_paired_phone *copy;
	bool ok = true;
	size_t i;

	*phones = NULL;
	*count = 0;

	pthread_mutex_lock(&ctx->state_lock);
	if (!info->paired_count) {
		pthread_mutex_unlock(&ctx->state_lock);
		return true;
	}

	copy = calloc(info->paired_count, sizeof(*copy));
	if (!copy) {
		pthread_mutex_unlock(&ctx->state_lock);
		return false;
	}

	for (i = 0; i < info->paired_count; i++) {
		from = &info->paired[i];
		ok = dup_string(&copy[i].bt_address, from->bt_address) && ok;
		ok = dup_string(&copy[i].name, from->name) && ok;
		ok = dup_string(&copy[i].type, from->type) && ok;
	}
	*phones = copy;
	*count = info->paired_count;
	pthread_mutex_unlock(&ctx->state_lock);

	return ok;
}
