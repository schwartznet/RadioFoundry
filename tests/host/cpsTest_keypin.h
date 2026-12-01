// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The CPS under the key PIN. Included by cpsTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_PIN
// The key PIN set and the radio locked (docs/spec/key-pin.md 10): the settings area reads with its keys hidden through
// area 2 and area 1, a raw area 1 read outside the codeplug images is refused, qdmr's read works, and the area read
// back and written keeps the radio's keys. Unlocked, everything as before
static void test_keypin(void)
{
	static uint8_t view[STORAGE_SECTOR], img[FLASH_SIZE];
	static const uint8_t key[5 + 32] = { 1, 1, 7, 0, 0, 'S', 'E', 'C', 'R', 'E', 'T', '-', 'A', 'E', 'S', '-', 'K', 'E', 'Y',
					     '-', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e',
					     'f', 'g' };
	static const uint8_t member[37] = { 0x01, 0x02, 0x03, 1, 0, 'R', 'O', 'S', 'T', 'E', 'R', '-', 'P', 'U', 'B' };
	static const uint8_t tag[8] = { 5, 0, 0x5A, 0xA5, 1, 0x25, 7, 1 };	// AES, TX, key ID 7, encrypted only
	uint8_t got[64], b[32];
	populate();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 7u, key, sizeof(key)) && codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100111));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 1u, member, sizeof(member)) &&
	      codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 7u, tag, sizeof(tag)));
	uint32_t a = EE + CODEPLUG_KV_ADDR;
	keypin_note(true);
	keypin_lock();
	CHECK(control(0, 0) && control(1, 0));
	for (uint32_t off = 0; off < STORAGE_SECTOR; off += 32) {
		CHECK(read_block(2, CODEPLUG_KV_ADDR + off, 32, view + off));
	}
	CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID && memmem(view, sizeof(view), "SECRET-AES", 10) == NULL);
	CHECK(read_block(1, a + 16u, 32, b) && memcmp(b, view + 16, 32) == 0);	// area 1 over the image: the same view
	CHECK(r_nak(1, map.settings_addr, 32));		// the settings store (privacy keys): refused
	CHECK(r_nak(1, map.journal_addr, 32));		// the journal (a copy of the area): refused
	CHECK(r_nak(1, map.native_addr, 32));
	CHECK(r_nak(1, FL - 16u, 32));			// across the image's edge: refused
	CHECK(qdmr_read(img));				// a CPS read of the codeplug works
	CHECK(r_nak(5, 100, 16));			// area 5, the program flash: refused, as the debug link's READ_MEM
	// The view written back: the key stays as stored
	CHECK(kv_write(view, 32, 0, STORAGE_SECTOR));
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 7u, got, sizeof(got)) == (int)sizeof(key) && memcmp(got, key, sizeof(key)) == 0);
	// The guarded records (key-pin.md 10.2) read as stored, and a write with another radio's public key in the
	// roster and the channel's tag changed keeps the radio's
	uint8_t *pub = memmem(view, sizeof(view), "ROSTER-PUB", 10), *tg = memmem(view, sizeof(view), tag, sizeof(tag));
	CHECK(pub != NULL && tg != NULL);
	if (pub != NULL && tg != NULL) {
		memcpy(pub, "ATTACKER", 8);
		tg[5] = 0;	// no key picked: the channel would talk in the clear
		uint16_t dl = (uint16_t)(view[6] | view[7] << 8);
		uint32_t crc = storage_crc32(0, &view[view[5]], dl);
		view[8] = (uint8_t)crc; view[9] = (uint8_t)(crc >> 8); view[10] = (uint8_t)(crc >> 16); view[11] = (uint8_t)(crc >> 24);
		CHECK(kv_write(view, 32, 0, STORAGE_SECTOR));
	}
	CHECK(codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 1u, got, sizeof(got)) == (int)sizeof(member) &&
	      memcmp(got, member, sizeof(member)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 7u, got, sizeof(got)) == (int)sizeof(tag) && memcmp(got, tag, sizeof(tag)) == 0);
	// Channel 8 has that tag: its record and in-use bit stay, whatever the cable writes over them (renamed or opened
	// for TX, the tag would go stale and leave a plain channel). Channel 1, no tag, is written
	uint32_t rec1, rec8, used1, used8;
	uint8_t bit1, bit8, old8[CODEPLUG_OPENFW_CHANNEL_SIZE], fill[CODEPLUG_OPENFW_CHANNEL_SIZE], none = 0;
	codeplug_channel_where(1, &rec1, &used1, &bit1);
	codeplug_channel_where(8, &rec8, &used8, &bit8);
	memcpy(old8, &sim_flash_data[rec8], sizeof(old8));
	memset(fill, 0x77, sizeof(fill));
	CHECK(used1 == used8 && (sim_flash_data[used8] & (bit1 | bit8)) == (bit1 | bit8));
	CHECK(x_prepare(rec8 / STORAGE_SECTOR) && x_data(rec8, fill, sizeof(fill), 0) && x_data(rec1, fill, sizeof(fill), 0) &&
	      x_data(used8, &none, 1, 0) && x_commit());
	CHECK(memcmp(&sim_flash_data[rec8], old8, sizeof(old8)) == 0 && memcmp(&sim_flash_data[rec1], fill, sizeof(fill)) == 0);
	CHECK((sim_flash_data[used8] & (bit1 | bit8)) == bit8);
	// Unlocked by the PIN: the keys read, the raw flash too
	keypin_unlock();
	CHECK(control(0, 0) && control(1, 0));
	for (uint32_t off = 0; off < STORAGE_SECTOR; off += 32) {
		CHECK(read_block(2, CODEPLUG_KV_ADDR + off, 32, view + off));
	}
	CHECK(memmem(view, sizeof(view), "SECRET-AES", 10) != NULL);
	CHECK(read_block(1, map.settings_addr, 32, b));
	CHECK(control(5, 0));
	keypin_lock();
	keypin_note(false);
}

// A read from the locked radio written back once it is unlocked, or with no PIN any more (key-pin.md 10.5): the hidden
// keys (all 0) never replace the radio's, and one the radio doesn't hold isn't stored
static void test_keypin_hidden(void)
{
	static uint8_t view[STORAGE_SECTOR];
	static const uint8_t key[5 + 16] = { 1, 1, 7, 0, 0, 'H', 'I', 'D', 'D', 'E', 'N', '-', 'A', 'E', 'S', '-', 'K', 'E', 'Y', '-', '1' };
	uint8_t got[64];
	for (int pin = 1; pin >= 0; pin--) {
		populate();
		CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 7u, key, sizeof(key)) && codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100111));
		keypin_note(true);
		keypin_lock();
		CHECK(control(0, 0) && control(1, 0));
		for (uint32_t off = 0; off < STORAGE_SECTOR; off += 32) {
			CHECK(read_block(2, CODEPLUG_KV_ADDR + off, 32, view + off));
		}
		CHECK(control(5, 0));
		CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID && memmem(view, sizeof(view), "HIDDEN-AES", 10) == NULL);
		if (pin) {
			keypin_unlock();
		} else {
			keypin_note(false);
		}
		CHECK(control(0, 0) && control(1, 0));
		CHECK(kv_write(view, 32, 0, STORAGE_SECTOR));
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 7u, got, sizeof(got)) == (int)sizeof(key) && memcmp(got, key, sizeof(key)) == 0);
		CHECK(memmem(&sim_flash_data[EE + CODEPLUG_KV_ADDR], STORAGE_SECTOR, "HIDDEN-AES", 10) != NULL);
		// The same file to a radio that lost the key: no all-zero key stored in its place
		CHECK(codeplug_kv_remove(CODEPLUG_KEY_TRAFFIC + 7u));
		CHECK(control(0, 0) && control(1, 0));
		CHECK(kv_write(view, 32, 0, STORAGE_SECTOR));
		uint16_t length, entries;
		CHECK(codeplug_kv_info(&length, &entries) == CODEPLUG_KV_VALID && entries == 1);	// the ARS server alone
	}
	keypin_lock();
	keypin_note(false);
}

// A map whose staging area lies inside the flash image: its sectors are the radio's own, never the CPS's to write
static void test_staging(void)
{
	static hal_flash_map_t staged;
	staged = map;
	staged.staging_addr = 0x100000u;
	staged.staging_size = 0x20000u;
	sim_flash_create(FLASH_SIZE, &staged);
	boot();
	CHECK(control(0, 0) && control(1, 0));
	CHECK(!x_prepare(0x100) && !x_prepare(0x11F));
	CHECK(x_prepare(0xFF) && x_commit());
	CHECK(x_prepare(0x120) && x_commit());
	CHECK(control(5, 0));
}

// The area rewritten by another task while a locked cable reads it (sim/kv_race.h): a block's bytes are read and
// redacted in one step, so no octet of a secret goes out from where it was before the rewrite
static void test_keypin_race(void)
{
	static uint8_t view[STORAGE_SECTOR];
	populate();
	CHECK(kv_race_setup(EE + CODEPLUG_KV_ADDR));
	keypin_note(true);
	keypin_lock();
	CHECK(control(0, 0) && control(1, 0));
	for (uint32_t off = 0; off < STORAGE_SECTOR; off += 32) {
		CHECK(read_block(1, EE + CODEPLUG_KV_ADDR + off, 32, view + off));
	}
	CHECK(control(5, 0));
	CHECK(!kv_race_leak(view, sizeof(view)));
	keypin_unlock();
	keypin_note(false);
	CHECK(kv_race_done());
}
#endif
