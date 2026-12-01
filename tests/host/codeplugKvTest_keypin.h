// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Keys hidden while the key PIN is locked; the wipe's range removal. Included by codeplugKvTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_PIN
// The key PIN's guard (docs/spec/key-pin.md 10): what a cable reads of the secrets, and what it may write over them
static const uint8_t tkey[5 + 32] = { 1, 1, 0x34, 0x12, 0, 'T', 'R', 'A', 'F', 'F', 'I', 'C', '-', 'K', 'E', 'Y', '-', '0',
				      '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h',
				      'i', 'j' };
static const uint8_t skey[19] = "SYSTEM-SECRET-XYZ1";

static bool zeros(const uint8_t *p, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		if (p[i] != 0) {
			return false;
		}
	}
	return true;
}

// The value of key in an area held in RAM (the first entry), its length or -1
static int value_in(const uint8_t *s, uint16_t key, const uint8_t **v)
{
	uint16_t len = (uint16_t)(s[6] | s[7] << 8);
	const uint8_t *d = &s[s[5]];
	for (uint32_t at = 0; at < len; ) {
		uint16_t k = (uint16_t)(d[at] | d[at + 1] << 8), n = (uint16_t)(d[at + 2] | d[at + 3] << 8);
		if (k == key) {
			*v = &d[at + 4];
			return n;
		}
		at += 4u + n;
	}
	return -1;
}

static void test_keypin(void)
{
	static uint8_t view[STORAGE_SECTOR], part[STORAGE_SECTOR], file[STORAGE_SECTOR];
	fresh();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, skey, sizeof(skey)));
	CHECK(codeplug_kv_secret(CODEPLUG_KEY_TRAFFIC) && codeplug_kv_secret(CODEPLUG_KEY_ZONE_TAG - 1u) &&
	      codeplug_kv_secret(CODEPLUG_KEY_SYS_KEY + 0xFFu) && !codeplug_kv_secret(CODEPLUG_KEY_ZONE_TAG) &&
	      !codeplug_kv_secret(CODEPLUG_KEY_CH_TAG) && !codeplug_kv_secret(CODEPLUG_KEY_SYSTEM));
	// No PIN, or a PIN set and unlocked: the cable reads the keys as stored
	memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);
	keypin_note(true);
	keypin_unlock();
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);
	// Locked: the secrets' values read 0, a traffic key's metadata kept, the rest and the layout as stored, the CRC the
	// view's own, so the area still checks
	keypin_lock();
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID);
	CHECK(memcmp(view, &sim_flash_data[AREA], 8) == 0);	// magic, version, header length, data length
	const uint8_t *v;
	CHECK(value_in(view, CODEPLUG_KEY_TRAFFIC + 3u, &v) == (int)sizeof(tkey) && memcmp(v, tkey, 5) == 0 &&
	      zeros(v + 5, sizeof(tkey) - 5u));
	CHECK(value_in(view, CODEPLUG_KEY_SYS_KEY + 1u, &v) == (int)sizeof(skey) && zeros(v, sizeof(skey)));
	CHECK(value_in(view, CODEPLUG_KEY_ARS_SERVER, &v) == 4 && v[0] == 0x47 && v[1] == 0x51 && v[2] == 0x2F);
	CHECK(memmem(view, STORAGE_SECTOR, &tkey[5], 8) == NULL && memmem(view, STORAGE_SECTOR, skey, 8) == NULL);
	CHECK(memmem(&sim_flash_data[AREA], STORAGE_SECTOR, &tkey[5], 8) != NULL);	// the radio keeps them
	// Read in pieces of any size and offset (the CPS shim reads a few bytes at a time): the same view
	for (uint32_t step = 1; step <= 61; step += 12) {
		memcpy(part, &sim_flash_data[AREA], STORAGE_SECTOR);
		for (uint32_t o = 0; o < STORAGE_SECTOR; o += step) {
			uint32_t n = STORAGE_SECTOR - o < step ? STORAGE_SECTOR - o : step;
			codeplug_kv_redact(AREA + o, part + o, n);
		}
		CHECK(memcmp(part, view, STORAGE_SECTOR) == 0);
	}
	// A read across the sector's start: the sector's bytes only
	uint8_t edge[32];
	memcpy(edge, &sim_flash_data[AREA - 16u], sizeof(edge));
	codeplug_kv_redact(AREA - 16u, edge, sizeof(edge));
	CHECK(memcmp(edge, &sim_flash_data[AREA - 16u], 16) == 0 && memcmp(edge + 16, view, 16) == 0);
	// The hidden view written back while locked: every key as it was
	memcpy(file, view, STORAGE_SECTOR);
	CHECK(codeplug_kv_commit(AREA, file));
	uint8_t got[64];
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
	      memcmp(got, skey, sizeof(skey)) == 0);
	// A file with a new ARS server, a new value for the traffic key, a new key, and no system secret: the ARS server
	// taken, the stored keys kept, the new key not loaded
	uint8_t data[160], nkey[sizeof(tkey)];
	memcpy(nkey, tkey, sizeof(nkey));
	memset(nkey + 5, 0x5A, sizeof(nkey) - 5u);
	uint8_t ars[4] = { 1, 0, 0, 0 };
	uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, nkey, sizeof(nkey));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, nkey, sizeof(nkey)));
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
	CHECK(codeplug_kv_commit(AREA, file));
	uint32_t id;
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
	      memcmp(got, skey, sizeof(skey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 5u, got, sizeof(got)) == -1);
	// A damaged area reads erased while locked: its keys can't be told apart from the rest
	uint8_t raw[4 + sizeof(tkey)];
	uint16_t rl = entry(raw, CODEPLUG_KEY_TRAFFIC, tkey, sizeof(tkey));
	raw_area(raw, rl, CODEPLUG_KV_VERSION, CODEPLUG_KV_HDR, true);
	memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(view[0] == 0xFF && view[100] == 0xFF && memmem(view, STORAGE_SECTOR, &tkey[5], 8) == NULL);
	// Unlocked by the PIN: a file loads keys as before
	fresh();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	keypin_unlock();
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
	CHECK(codeplug_kv_commit(AREA, file));
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(nkey) &&
	      memcmp(got, nkey, sizeof(nkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 5u, got, sizeof(got)) == (int)sizeof(nkey));
	keypin_lock();
	keypin_note(false);
}

// A whole area sector in file from len bytes of entries, as a tool writes it
static void area_file(uint8_t *file, const uint8_t *data, uint16_t len)
{
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
}

// The guarded records (key-pin.md 10.2): who gets the keys (the OTAR roster) and which channels use them (the tags).
// No secret, so a locked cable reads them; it can't change, add or remove one, and a channel that has a tag keeps its
// record and its in-use bit, since a record rewritten under a tag leaves a plain channel that talks in the clear
static void test_guarded(void)
{
	static uint8_t view[STORAGE_SECTOR], file[STORAGE_SECTOR], sec[STORAGE_SECTOR];
	uint8_t member[37], evil[37], got[64], data[300];
	static const uint8_t tag[8] = { 5, 0, 0x34, 0x12, 1, 0x25, 7, 1 };	// AES, system 0, TX, key ID 7, encrypted only
	static const uint8_t clear[8] = { 5, 0, 0x34, 0x12, 1, 0, 0, 0 };	// the same channel with no key picked
	static const uint8_t ztag[2] = { 9, 9 };
	uint8_t ars[4] = { 1, 0, 0, 0 };
	memset(member, 0x11, sizeof(member));
	memset(evil, 0xEE, sizeof(evil));
	CHECK(codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER) && codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER + 63u) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER + 64u) && codeplug_kv_guarded(CODEPLUG_KEY_CH_TAG) &&
	      codeplug_kv_guarded(CODEPLUG_KEY_CH_TAG + 1023u) && !codeplug_kv_guarded(CODEPLUG_KEY_T3_POLL) &&
	      codeplug_kv_guarded(CODEPLUG_KEY_ZONE_TAG) && codeplug_kv_guarded(CODEPLUG_KEY_ZONE_TAG + 255u));
	CHECK(!codeplug_kv_guarded(CODEPLUG_KEY_SYSTEM) && !codeplug_kv_guarded(CODEPLUG_KEY_SYS_CHAN) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_SYS_KEY) && !codeplug_kv_guarded(CODEPLUG_KEY_MODE_SET) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_TARGET) && !codeplug_kv_guarded(CODEPLUG_KEY_TLIST) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_TRAFFIC) && !codeplug_kv_guarded(CODEPLUG_KEY_ARS_SERVER));
	CHECK(codeplug_kv_locked(CODEPLUG_KEY_TRAFFIC) && codeplug_kv_locked(CODEPLUG_KEY_OTAR_ROSTER) &&
	      !codeplug_kv_locked(CODEPLUG_KEY_SYSTEM));

	// The attacker's file: its own radio over a member and as a new one, the channel's key reference gone, a tag on
	// another channel, the zone tag deleted; and a plain setting changed
	uint16_t len = entry(data, CODEPLUG_KEY_OTAR_ROSTER + 2u, evil, sizeof(evil));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_OTAR_ROSTER + 5u, evil, sizeof(evil)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_CH_TAG + 2u, clear, sizeof(clear)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_CH_TAG + 9u, tag, sizeof(tag)));

	for (int locked = 1; locked >= 0; locked--) {
		fresh();
		keypin_note(false);
		CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 2u, member, sizeof(member)));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, tag, sizeof(tag)));		// channel 3
		CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 193u, tag, sizeof(tag)));	// channel 194
		CHECK(codeplug_kv_set(CODEPLUG_KEY_ZONE_TAG + 1u, ztag, sizeof(ztag)));
		keypin_note(true);
		if (locked) {
			keypin_lock();
		} else {
			keypin_unlock();
		}
		// Read: nothing of them hidden, locked or not (public keys, no secret)
		memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
		codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
		CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);

		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		uint32_t id;
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);	// every other key as the file has it
		int n = codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 2u, got, sizeof(got));
		CHECK(n == (int)sizeof(member) && memcmp(got, locked ? member : evil, sizeof(member)) == 0);
		CHECK((codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 5u, got, sizeof(got)) == -1) == (locked != 0));
		n = codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 2u, got, sizeof(got));
		CHECK(n == (int)sizeof(tag) && memcmp(got, locked ? tag : clear, sizeof(tag)) == 0);
		CHECK((codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 9u, got, sizeof(got)) == -1) == (locked != 0));
		CHECK((codeplug_kv_get(CODEPLUG_KEY_ZONE_TAG + 1u, got, sizeof(got)) == (int)sizeof(ztag)) == (locked != 0));
		CHECK((codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 193u, got, sizeof(got)) == (int)sizeof(tag)) == (locked != 0));
		if (!locked) {
			CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, tag, sizeof(tag)));	// for the records below
			CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 193u, tag, sizeof(tag)));
		}

		// The channels' own sectors. Channel 3 has a tag, channel 4 none: a write that rewrites both records and
		// drops both from the in-use bitmap changes channel 4 only
		uint32_t rec3, rec4, used3, used4, s0;
		uint8_t bit3, bit4;
		codeplug_channel_where(3, &rec3, &used3, &bit3);
		codeplug_channel_where(4, &rec4, &used4, &bit4);
		s0 = rec3 & ~(STORAGE_SECTOR - 1u);
		CHECK(used3 == used4 && bit3 == 0x04 && bit4 == 0x08 && rec4 == rec3 + CODEPLUG_OPENFW_CHANNEL_SIZE &&
		      used3 >= s0 && rec4 + CODEPLUG_OPENFW_CHANNEL_SIZE <= s0 + STORAGE_SECTOR);
		memset(&sim_flash_data[rec3], 0xA3, CODEPLUG_OPENFW_CHANNEL_SIZE);
		memset(&sim_flash_data[rec4], 0xA4, CODEPLUG_OPENFW_CHANNEL_SIZE);
		sim_flash_data[used3] = 0x0C;
		memcpy(sec, &sim_flash_data[s0], STORAGE_SECTOR);
		memset(&sec[rec3 - s0], 0xB3, CODEPLUG_OPENFW_CHANNEL_SIZE);
		memset(&sec[rec4 - s0], 0xB4, CODEPLUG_OPENFW_CHANNEL_SIZE);
		sec[used3 - s0] = 0x00;
		CHECK(codeplug_kv_commit(s0, sec));
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			if (sim_flash_data[rec3 + i] != (locked ? 0xA3 : 0xB3) || sim_flash_data[rec4 + i] != 0xB4) {
				CHECK(!"channel 3 kept while locked, channel 4 written");
				break;
			}
		}
		CHECK(sim_flash_data[used3] == (locked ? 0x04 : 0x00));

		// Channel 194's record lies across two sectors of the flash image: each write keeps its part
		uint32_t rec, used, s1;
		uint8_t bit;
		codeplug_channel_where(194, &rec, &used, &bit);
		s1 = rec & ~(STORAGE_SECTOR - 1u);
		CHECK(rec >= FL && rec + CODEPLUG_OPENFW_CHANNEL_SIZE > s1 + STORAGE_SECTOR);
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			sim_flash_data[rec + i] = (uint8_t)(0x40u + i);
		}
		for (uint32_t s = s1; s <= s1 + STORAGE_SECTOR; s += STORAGE_SECTOR) {
			memset(sec, 0xD1, STORAGE_SECTOR);
			CHECK(codeplug_kv_commit(s, sec));
		}
		bool kept = true;
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			kept = kept && sim_flash_data[rec + i] == (locked ? (uint8_t)(0x40u + i) : 0xD1);
		}
		CHECK(kept);
		CHECK(sim_flash_data[rec - 1u] == 0xD1 && sim_flash_data[rec + CODEPLUG_OPENFW_CHANNEL_SIZE] == 0xD1);
	}
	keypin_lock();
	keypin_note(false);
}

// Hidden keys (key-pin.md 10.5): what a locked radio showed a cable, all-zero key octets, never replaces a key, is never
// stored and never read as a key, with the radio unlocked or without a PIN too
static void test_hidden(void)
{
	static uint8_t view[STORAGE_SECTOR], file[STORAGE_SECTOR];
	uint8_t got[64], data[240], nkey[sizeof(tkey)], zkey[sizeof(tkey)], zsys[16] = { 0 }, ars[4] = { 1, 0, 0, 0 };
	const uint8_t *v;
	uint32_t id;
	memcpy(nkey, tkey, sizeof(nkey));
	memset(nkey + 5, 0x5A, sizeof(nkey) - 5u);
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	// A read from the locked radio written back once it is unlocked (pin 1), or to a radio without a PIN (pin 0): every
	// key as it was
	for (int pin = 1; pin >= 0; pin--) {
		fresh();
		CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, skey, sizeof(skey)));
		keypin_note(true);
		keypin_lock();
		CHECK(codeplug_kv_read(AREA, view, STORAGE_SECTOR));
		CHECK(value_in(view, CODEPLUG_KEY_TRAFFIC + 3u, &v) == (int)sizeof(tkey) && zeros(v + 5, sizeof(tkey) - 5u));
		CHECK(value_in(view, CODEPLUG_KEY_SYS_KEY + 1u, &v) == (int)sizeof(skey) && zeros(v, sizeof(skey)));
		if (pin) {
			keypin_unlock();
		} else {
			keypin_note(false);
		}
		memcpy(file, view, STORAGE_SECTOR);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
		      memcmp(got, tkey, sizeof(tkey)) == 0);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
		      memcmp(got, skey, sizeof(skey)) == 0);
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 3100999);
		// An edited file: the hidden key under other metadata keeps the radio's value whole; a hidden key and a
		// hidden system secret the radio doesn't hold are dropped, a later entry of the key with them; a real new
		// key is loaded and a setting taken, as any unlocked write
		zkey[4] = 0x80;
		uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey));
		zkey[4] = 0;
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, zkey, sizeof(zkey)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_SYS_KEY + 2u, zsys, sizeof(zsys)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 6u, nkey, sizeof(nkey)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, nkey, sizeof(nkey)));
		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
		      memcmp(got, tkey, sizeof(tkey)) == 0);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 6u, got, sizeof(got)) == (int)sizeof(nkey) &&
		      memcmp(got, nkey, sizeof(nkey)) == 0);
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 5u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 2u, &v) == -1);
		// The system secret the file left out is gone, as any unlocked write deletes
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 1u, &v) == -1);
		// A radio without an area: the hidden keys bring nothing, the rest is written
		fresh();
		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 3u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 5u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 2u, &v) == -1);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 6u, got, sizeof(got)) == (int)sizeof(nkey));
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	}
	keypin_lock();
	keypin_note(false);
}

// No writer stores an all-zero key (codeplug_kv_write): the batch fails whole
static void test_zero_key_set(void)
{
	uint8_t got[64], zkey[sizeof(tkey)], zsys[16] = { 0 };
	uint32_t id;
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	CHECK(codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, zkey, sizeof(zkey)) && !codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, zsys, sizeof(zsys)) && !codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, skey, sizeof(skey)));
	CHECK(!codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, zkey, 5) && !codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, zsys, 0));
	CHECK(!codeplug_kv_hidden(CODEPLUG_KEY_ARS_SERVER, zsys, 4) && !codeplug_kv_hidden(CODEPLUG_KEY_CH_TAG, zsys, 8));
	fresh();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 7));
	uint32_t writes = sector_writes();
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 4u, zkey, sizeof(zkey)));	// a new key
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey)));	// over a stored one
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, zsys, sizeof(zsys)));
	uint8_t five[4] = { 5, 0, 0, 0 };
	codeplug_kv_op_t ops[2] = { { CODEPLUG_KEY_ARS_SERVER, 4, five }, { CODEPLUG_KEY_TRAFFIC + 4u, sizeof(zkey), zkey } };
	CHECK(!codeplug_kv_write(ops, 2));
	CHECK(sector_writes() == writes);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 7);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 4u, NULL, 0) == -1 && codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, NULL, 0) == -1);
	// Not a key: a traffic key's metadata alone, an empty secret, zeros in any other record
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 4u, zkey, 5) && codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, zsys, 0));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, zsys, 8) && codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 0));
}

// An all-zero key already in the flash (stored by a firmware before this rule) is no key to any reader, and a later
// entry of its key doesn't take its place
static void test_zero_key_read(void)
{
	uint8_t got[64], data[160], zkey[sizeof(tkey)], ars[4] = { 9, 0, 0, 0 };
	uint16_t k;
	uint32_t id;
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	fresh();
	uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_SYS_KEY + 1u, zkey + 5, 16));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 4u, tkey, sizeof(tkey)));
	raw_area(data, len, CODEPLUG_KV_VERSION, CODEPLUG_KV_HDR, false);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == -1);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 9);
	codeplug_kv_cursor_t c;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, CODEPLUG_KEY_ZONE_TAG - 1u);
	CHECK(codeplug_kv_next(&c, &k, got, sizeof(got)) == (int)sizeof(tkey) && k == CODEPLUG_KEY_TRAFFIC + 4u);
	CHECK(codeplug_kv_next(&c, &k, got, sizeof(got)) == -1);
	// Written back as read (a cable sees the stored bytes): the zero key goes, with the later entry of its key
	static uint8_t file[STORAGE_SECTOR];
	const uint8_t *v;
	CHECK(codeplug_kv_read(AREA, file, STORAGE_SECTOR));
	CHECK(codeplug_kv_commit(AREA, file));
	CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
	CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 3u, &v) == -1 &&
	      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 1u, &v) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 4u, got, sizeof(got)) == (int)sizeof(tkey));
}
#endif

// A secret stored with all-zero key octets by an older build: no reader sees it, a remove doesn't find it, and the
// next rewrite of the area drops it with a later entry of its key (codeplug-settings.md 4)
static void test_zero_secret_dropped(void)
{
	uint8_t d[200], zk[5 + 32] = { 0, 1, 9, 0, 0 }, real[5 + 32] = { 0, 1, 9, 0, 0 }, other[5 + 32] = { 0, 1, 4, 0, 0 };
	uint8_t got[5 + 32];
	uint16_t len = 0, l, n;
	uint32_t ars = 3100999;
	memset(&real[5], 0x5A, 32);
	memset(&other[5], 0x33, 32);
	fresh();
	len += entry(&d[len], CODEPLUG_KEY_ARS_SERVER, &ars, 4);
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 2u, zk, sizeof(zk));
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 1u, other, sizeof(other));
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 2u, real, sizeof(real));	// behind the all-zero one: absent too
	raw_area(d, len, 1, 16, false);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 4);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 2u, got, sizeof(got)) == -1);
	codeplug_kv_cursor_t c;
	uint16_t k;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC + 2u, CODEPLUG_KEY_TRAFFIC + 2u);
	CHECK(codeplug_kv_next(&c, &k, NULL, 0) < 0);	// a walk doesn't find it: an OTAR erase has no record to remove
	// Any write of the area takes both entries out
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 3100001));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 3);
	CHECK(memmem(&sim_flash_data[AREA], STORAGE_SECTOR, zk, sizeof(zk)) == NULL &&
	      memmem(&sim_flash_data[AREA], STORAGE_SECTOR, &real[5], 32) == NULL);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 1u, got, sizeof(got)) == (int)sizeof(other) &&
	      memcmp(got, other, sizeof(other)) == 0);
}
