// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The owner tag, the wipe's scrub, the key PIN and OTAR fields. Included by settingsTest.c in place, inside the file's top level;
// not a header of its own

// --- whose record it is: the owner tag (settings-store.md 2.2) ---

// A whole set of `size` bytes written straight into the flash from sector/slot on, the last page first as a save
// writes it; field: the layout field's bits 0-11 (SETTINGS_LAYOUT alone: no owner tag). One settings_t stored whole:
// the layout before the fork's record (settings_fork.c), which a tagged set of this firmware never has
static void put_set_old(unsigned sector, unsigned slot, uint32_t seq, uint16_t field, const void *s, size_t size)
{
	unsigned pages = (unsigned)((size + SETTINGS_PAGE_BYTES - 1u) / SETTINGS_PAGE_BYTES);
	for (unsigned k = pages; k-- > 0;) {
		size_t n = size - k * SETTINGS_PAGE_BYTES;
		put_record(&map, sector, slot++, seq++, (uint16_t)(field | (k << SETTINGS_PAGE_SHIFT)),
			   (uint16_t)(n < SETTINGS_PAGE_BYTES ? n : SETTINGS_PAGE_BYTES),
			   (const uint8_t *)s + k * SETTINGS_PAGE_BYTES, true, true);
	}
}

// The same as a save writes it: a tagged whole settings_t gets the fork's record first (its pages each naming the
// set's page 0), then upstream's part as pages; anything else as put_set_old
static void put_set(unsigned sector, unsigned slot, uint32_t seq, uint16_t field, const void *s, size_t size)
{
	if ((field & 0x0FF0u) == (SETTINGS_LAYOUT_TAGGED & 0x0FF0u) && size == sizeof(settings_t)) {
		uint32_t seq0 = seq + SETTINGS_FORK_PAGES + SETTINGS_UP_PAGES - 1u;
		for (unsigned j = SETTINGS_FORK_PAGES; j-- > 0;) {
			uint8_t p[SETTINGS_PAGE_BYTES];
			size_t off = j * SETTINGS_FORK_CHUNK, n = SETTINGS_FORK_BYTES - off;
			n = n < SETTINGS_FORK_CHUNK ? n : SETTINGS_FORK_CHUNK;
			p[0] = (uint8_t)seq0;
			p[1] = (uint8_t)(seq0 >> 8);
			p[2] = (uint8_t)(seq0 >> 16);
			p[3] = (uint8_t)(seq0 >> 24);
			memcpy(&p[4], (const uint8_t *)s + SETTINGS_UP_BYTES + off, n);
			put_record(&map, sector, slot++, seq++, (uint16_t)(field | ((SETTINGS_FORK_PAGE0 + j) << SETTINGS_PAGE_SHIFT)),
				   (uint16_t)(4u + n), p, true, true);
		}
		size = SETTINGS_UP_BYTES;
	}
	unsigned pages = (unsigned)((size + SETTINGS_PAGE_BYTES - 1u) / SETTINGS_PAGE_BYTES);
	for (unsigned k = pages; k-- > 0;) {
		size_t n = size - k * SETTINGS_PAGE_BYTES;
		put_record(&map, sector, slot++, seq++, (uint16_t)(field | (k << SETTINGS_PAGE_SHIFT)),
			   (uint16_t)(n < SETTINGS_PAGE_BYTES ? n : SETTINGS_PAGE_BYTES),
			   (const uint8_t *)s + k * SETTINGS_PAGE_BYTES, true, true);
	}
}

static uint16_t slot_field(unsigned sector, unsigned slot)
{
	const uint8_t *r = &sim_flash_data[map.settings_addr + sector * STORAGE_SECTOR + slot * 256u];
	return (uint16_t)(r[8] | (r[9] << 8));
}

static void test_settings_owner(void)
{
	settings_t s, old, other;
	settings_stats_t st;

	// 1. An update from a RadioFoundry without the tag: its set is read (no tagged record in the ring), and saved
	// again with the tag at the next poll though nothing changed
	sim_flash_create(FLASH_SIZE, &map);
	settings_defaults(&old);
	old.power_levels = board.power_count;
	old.squelch = 4;
	old.vfo2_rx_hz = 433500000u;
	old.kp_salt = 0x11223344u;
	put_set(0, 0, 10, SETTINGS_LAYOUT, &old, sizeof(old));
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.untagged == SETTINGS_PAGES && st.untagged_read && !st.dirty);
	CHECK(memcmp(&s, &old, sizeof(s)) == 0);
	settings_poll(0);
	settings_get_stats(&st);
	CHECK(st.saves == 1 && st.seq == 9u + SETTINGS_PAGES + SETTINGS_SAVE_RECS &&
	      st.slot == SETTINGS_PAGES + SETTINGS_SAVE_RECS - 1u);
	CHECK((slot_field(0, st.slot) & 0x0FFFu) == SETTINGS_LAYOUT_TAGGED && SETTINGS_LAYOUT_TAGGED != SETTINGS_LAYOUT);
	uint32_t u0 = sim_flash_units();
	settings_poll(100);	// once
	CHECK(sim_flash_units() == u0);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.untagged_read && st.untagged == SETTINGS_PAGES && memcmp(&s, &old, sizeof(s)) == 0);
	settings_poll(0);
	CHECK(sim_flash_units() == u0);		// tagged: nothing to save again

	// 2. The bench finding: another firmware with the same record format and layout number, its own fields (528
	// bytes of them), ran on the radio and saved, with newer sequence numbers. Its records are not read: the radio
	// comes back to its own set, the other firmware's records stay as they are, and the next save goes past them
	memset(&other, 0x5A, sizeof(other));
	other.squelch = 9;
	put_set(0, SETTINGS_PAGES + SETTINGS_SAVE_RECS, 100, SETTINGS_LAYOUT, &other, 528);
	uint8_t *snap = malloc(FLASH_SIZE);
	memcpy(snap, sim_flash_data, FLASH_SIZE);
	u0 = sim_flash_units();
	boot();
	settings_poll(0);
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.untagged_read && st.untagged == 2u * SETTINGS_PAGES);
	CHECK(memcmp(&s, &old, sizeof(s)) == 0 && s.squelch == 4);
	CHECK(sim_flash_units() == u0 && memcmp(snap, sim_flash_data, FLASH_SIZE) == 0);	// nothing written
	settings_begin()->squelch = 5;
	settings_end(1);
	CHECK(settings_flush());
	settings_get_stats(&st);
	CHECK(st.seq == 102u + SETTINGS_SAVE_RECS && st.sector == 0 &&
	      st.slot == 2u * SETTINGS_PAGES + 2u * SETTINGS_SAVE_RECS - 1u);
	CHECK(memcmp(snap + map.settings_addr, sim_flash_data + map.settings_addr, (2u * SETTINGS_PAGES + SETTINGS_SAVE_RECS) * 256u) == 0);
	boot();
	settings_read(&s);
	CHECK(s.squelch == 5 && s.vfo2_rx_hz == 433500000u && s.kp_salt == 0x11223344u);
	free(snap);

	// 3. Only records with someone else's tag: never read, the defaults (and saved over in time, as any old record)
	sim_flash_create(FLASH_SIZE, &map);
	put_set(1, 0, 7, (uint16_t)(SETTINGS_LAYOUT | (0x33u << SETTINGS_OWNER_SHIFT)), &other, sizeof(other));
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.untagged == SETTINGS_PAGES && !st.untagged_read && s.squelch == SETTINGS_UNSET8);
	settings_begin()->squelch = 2;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	CHECK(s.squelch == 2);

	// 4. Tagged sets are never mixed: a page 0 whose other pages are gone (another firmware's ring erased their
	// sector) takes their defaults, not an older set's pages
	sim_flash_create(FLASH_SIZE, &map);
	old.squelch = 1;
	put_set(0, 0, 1, SETTINGS_LAYOUT_TAGGED, &old, sizeof(old));
	old.squelch = 2;
	put_record(&map, 1, 0, 9, SETTINGS_LAYOUT_TAGGED, SETTINGS_PAGE_BYTES, &old, true, true);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_UPGRADED && st.seq == 9 && s.squelch == 2 && s.vfo2_rx_hz == 0 && s.kp_salt == 0);
	CHECK(sim_flash_violations() == 0);
}

// settings_stats_t.lost: the load took the defaults though the area held something (key-pin.md 5.1). Not for a blank
// ring, a claimed one, or a set that loads
static void test_settings_lost(void)
{
	settings_t other;
	settings_stats_t st;

	// A new radio: a blank ring (storage_init writes its ownership mark, nobody's settings)
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && !st.lost);
	boot();						// the mark alone, again
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && !st.lost);
	// A set saved and loaded
	settings_begin()->squelch = 3;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.lost);
	// Only records with someone else's tag: the defaults, lost
	sim_flash_create(FLASH_SIZE, &map);
	memset(&other, 0x5A, sizeof(other));
	put_set(1, 0, 7, (uint16_t)(SETTINGS_LAYOUT | (0x33u << SETTINGS_OWNER_SHIFT)), &other, sizeof(other));
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.lost);
	// ... until a set of ours is saved over them
	settings_begin()->squelch = 2;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.lost);
	// The mark and a torn slot (a first save cut, or a set damaged): lost
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	junk(map.settings_addr + 256u, 64, 9);
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.skipped == 1 && st.lost);
	// No valid record at all beside other bytes: another firmware's area (or ours damaged past reading), lost; after
	// the claim the ring is blank and ours, and the mark of the load stays for this run
	sim_flash_create(FLASH_SIZE, &map);
	junk(map.settings_addr, 512, 3);
	sim_flash_power_on();
	CHECK(!storage_init());
	CHECK(settings_init() == SETTINGS_FOREIGN);
	settings_get_stats(&st);
	CHECK(st.lost);
	CHECK(storage_claim_request());
	settings_poll(0);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.lost && st.saves == 1);
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.lost);
	CHECK(sim_flash_violations() == 0);
}

// A set of ours with records that aren't ours written after it (settings_stats_t.stale, 2.2 "Going back"): flashed
// back to a firmware without the tag, which saved, and forward again. The settings come back as they were before; an
// OTAR net in them doesn't (the key pair, the keysets, the counters are from before the other firmware ran)
static void test_settings_stale(void)
{
	settings_t mine, other, s;
	settings_stats_t st;

	sim_flash_create(FLASH_SIZE, &map);
	settings_defaults(&mine);
	mine.power_levels = board.power_count;
	mine.squelch = 4;
	mine.otar_net.net_id = 0x1234;
	mine.otar_net.flags = OTAR_NET_IN;
	memset(mine.otar_net.priv, 0x77, sizeof(mine.otar_net.priv));
	mine.otar_msgnum = 4000;
	mine.otar_seen = 55;
	mine.otar_seen_id[0] = 4674131u;
	mine.otar_chan.rx_hz = 446006250u;
	mine.otar_run[0] = 1;
	// Records that aren't ours, older than the set: nothing ran after it
	memset(&other, 0x5A, sizeof(other));
	put_set(0, 0, 3, SETTINGS_LAYOUT, &other, 528);
	put_set(0, SETTINGS_PAGES, 10, SETTINGS_LAYOUT_TAGGED, &mine, sizeof(mine));
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.stale && !st.dirty && memcmp(&s, &mine, sizeof(s)) == 0);
	// ... and newer: the other firmware ran and saved since. The set is kept, its net is not
	put_set(0, SETTINGS_PAGES + SETTINGS_SAVE_RECS, 100, SETTINGS_LAYOUT, &other, 528);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.stale && st.seq == 9u + SETTINGS_SAVE_RECS && s.squelch == 4);
#if CONFIG_OTAR
	static const uint8_t zero[32];
	// Out of the net, the key pair gone; its copies in the ring's older records are owed a scrub (the engine's)
	CHECK(st.dirty && s.otar_net.flags == OTAR_NET_SCRUB && s.otar_net.net_id == 0 &&
	      memcmp(s.otar_net.priv, zero, 32) == 0);
	CHECK(s.otar_seen == 0 && s.otar_seen_id[0] == 0 && s.otar_chan.rx_hz == 0 && s.otar_run[0] == 0);
	CHECK(s.otar_msgnum == 4000);		// this radio's own message number never goes back
	// Saved at the first poll; from then on our set is the newest and nothing is stale
	settings_poll(SETTINGS_SAVE_DELAY_MS);
	settings_get_stats(&st);
	CHECK(st.saves == 1 && !st.dirty);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.stale && !st.dirty && s.squelch == 4 &&
	      s.otar_net.flags == OTAR_NET_SCRUB &&
	      s.otar_msgnum == 4000);
#endif
	// A stale set without a net: nothing to drop, nothing written
	sim_flash_create(FLASH_SIZE, &map);
	settings_defaults(&mine);
	mine.power_levels = board.power_count;
	mine.squelch = 6;
	put_set(0, 0, 10, SETTINGS_LAYOUT_TAGGED, &mine, sizeof(mine));
	put_set(0, SETTINGS_SAVE_RECS, 100, SETTINGS_LAYOUT, &other, 528);
	boot();
	uint32_t u0 = sim_flash_units();
	settings_poll(SETTINGS_SAVE_DELAY_MS);
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.stale && !st.dirty && sim_flash_units() == u0 && memcmp(&s, &mine, sizeof(s)) == 0);
	CHECK(sim_flash_violations() == 0);
}

#if CONFIG_ZEROIZE
// --- the scrub (settings_scrub, zeroize.md 4.1): power-safe ---

#define SCRUB_SECRET	0xC0DE1234u

static bool secret_found(void)
{
	static const uint8_t pat[4] = { 0x34, 0x12, 0xDE, 0xC0 };
	for (uint32_t a = 0; a + 4u <= FLASH_SIZE; a++) {
		if (sim_flash_data[a] == pat[0] && memcmp(&sim_flash_data[a], pat, 4) == 0) {
			return true;
		}
	}
	return false;
}

static unsigned ring_records(const hal_flash_map_t *m)
{
	unsigned n = 0;
	for (uint32_t a = m->settings_addr; a < m->settings_addr + m->settings_size; a += 256u) {
		n += storage_slot_check(&sim_flash_data[a]) == STORAGE_SLOT_VALID;
	}
	return n;
}

// A secret in the settings and `saves` saves with it (old copies round the ring), then what Leave the net and the
// emergency wipe do: the secret zeroed in the live settings and the scrub. With a power cut after every flash unit of
// it: the radio comes up on its own settings (the key PIN's, the wipe code's: never the defaults), with the secret or
// without, and the scrub run again leaves no copy
static bool scrub(bool ring)
{
	return ring ? settings_scrub_ring() == SETTINGS_SCRUB_DONE : settings_scrub();
}

// ring: Leave's scrub of the ring alone (settings_scrub_ring), else the wipe's (settings_scrub)
static void scrub_cut_run(const hal_flash_map_t *m, unsigned saves, bool ring)
{
	settings_t s;
	settings_stats_t st;

	sim_flash_create(FLASH_SIZE, m);
	boot();
	for (unsigned i = 1; i <= saves; i++) {
		settings_t *w = settings_begin();
		w->squelch = 3;
		w->kp_salt = 0x600DF00Du;	// stands for the key PIN and the wipe code: must survive
		w->privacy_key[0] = SCRUB_SECRET;
		// The caller's mark of a scrub owed, saved before the scrub starts and cleared with one more save after it
		// (the wipe's otar_wipe_pend, zeroize.md 4.6; Leave has its own bit): the set a cut leaves in force holds it
		w->otar_wipe_pend = i == saves;
		w->vfo_rx_hz = 1000u + i;
		settings_end(i);
		CHECK(settings_flush());
	}
	uint8_t *snapshot = malloc(FLASH_SIZE);
	memcpy(snapshot, sim_flash_data, FLASH_SIZE);
	CHECK(secret_found());
	uint32_t u0 = sim_flash_units();
	settings_begin()->privacy_key[0] = 0;
	settings_end(9999);
	CHECK(scrub(ring));
	uint32_t total = sim_flash_units() - u0;
	CHECK(!secret_found() && ring_records(m) == SETTINGS_SAVE_RECS);
	settings_get_stats(&st);
	CHECK(!st.dirty);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && s.squelch == 3 && s.kp_salt == 0x600DF00Du && s.privacy_key[0] == 0 &&
	      s.vfo_rx_hz == 1000u + saves);

	int with = 0, without = 0, defaults = 0, leftover = 0;
	for (uint32_t cut = 1; cut <= total; cut++) {
		memcpy(sim_flash_data, snapshot, FLASH_SIZE);
		boot();
		settings_begin()->privacy_key[0] = 0;
		settings_end(9999);
		sim_flash_cut_after(cut);
		scrub(ring);
		sim_flash_power_on();
		CHECK(storage_init() && storage_region() == STORAGE_REGION_OURS);
		settings_init();
		settings_read(&s);
		settings_get_stats(&st);
		if (st.load != SETTINGS_LOADED || s.squelch != 3 || s.kp_salt != 0x600DF00Du || s.vfo_rx_hz != 1000u + saves) {
			if (defaults++ == 0) {
				printf("FAIL scrub: cut after %u of %u units (after %u saves): load %u, squelch %u\n", cut, total,
				       saves, st.load, s.squelch);
			}
			failures++;
			continue;
		}
		if (s.privacy_key[0] == SCRUB_SECRET) {
			with++;
		} else {
			CHECK(s.privacy_key[0] == 0);
			without++;
		}
		// Nothing is done by hand here: old copies may be in the flash only while the set in force says a scrub is
		// owed. With the new set in force and its old sectors not erased yet that is the mark's whole job (until
		// 2026-11-29 the wipe cleared it before the scrub, and nothing finished such a scrub)
		if (secret_found()) {
			leftover++;
			CHECK(s.otar_wipe_pend == 1);
		}
		if (s.otar_wipe_pend == 0) {
			continue;	// (never: the scrub doesn't clear the caller's mark)
		}
		// The start that finds the mark runs it again (zeroize_boot; the net job for Leave), then clears the mark
		settings_begin()->privacy_key[0] = 0;
		settings_end(20000);
		CHECK(scrub(ring));
		CHECK(!secret_found() && ring_records(m) == SETTINGS_SAVE_RECS);
		settings_begin()->otar_wipe_pend = 0;
		settings_end(20001);
		CHECK(settings_flush());
		boot();
		settings_read(&s);
		CHECK(s.squelch == 3 && s.kp_salt == 0x600DF00Du && s.privacy_key[0] == 0 && s.otar_wipe_pend == 0);
		CHECK(!secret_found());
	}
	CHECK(with > 0 && without > 0 && leftover > 0);
	printf("%s scrub flash-cut count after %u saves on %u sectors: %u cut points, old set %d, new set %d, defaults %d\n",
	       ring ? "ring" : "wipe", saves, (unsigned)(m->settings_size / STORAGE_SECTOR), total, with, without, defaults);
	free(snapshot);
	CHECK(sim_flash_violations() == 0);
}

static void test_scrub_cuts(void)
{
	for (int ring = 0; ring < 2; ring++) {
		scrub_cut_run(&map, 1, ring);
		scrub_cut_run(&map, 5, ring);		// the set at the end of a sector
		scrub_cut_run(&map, 6, ring);		// ... at the start of the next
		scrub_cut_run(&map, 45, ring);		// round the ring
		// A ring of two sectors: the set in one, and across both (no sector free of it at first)
		scrub_cut_run(&map_two, 3, ring);
		scrub_cut_run(&map_two, 10, ring);
		scrub_cut_run(&map_two, 11, ring);
	}
}

static const hal_flash_map_t map_staging = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0x30000u,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
	.staging_addr = 0x30000u, .staging_size = 0x8000u,
};

// Leave's scrub at run time (settings_scrub_ring): the ring alone, and not now when it would hurt
static void test_scrub_ring(void)
{
	settings_t s;
	uint8_t sec[STORAGE_SECTOR];
	const uint32_t jr = map_staging.journal_addr, sg = map_staging.staging_addr;

	sim_flash_create(FLASH_SIZE, &map_staging);
	boot();
	for (unsigned i = 0; i < 20; i++) {
		settings_t *w = settings_begin();
		w->squelch = 3;
		w->privacy_key[0] = SCRUB_SECRET;
		w->vfo_rx_hz = 100u + i;
		settings_end(i);
		CHECK(settings_flush());
	}
	// A codeplug upload has data in the staging area (no commit record yet), and the journal holds the last rewrite
	fill(sec, 0x21);
	CHECK(storage_sector_write(0x22000u, sec));
	memset(&sim_flash_data[sg + STORAGE_SECTOR], 0xC7, 3u * STORAGE_SECTOR);
	uint8_t *snap = malloc(FLASH_SIZE);
	memcpy(snap, sim_flash_data, FLASH_SIZE);
	CHECK(sim_flash_data[jr + STORAGE_SECTOR] != 0xFF && !storage_write_pending());

	// 1. Under a hold (the debug link's detour): refused, nothing touched, and the release still goes back home
	CHECK(settings_hold());
	settings_t *w = settings_begin();
	w->squelch = 9;			// the detour's own settings
	w->privacy_key[0] = 0;
	settings_end(100);
	uint32_t u0 = sim_flash_units();
	CHECK(settings_scrub_ring() == SETTINGS_SCRUB_BUSY);
	CHECK(sim_flash_units() == u0 && memcmp(snap, sim_flash_data, FLASH_SIZE) == 0);
	settings_release(true);
	settings_read(&s);
	CHECK(s.squelch == 3 && s.privacy_key[0] == SCRUB_SECRET && s.vfo_rx_hz == 119u);

	// 2. While a codeplug write holds the shared buffer, or an image waits with its commit record: refused
	CHECK(storage_buffer_acquire() != NULL && storage_write_pending());
	settings_begin()->privacy_key[0] = 0;
	settings_end(200);
	CHECK(settings_scrub_ring() == SETTINGS_SCRUB_BUSY && sim_flash_units() == u0);
	storage_buffer_release();
	uint32_t magic = STORAGE_STAGE_MAGIC_TFTP;
	memcpy(&sim_flash_data[sg], &magic, 4);
	CHECK(storage_write_pending() && settings_scrub_ring() == SETTINGS_SCRUB_BUSY && sim_flash_units() == u0);
	memset(&sim_flash_data[sg], 0xFF, 4);

	// 3. Free: the ring holds the live settings alone; the journal, the staging area and everything else as they were
	CHECK(!storage_write_pending() && settings_scrub_ring() == SETTINGS_SCRUB_DONE);
	CHECK(ring_records(&map_staging) == SETTINGS_SAVE_RECS);
	CHECK(memcmp(snap + jr, sim_flash_data + jr, 2u * STORAGE_SECTOR) == 0);
	CHECK(memcmp(snap + sg, sim_flash_data + sg, map_staging.staging_size) == 0);
	CHECK(memcmp(snap, sim_flash_data, map_staging.settings_addr) == 0);
	memset(&sim_flash_data[0x22000u], 0xFF, STORAGE_SECTOR);	// (the test's own sector: not a settings record)
	memset(&sim_flash_data[jr], 0xFF, 2u * STORAGE_SECTOR);
	CHECK(!secret_found());
	boot();
	settings_read(&s);
	CHECK(s.squelch == 3 && s.privacy_key[0] == 0 && s.vfo_rx_hz == 119u);
	// The wipe's scrub does take the journal and the staging area
	memcpy(sim_flash_data, snap, FLASH_SIZE);
	boot();
	CHECK(settings_scrub() && sim_flash_data[jr + STORAGE_SECTOR] == 0xFF && sim_flash_data[sg + STORAGE_SECTOR] == 0xFF);
	free(snap);
	CHECK(sim_flash_violations() == 0);
}
#endif

static void other_task_flush(void) { CHECK(settings_flush()); }

// Two tasks save the same change (the UI's flush, the housekeeping task's poll): both read "dirty" before either
// takes the storage lock. The one that gets the lock second finds the set saved and writes nothing
static void test_save_once(void)
{
	settings_stats_t st;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_begin()->squelch = 4;
	settings_end(1);
	uint32_t u0 = sim_flash_units();
	lock_hook = other_task_flush;		// the other task saves while this one waits for the lock
	CHECK(settings_flush());
	uint32_t one = sim_flash_units() - u0;
	settings_get_stats(&st);
	CHECK(st.saves == 1 && !st.dirty && lock_hook == NULL);
	settings_begin()->squelch = 5;		// one save alone costs the same
	settings_end(2);
	u0 = sim_flash_units();
	CHECK(settings_flush() && sim_flash_units() - u0 == one);
	boot();
	CHECK(SETTINGS_FIELD(squelch) == 5);
}

// A flash whose programs fail: settings_poll doesn't try the save again ten times a second
static void test_poll_backoff(void)
{
	settings_stats_t st;
	uint32_t e0 = 0, e1 = 0;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_begin()->squelch = 4;
	settings_end(0);
	CHECK(settings_flush());
	sim_flash_bad_range(map.settings_addr, map.settings_size);
	for (unsigned k = 0; k < 8; k++) {
		e0 += sim_flash_erases(map.settings_addr + k * STORAGE_SECTOR);
	}
	settings_begin()->squelch = 5;
	settings_end(1000);
	for (uint32_t t = 1000; t <= 61000u; t += 100u) {	// a minute of the housekeeping task's polls
		settings_poll(t);
	}
	for (unsigned k = 0; k < 8; k++) {
		e1 += sim_flash_erases(map.settings_addr + k * STORAGE_SECTOR);
	}
	settings_get_stats(&st);
	// tries at 3 s, then 4, 8, 16 and 32 s after the one before (not 580 of them)
	CHECK(st.failures >= 2 && st.failures <= 5 && st.dirty && e1 - e0 <= 2u * st.failures);
	printf("poll backoff: %u failed saves and %u erases in a minute of polls\n", (unsigned)st.failures, (unsigned)(e1 - e0));
	// The flash works again: the next try saves, and a flush never waits
	sim_flash_bad_range(0, 0);
	CHECK(settings_flush());
	settings_begin()->squelch = 6;
	settings_end(70000u);
	settings_poll(70100u);
	settings_get_stats(&st);
	CHECK(st.dirty);			// resting its 2 s, as ever
	settings_poll(72100u);
	settings_get_stats(&st);
	CHECK(!st.dirty);
	boot();
	CHECK(SETTINGS_FIELD(squelch) == 6);
}

// --- the UTC clock (core/support/utc_clock.c; compiled into this test: it has none of its own) ---
#include "support/utc_clock.c"

static void test_utc_clock(void)
{
	int64_t s = 0;
	uint8_t src = 0;

	utc_clock_clear();
	CHECK(!utc_clock_now(5, &s, &src));
	// The radio task sets the base with its now; a reader on another task took its own now a few ms earlier
	utc_clock_set(1800000000, 100000u, UTC_SRC_GPS);
	CHECK(utc_clock_now(99997u, &s, &src) && s == 1800000000 && src == UTC_SRC_GPS);	// not + 49.7 days
	CHECK(utc_clock_now(100000u - 60000u, &s, NULL) && s == 1800000000);
	CHECK(utc_clock_now(100000u, &s, NULL) && s == 1800000000);
	CHECK(utc_clock_now(100999u, &s, NULL) && s == 1800000000);
	CHECK(utc_clock_now(103000u, &s, NULL) && s == 1800000003);
	// the same across the millisecond clock's wrap
	utc_clock_set(1800000000, 2u, UTC_SRC_NET);
	CHECK(utc_clock_now(0xFFFFFFFEu, &s, NULL) && s == 1800000000);
	utc_clock_set(1800000000, 0xFFFFFFF0u, UTC_SRC_NET);
	CHECK(utc_clock_now(0x00000FB8u, &s, NULL) && s == 1800000004);
	// A keep with a now just before the base moves nothing; time that really passed still counts, up to the keep
	utc_clock_set(1800000000, 100000u, UTC_SRC_HAND);
	utc_clock_keep(99990u);
	CHECK(utc_clock_now(101000u, &s, NULL) && s == 1800000001);
	CHECK(utc_clock_now(100000u + UTC_KEEP_MS, &s, NULL) && s == 1800000000 + (int64_t)(UTC_KEEP_MS / 1000u));
	utc_clock_keep(100000u + UTC_KEEP_MS + 500u);
	CHECK(utc_clock_now(100000u + UTC_KEEP_MS + 2000u, &s, NULL) && s == 1800000000 + (int64_t)(UTC_KEEP_MS / 1000u) + 2);
	utc_clock_clear();
}
