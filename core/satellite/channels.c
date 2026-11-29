// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
#include <string.h>
#include "codeplug/codeplug.h"
#include "codeplug/zone_edit.h"
#include "radio/radio.h"
#include "satellite/channels.h"
#include "satellite/frequency.h"
#include "satellite/store.h"
#include "storage/storage.h"

#define SATELLITE_ZONE_NAME "Satellites"

static void apply_fm_profile(uint32_t catalog_id, channel_t *channel)
{
	satellite_frequency_profile_t profile;
	if (!satellite_frequency_profile(catalog_id, &profile))
		return;
	channel->rx_hz = profile.rx_hz;
	channel->tx_hz = profile.tx_hz;
	if (profile.tx_tone_tenths != 0u)
		channel->tx_tone = (subtone_t){ TONE_CTCSS, profile.tx_tone_tenths };
}

static uint8_t channel_name(const satellite_record_summary_t *record, char out[CODEPLUG_NAME_LEN + 1])
{
	uint8_t length = record->name_length;
	if (length > CODEPLUG_NAME_LEN)
		length = CODEPLUG_NAME_LEN;
	while (length > 0u && ((uint8_t)record->name[length] & 0xC0u) == 0x80u)
		length--;
	memcpy(out, record->name, length);
	out[length] = '\0';
	return length;
}

// noinline: its zone copy not in the caller's frame, under the codeplug writes (see sync_channels)
static __attribute__((noinline)) int satellite_zone(void)
{
	zone_t zone;
	for (uint16_t i = 0; i < codeplug_zone_count(); i++) {
		if (codeplug_zone(i, &zone) && strcmp(zone.name, SATELLITE_ZONE_NAME) == 0)
			return i;
	}
	return -1;
}

static bool has_channel(const zone_t *zone, const char *name)
{
	channel_t channel;
	for (uint16_t i = 0; i < zone->count; i++) {
		if (codeplug_channel(zone->channels[i], &channel) && strcmp(channel.name, name) == 0)
			return true;
	}
	return false;
}

// The zone's channel count and, with a name, whether it has a channel called so; false when the zone can't be read.
// noinline: the zone and a channel read here, not kept in sync_channels' frame (some 290 bytes) under its codeplug
// writes, the deepest path of the task that runs the storage jobs (docs/dev/stack-check.md)
static __attribute__((noinline)) bool zone_look(uint16_t index, const char *name, uint16_t *count, bool *has)
{
	zone_t zone;
	if (!codeplug_zone(index, &zone))
		return false;
	*count = zone.count;
	*has = name != NULL && has_channel(&zone, name);
	return true;
}

typedef struct {
	const char *name;
	uint16_t number;
} channel_lookup_t;

static bool find_channel(uint16_t number, const char *name, void *ctx)
{
	channel_lookup_t *lookup = ctx;
	if (name != NULL && strcmp(name, lookup->name) == 0) {
		lookup->number = number;
		return false;
	}
	return true;
}

// The zone's channels, one per stored satellite. noinline: inlined, the channel it makes lies under the zone's
// creation in satellite_channels_sync, a codeplug write as deep as its own
static __attribute__((noinline)) bool sync_channels(int index, uint8_t count)
{
	uint16_t zone_count;
	bool has;
	if (!zone_look((uint16_t)index, NULL, &zone_count, &has))
		return false;
	for (uint8_t i = 0; i < count; i++) {
		satellite_record_summary_t record;
		char name[CODEPLUG_NAME_LEN + 1];
		if (!satellite_store_summary_get(i, &record) || channel_name(&record, name) == 0u)
			return false;
		if (!zone_look((uint16_t)index, name, &zone_count, &has))
			return false;
		if (has)
			continue;
		channel_lookup_t lookup = { .name = name };
		if (!codeplug_channel_names_each(find_channel, &lookup, true))
			return false;
		if (lookup.number != 0u) {
			if (zone_edit_insert((uint16_t)index, zone_count, lookup.number) != ZONE_EDIT_OK ||
			    !zone_look((uint16_t)index, NULL, &zone_count, &has))
				return false;
			continue;
		}
		channel_t channel;
		radio_get_channel_profile(&channel);
		if (channel.rx_hz == 0u || channel.tx_hz == 0u || channel.rx_hz >= 1000000000u ||
		    channel.tx_hz >= 1000000000u || zone_count >= codeplug_zone_capacity())
			return false;
		strcpy(channel.name, name);
		channel.mode = RADIO_MODE_FM;
		channel.bw = RADIO_BW_12K5;
		channel.rx_tone = (subtone_t){ 0 };
		channel.tx_tone = (subtone_t){ 0 };
		apply_fm_profile(record.catalog_id, &channel);
		channel.rx_only = false;
		channel.contact = 0u;
		channel.listen_list = 0u;
		channel.dmr_id = 0u;
		channel.alias_tx = 0u;
		uint16_t number = codeplug_free_channel();
		if (number == 0u || zone_edit_add_new((uint16_t)index, zone_count, number, &channel) != ZONE_EDIT_OK)
			return false;
		if (!zone_look((uint16_t)index, NULL, &zone_count, &has))
			return false;
	}
	return true;
}

bool satellite_channels_sync(void)
{
	uint8_t count = satellite_store_count();
	if (count == 0u)
		return true;
	int index = satellite_zone();
	if (index < 0) {
		uint16_t created;
		if (zone_edit_new(SATELLITE_ZONE_NAME, &created) != ZONE_EDIT_OK)
			return false;
		index = created;
	}
	return sync_channels(index, count);
}

static volatile uint8_t sync_status;

static void satellite_channels_sync_job(void *ctx)
{
	(void)ctx;
	sync_status = satellite_channels_sync() ? SATELLITE_CHANNELS_SYNC_COMPLETE :
		SATELLITE_CHANNELS_SYNC_FAILED;
}

bool satellite_channels_sync_schedule(void)
{
	if (sync_status == SATELLITE_CHANNELS_SYNC_RUNNING)
		return false;
	sync_status = SATELLITE_CHANNELS_SYNC_RUNNING;
	if (!storage_job_post(satellite_channels_sync_job, NULL)) {
		sync_status = SATELLITE_CHANNELS_SYNC_IDLE;
		return false;
	}
	return true;
}

satellite_channels_sync_status_t satellite_channels_sync_status(void)
{
	return (satellite_channels_sync_status_t)sync_status;
}
