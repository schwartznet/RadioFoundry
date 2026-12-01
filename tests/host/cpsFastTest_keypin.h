// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fast CPS under the key PIN. Included by cpsFastTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_PIN
// A key PIN set and the radio locked (key-pin.md 10): the area's block reads with its key hidden (its CRC the view's),
// and written back, direct or staged, the radio keeps its key
static void test_keypin(void)
{
	static uint8_t view[BLOCK];
	static const uint8_t key[5 + 16] = { 1, 1, 9, 0, 0, 'H', 'I', 'D', 'D', 'E', 'N', '-', 'A', 'E', 'S', '-', 'K',
					     'E', 'Y', '!', '!' };
	static const uint8_t member[37] = { 0x01, 0x02, 0x03, 1, 0, 'R', 'O', 'S', 'T', 'E', 'R', '-', 'P', 'U', 'B' };
	static const uint8_t tag[8] = { 5, 0, 0x5A, 0xA5, 1, 0x25, 7, 1 };	// AES, TX, key ID 7, encrypted only
	uint8_t got[64], format;
	unsigned requests;
	for (unsigned staged = 0; staged < 2; staged++) {
		boot(&dm1701_map, true);
		CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 9u, key, sizeof(key)));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 1u, member, sizeof(member)) &&
		      codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 7u, tag, sizeof(tag)));
		keypin_note(true);
		keypin_lock();
		CHECK(read_block(CODEPLUG_KV_ADDR, view, &format, &requests));
		CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID && memmem(view, BLOCK, "HIDDEN-AES", 10) == NULL);
		kv_send(staged ? CPSF_MODE_STAGED : CPSF_MODE_DIRECT, view, false);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 9u, got, sizeof(got)) == (int)sizeof(key) &&
		      memcmp(got, key, sizeof(key)) == 0);
		// The guarded records (key-pin.md 10.2): the roster and the tags read as stored; a write with another radio's
		// public key and the tag's key reference gone keeps the radio's, and channel 8, which has the tag, keeps its
		// record and in-use bit while channel 1's are written
		uint8_t *pub = memmem(view, BLOCK, "ROSTER-PUB", 10), *tg = memmem(view, BLOCK, tag, sizeof(tag));
		CHECK(pub != NULL && tg != NULL);
		if (pub != NULL && tg != NULL) {
			memcpy(pub, "ATTACKER", 8);
			tg[5] = 0;
			p32(&view[8], storage_crc32(0, &view[view[5]], (uint16_t)(view[6] | view[7] << 8)));
			kv_send(staged ? CPSF_MODE_STAGED : CPSF_MODE_DIRECT, view, false);
		}
		CHECK(codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 1u, got, sizeof(got)) == (int)sizeof(member) &&
		      memcmp(got, member, sizeof(member)) == 0);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 7u, got, sizeof(got)) == (int)sizeof(tag) &&
		      memcmp(got, tag, sizeof(tag)) == 0);
		static uint8_t blk[BLOCK];
		uint32_t rec1, rec8, used1, used8, s0;
		uint8_t bit1, bit8, old8[CODEPLUG_OPENFW_CHANNEL_SIZE];
		codeplug_channel_where(1, &rec1, &used1, &bit1);
		codeplug_channel_where(8, &rec8, &used8, &bit8);
		s0 = rec8 & ~(BLOCK - 1u);
		for (unsigned i = 0; i < sizeof(old8); i++) {
			sim_flash_data[rec8 + i] = (uint8_t)(0x80u + i);
		}
		sim_flash_data[used8] |= (uint8_t)(bit1 | bit8);
		memcpy(old8, &sim_flash_data[rec8], sizeof(old8));
		memcpy(blk, &sim_flash_data[s0], BLOCK);
		memset(&blk[rec8 - s0], 0x77, sizeof(old8));
		memset(&blk[rec1 - s0], 0x77, sizeof(old8));
		blk[used8 - s0] &= (uint8_t)~(bit1 | bit8);
		CHECK(begin(staged ? CPSF_MODE_STAGED : CPSF_MODE_DIRECT) == DL_ST_OK && write_block(s0, blk, 61) == DL_ST_OK &&
		      op(CPSF_OP_COMMIT) == DL_ST_OK && (!staged || tick_until_done(20)));
		CHECK(memcmp(&sim_flash_data[rec8], old8, sizeof(old8)) == 0 && sim_flash_data[rec1] == 0x77 &&
		      sim_flash_data[rec1 + sizeof(old8) - 1u] == 0x77);
		CHECK((sim_flash_data[used8] & (bit1 | bit8)) == bit8);
		keypin_unlock();
		CHECK(read_block(CODEPLUG_KV_ADDR, view, &format, &requests) && memmem(view, BLOCK, "HIDDEN-AES", 10) != NULL);
		keypin_lock();
		keypin_note(false);
	}
	// A staged commit cut by a power loss, finished at the next boot: still merged (a cut can't load or delete keys).
	// The file: the radio's view with the key's octets changed
	boot(&dm1701_map, true);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 9u, key, sizeof(key)));
	settings_t *st = settings_begin();
	st->kp_flags = SETTINGS_KP_SET;		// a PIN set, stored: the next boot knows it
	settings_end(0);
	CHECK(settings_flush());
	keypin_note(true);
	keypin_unlock();	// typed on the radio: the file is staged unlocked, then the power goes
	CHECK(read_block(CODEPLUG_KV_ADDR, view, &format, &requests));
	{
		static uint8_t file[BLOCK];
		memcpy(file, view, BLOCK);
		uint8_t *k = memmem(file, BLOCK, "\x01\x01\x09\x00\x00", 5);
		CHECK(k != NULL);
		if (k != NULL) {
			memset(k + 5, 0x5A, sizeof(key) - 5u);
			uint16_t len = (uint16_t)(file[6] | file[7] << 8);
			p32(&file[8], storage_crc32(0, &file[file[5]], len));
		}
		CHECK(codeplug_kv_check(file) == CODEPLUG_KV_VALID);
		kv_send(CPSF_MODE_STAGED, file, true);	// the cut, then the boot's resume
	}
	CHECK(keypin_guard());		// the boot read the PIN from the settings: locked
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 9u, got, sizeof(got)) == (int)sizeof(key) &&
	      memcmp(got, key, sizeof(key)) == 0);
	keypin_note(false);
	st = settings_begin();
	st->kp_flags = 0;
	settings_end(0);
}

// A block read while locked, written once the radio is unlocked or has no PIN any more (key-pin.md 10.5), direct,
// staged, or staged and finished at the next boot: its hidden key (all 0) never replaces the radio's, and brings no
// all-zero key to a radio that lost the key
static void test_keypin_hidden(void)
{
	static uint8_t view[BLOCK];
	static const uint8_t key[5 + 16] = { 1, 1, 9, 0, 0, 'H', 'I', 'D', 'D', 'E', 'N', '-', 'A', 'E', 'S', '-', 'K',
					     'E', 'Y', '!', '!' };
	static const struct { uint8_t mode; bool cut; } ways[] = {
		{ CPSF_MODE_DIRECT, false }, { CPSF_MODE_STAGED, false }, { CPSF_MODE_STAGED, true },
	};
	uint8_t got[64], format;
	unsigned requests;
	uint16_t len, n;
	for (unsigned w = 0; w < 2u * (sizeof(ways) / sizeof(ways[0])); w++) {
		uint8_t mode = ways[w / 2u].mode;
		bool cut = ways[w / 2u].cut, pin = (w & 1u) != 0;
		boot(&dm1701_map, true);
		CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 9u, key, sizeof(key)));
		keypin_note(true);
		keypin_lock();
		CHECK(read_block(CODEPLUG_KV_ADDR, view, &format, &requests));
		CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID && memmem(view, BLOCK, "HIDDEN-AES", 10) == NULL);
		if (pin) {
			keypin_unlock();
		} else {
			keypin_note(false);
		}
		kv_send(mode, view, cut);
		CHECK(!keypin_guard());
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 9u, got, sizeof(got)) == (int)sizeof(key) &&
		      memcmp(got, key, sizeof(key)) == 0);
		CHECK(codeplug_kv_remove(CODEPLUG_KEY_TRAFFIC + 9u));
		kv_send(mode, view, cut);
		CHECK(!keypin_guard());
		CHECK(codeplug_kv_info(&len, &n) == CODEPLUG_KV_VALID && n == 0);
		keypin_lock();
		keypin_note(false);
	}
}

// The area rewritten by another task while a locked cable asks for its block's sum (sim/kv_race.h; SUMS hashes the
// block a chunk at a time, the lock free in between; READ holds the shared sector buffer, which every rewrite needs).
// Each chunk is read and redacted in one step: the sum is the one of the view before the rewrite up to the chunk
// that set it off and of the view after it from there, never of bytes with a secret's octets in them
static void test_keypin_race(void)
{
	static uint8_t before[BLOCK], after[BLOCK];
	boot(&dm1701_map, true);
	CHECK(kv_race_setup(CODEPLUG_KV_ADDR));
	keypin_note(true);
	keypin_lock();
	kv_race_armed = false;
	CHECK(codeplug_kv_read(CODEPLUG_KV_ADDR, before, BLOCK) && !kv_race_leak(before, BLOCK));
	kv_race_armed = true;
	CHECK(sums(CODEPLUG_KV_ADDR, 1) == DL_ST_OK);
	uint32_t sum = g32(&rep[8]);
	CHECK(codeplug_kv_read(CODEPLUG_KV_ADDR, after, BLOCK) && !kv_race_leak(after, BLOCK));
	uint32_t cut = kv_race_end - CODEPLUG_KV_ADDR;
	CHECK(cut > 0 && cut < BLOCK && memcmp(before, after, BLOCK) != 0);
	memcpy(after, before, cut);
	CHECK(sum == storage_crc32(0, after, BLOCK));
	keypin_unlock();
	keypin_note(false);
	CHECK(kv_race_done());
}
#endif
