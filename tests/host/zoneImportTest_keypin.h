// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Zone import under the key PIN. Included by zoneImportTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_PIN
static int named(const char *name)
{
	channel_t ch;
	int n = 0;

	for (uint16_t i = 1; i <= CODEPLUG_CHANNELS_MAX; i++) {
		n += codeplug_channel(i, &ch) && strncmp(ch.name, name, CODEPLUG_NAME_LEN) == 0;
	}
	return n;
}

// The update of test_key_pin: the earlier import's "Rpt FM" as it was, its "DMR World" as a plain channel on another
// frequency, and a new one
static int update_record(uint8_t *out)
{
	zsWriter_t w;
	zsChannel_t zc;

	zsWriterBegin(&w, out, ZS_RECORD_MAX, 0x7711, 0, "Club");
	zc = zch("Rpt FM", 146940000, -600000, false, 0);
	zsWriterChannel(&w, &zc);
	zc = zch("DMR World", 441100000, 0, true, 0);
	zsWriterChannel(&w, &zc);
	zc = zch("New C", 435000000, 0, false, 0);
	zsWriterChannel(&w, &zc);
	return zsWriterEnd(&w);
}

// An earlier import whose "DMR World" was made a channel of a kind since (as the key screens make an AES channel:
// still receive only, so the import's signature holds and an update takes it for its own). Its number
static uint16_t tagged_import(uint8_t *record, uint8_t *tag, int *tag_len)
{
	static const uint8_t params[] = { 0x25, 7, 1 };
	zone_import_result_t r;
	zone_t z;
	codeplug_tag_t t;

	fresh();
	with_zones();
	int len = build_record(0x7711, "Club", recbuf);
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_OK && r.zone == 1 && r.pin_kept == 0);
	CHECK(codeplug_zone(1, &z) && z.count == 4);
	uint16_t n = z.channels[1];
	memset(&t, 0, sizeof(t));
	t.kind = 5;
	t.system = CODEPLUG_SYSTEM_NONE;
	CHECK(codeplug_tag_write(n, "DMR World", &t, params, sizeof(params)));
	*tag_len = codeplug_kv_get((uint16_t)(CODEPLUG_KEY_CH_TAG + n - 1u), tag, 32);
	CHECK(*tag_len > 0);
	uint32_t rec, used;
	uint8_t bit;
	codeplug_channel_where(n, &rec, &used, &bit);
	memcpy(record, &sim_flash_data[rec], CODEPLUG_OPENFW_CHANNEL_SIZE);
	return n;
}

// The key PIN set and the radio locked (docs/spec/key-pin.md 6, zone-share.md 5.6): a zone share changes no channel
// that has a tag and writes no tag, system or secret
static void test_key_pin(void)
{
	zone_import_result_t r;
	zone_t z;
	channel_t ch;
	uint8_t record[CODEPLUG_OPENFW_CHANNEL_SIZE], tag[32], got[32];
	int tag_len;
	uint32_t rec, used;
	uint8_t bit;

	// Unlocked (the PIN typed): the update replaces the earlier copy's channels, the tagged one with them
	uint16_t n = tagged_import(record, tag, &tag_len);
	int len = update_record(recbuf);
	keypin_note(true);
	keypin_unlock();
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_OK && r.updated && r.channels == 3 && r.pin_kept == 0);
	CHECK(codeplug_zone(1, &z) && z.count == 3 && named("DMR World") == 1);
	CHECK(codeplug_channel(z.channels[1], &ch) && ch.rx_hz == 441100000 && ch.kind == 0);

	// Locked: the tagged channel stays in the zone, record and tag as stored, and the plain channel sent under its
	// name is left out; the rest of the update comes in
	n = tagged_import(record, tag, &tag_len);
	len = update_record(recbuf);
	keypin_lock();
	{
		// What the offer's Import asks before it starts (zone_import_pin_needed): the update's record is all plain
		// channels, but the zone the earlier import made ("Club") holds the tagged one; "Home" holds none
		static zsRecord_t parsed;
		CHECK(zsParse(recbuf, len, &parsed));
		CHECK(zone_import_pin_needed(&parsed, "Club"));
		CHECK(!zone_import_pin_needed(&parsed, "Home") && !zone_import_pin_needed(&parsed, NULL) &&
		      !zone_import_pin_needed(&parsed, "No such zone"));
	}
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_OK && r.updated && r.channels == 2 && r.pin_kept == 1);
	CHECK(codeplug_zone(1, &z) && z.count == 3 && z.channels[2] == n);
	CHECK(codeplug_channel(z.channels[0], &ch) && strcmp(ch.name, "Rpt FM") == 0);
	CHECK(codeplug_channel(z.channels[1], &ch) && strcmp(ch.name, "New C") == 0);
	CHECK(named("DMR World") == 1 && named("Rpt FM") == 1 && named("DMR Dup") == 0 && named("DMR USA") == 0);
	CHECK(codeplug_channel(n, &ch) && ch.kind == 5 && ch.rx_hz == 441000000);
	codeplug_channel_where(n, &rec, &used, &bit);
	CHECK(memcmp(record, &sim_flash_data[rec], sizeof(record)) == 0 && (sim_flash_data[used] & bit) != 0);
	CHECK(codeplug_kv_get((uint16_t)(CODEPLUG_KEY_CH_TAG + n - 1u), got, sizeof(got)) == tag_len &&
	      memcmp(got, tag, (size_t)tag_len) == 0);
	// Sent again, still locked: the same, nothing doubled
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_OK && r.channels == 2 && r.pin_kept == 1);
	CHECK(codeplug_zone(1, &z) && z.count == 3 && z.channels[2] == n && named("DMR World") == 1 && named("New C") == 1);
	CHECK(memcmp(record, &sim_flash_data[rec], sizeof(record)) == 0);

	// An update that brings nothing but that channel: refused, nothing written, so the offer stays for the PIN
	n = tagged_import(record, tag, &tag_len);
	{
		zsWriter_t w;
		zsChannel_t zc = zch("DMR World", 441100000, 0, true, 0);
		zsWriterBegin(&w, recbuf, sizeof(recbuf), 0x7711, 0, "Club");
		zsWriterChannel(&w, &zc);
		len = zsWriterEnd(&w);
	}
	int channels = used_channels();
	keypin_lock();
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_KEY_PIN);
	CHECK(used_channels() == channels && codeplug_zone(1, &z) && z.count == 4 && z.channels[1] == n);

	// A kept channel that would no longer fit its zone: the update is refused whole, not the channel dropped
	n = tagged_import(record, tag, &tag_len);
	{
		// The zone filled up with a channel of the user's, after the import's four
		channel_t mine = make("Mine", 146550000, 146550000, false);
		uint16_t m = codeplug_free_channel();
		CHECK(m != 0 && codeplug_set_channel(m, &mine) && codeplug_zone(1, &z));
		while (z.count < codeplug_zone_capacity()) {
			z.channels[z.count++] = m;
		}
		CHECK(codeplug_set_zone(1, &z));
		// The update: the import's first channel, the plain "DMR World" and five new ones
		zsWriter_t w;
		zsChannel_t zc = zch("Rpt FM", 146940000, -600000, false, 0);
		zsWriterBegin(&w, recbuf, sizeof(recbuf), 0x7711, 0, "Club");
		zsWriterChannel(&w, &zc);
		zc = zch("DMR World", 441100000, 0, true, 0);
		zsWriterChannel(&w, &zc);
		for (unsigned i = 0; i < 5; i++) {
			char name[ZS_NAME_MAX + 1];
			snprintf(name, sizeof(name), "Fill %u", i);
			zc = zch(name, 145000000u + 12500u * i, 0, false, 0);
			zsWriterChannel(&w, &zc);
		}
		len = zsWriterEnd(&w);
		CHECK(len > 0);
	}
	channels = used_channels();
	keypin_lock();
	CHECK(zone_import_zone(recbuf, len, 9996543, imports, &r) == ZI_ZONE_FULL);
	CHECK(used_channels() == channels && codeplug_zone(1, &z) && z.count == codeplug_zone_capacity() && z.channels[1] == n);
	CHECK(named("DMR World") == 1 && codeplug_channel(n, &ch) && ch.kind == 5);

#if CONFIG_ZONE_SHARE_MODES
	// A zone offered with channels of a kind, a whole system and its entries (modes_zone): while locked only the
	// plain channel comes in, and the settings area is not written at all
	static uint8_t sent[ZS_RECORD_MAX], changed[ZS_RECORD_MAX];
	static const uint8_t other[] = { 0x11, 0x22, 0x33 };
	uint8_t included = 0;
	uint16_t area_len, entries, area_len2, entries2;
	codeplug_tag_t t;

	keypin_note(false);
	modes_zone();
	int slen = zone_export_zone(0, sent, sizeof(sent), &included);
	CHECK(slen > 0 && included == 4);
	// The same zone as its sender has it later: the trunked channel's parameters changed
	memset(&t, 0, sizeof(t));
	t.kind = 3;
	t.system = 0;
	t.flags = CODEPLUG_TAG_TX | 0x10;
	CHECK(codeplug_tag_write(2, "Trunk", &t, other, sizeof(other)));
	int clen = zone_export_zone(0, changed, sizeof(changed), &included);
	CHECK(clen > 0 && included == 4);

	fresh();
	with_zones();
	keypin_note(true);
	keypin_lock();
	codeplug_kv_info(&area_len, &entries);
	CHECK(zone_import_zone(sent, slen, 77, imports, &r) == ZI_OK && r.channels == 1 && r.pin_kept == 3 &&
	      r.systems_added == 0 && r.unavailable == 0);
	codeplug_kv_info(&area_len2, &entries2);
	CHECK(area_len2 == area_len && entries2 == entries);
	CHECK(codeplug_zone(r.zone, &z) && z.count == 1 && codeplug_channel(z.channels[0], &ch) && ch.kind == 0 &&
	      strcmp(ch.name, "Plain") == 0);
	// One channel of a kind offered on its own: refused
	fresh();
	modes_zone();
	static uint8_t one[ZS_RECORD_MAX];
	int olen = zone_export_channel(2, one, sizeof(one));
	CHECK(olen > 0);
	fresh();
	with_zones();
	channels = used_channels();
	keypin_note(true);
	keypin_lock();
	CHECK(zone_import_channel(one, olen, 0, &r) == ZI_KEY_PIN && used_channels() == channels);
	{
		// The offer's Import asks for the PIN first for either record, with no earlier import
		static zsRecord_t parsed;
		CHECK(zsParse(one, olen, &parsed) && zone_import_pin_needed(&parsed, NULL));
		CHECK(zsParse(sent, slen, &parsed) && zone_import_pin_needed(&parsed, NULL));
		// ... not when its channels of a kind are out of this radio's bands: they aren't imported anyway
		uint32_t hi = bands[1].hi_hz;
		bands[1].hi_hz = 440000000;
		CHECK(!zone_import_pin_needed(&parsed, NULL));
		bands[1].hi_hz = hi;
	}
	// The guard counts as it was when the user said Import (the UI's job passes it: by the time the job runs, Home
	// has locked the radio again): unlocked then, the import is whole though the radio is locked now
	CHECK(keypin_guard() && zone_import_channel_as(one, olen, 0, false, &r) == ZI_OK && r.pin_kept == 0);
	CHECK(zone_import_zone_as(sent, slen, 77, imports, false, &r) == ZI_OK && r.channels == 4 && r.pin_kept == 0);
	keypin_unlock();
	CHECK(zone_import_channel_as(one, olen, 0, true, &r) == ZI_KEY_PIN);
	CHECK(zone_import_channel(one, olen, 0, &r) == ZI_OK && r.pin_kept == 0);

	// The zone imported with the PIN typed, then sent again changed while locked: the three channels of a kind stay
	// as they are (their numbers, records and tags), the plain one is replaced
	fresh();
	with_zones();
	keypin_note(true);
	keypin_unlock();
	CHECK(zone_import_zone(sent, slen, 77, imports, &r) == ZI_OK && r.channels == 4 && r.pin_kept == 0);
	zone_t first;
	uint8_t params[16];
	CHECK(codeplug_zone(r.zone, &first) && first.count == 4);
	CHECK(codeplug_channel(first.channels[1], &ch) && ch.kind == 3 &&
	      codeplug_tag_params(first.channels[1], &ch, params, 8) == 3 && params[0] == 0x7B);
	codeplug_kv_info(&area_len, &entries);
	keypin_lock();
	CHECK(zone_import_zone(changed, clen, 77, imports, &r) == ZI_OK && r.updated && r.channels == 1 && r.pin_kept == 3);
	codeplug_kv_info(&area_len2, &entries2);
	CHECK(area_len2 == area_len && entries2 == entries);
	CHECK(codeplug_zone(r.zone, &z) && z.count == 4);
	CHECK(z.channels[1] == first.channels[1] && z.channels[2] == first.channels[2] && z.channels[3] == first.channels[3]);
	CHECK(codeplug_channel(z.channels[1], &ch) && ch.kind == 3 && !ch.rx_only &&
	      codeplug_tag_params(z.channels[1], &ch, params, 8) == 3 && params[0] == 0x7B);
	CHECK(named("Trunk") == 1 && named("Plain") == 1);
	// With the PIN typed the same update goes through: the new parameters
	keypin_unlock();
	CHECK(zone_import_zone(changed, clen, 77, imports, &r) == ZI_OK && r.updated && r.pin_kept == 0);
	CHECK(named("Trunk") == 1 && codeplug_zone(r.zone, &z));
	bool found = false;
	for (uint16_t k = 0; k < z.count; k++) {
		if (codeplug_channel(z.channels[k], &ch) && strcmp(ch.name, "Trunk") == 0) {
			found = codeplug_tag_params(z.channels[k], &ch, params, 8) == 3 && params[0] == 0x11;
		}
	}
	CHECK(found);
#endif
	keypin_lock();
	keypin_note(false);
}
#endif
