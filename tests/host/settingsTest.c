// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// core/storage (the sector journal) and core/settings (the record ring) on a simulated NOR flash, with power cuts
// at every point of a save and of a sector rewrite: after the next boot the old or the new content is there, whole,
// never a mix; wear goes round the ring; old and new record sizes load.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "storage/storage.h"
#include "settings/settings.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

// lock_hook: run once inside the next storage_lock(), before it returns: what another task did while this one waited
// for the lock (test_save_once)
static void (*lock_hook)(void);
void storage_lock(void)
{
	void (*h)(void) = lock_hook;
	lock_hook = NULL;
	if (h != NULL) {
		h();
	}
}
void storage_unlock(void) {}
void storage_quick_lock(void) {}
void storage_quick_unlock(void) {}

#define FLASH_SIZE	0x40000u

static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

const board_t board = { .name = "test", .flash = &sim_flash, .power_count = 5 };

static void boot(void)
{
	sim_flash_power_on();
	CHECK(storage_init());
	settings_init();
}

// --- the journal ---

static void fill(uint8_t *b, uint8_t seed)
{
	for (unsigned i = 0; i < STORAGE_SECTOR; i++) {
		b[i] = (uint8_t)(seed + i * 7u + (i >> 8));
	}
}

static void test_journal_basic(void)
{
	uint8_t a[STORAGE_SECTOR];
	storage_stats_t st;

	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	fill(a, 1);
	CHECK(storage_sector_write(0x3000u, a));
	CHECK(memcmp(&sim_flash_data[0x3000], a, STORAGE_SECTOR) == 0);
	CHECK(storage_sector_write(0x3000u, a));	// same content: skipped
	storage_get_stats(&st);
	CHECK(st.sector_writes == 1 && st.sector_skips == 1);
	CHECK(!storage_sector_write(0x3001u, a));	// unaligned
	CHECK(!storage_sector_write(map.journal_addr, a));	// the journal itself
	CHECK(!storage_sector_write(FLASH_SIZE, a));
	// A range across two sectors, merged with what is there
	uint8_t s[100];
	memset(s, 0x42, sizeof(s));
	CHECK(storage_write(0x3FD0u, s, sizeof(s)));
	CHECK(sim_flash_data[0x3FCF] == a[0xFCF] && sim_flash_data[0x3FD0] == 0x42 && sim_flash_data[0x4033] == 0x42 &&
	      sim_flash_data[0x4034] == 0xFF);
	// The shared buffer: refused while taken
	uint8_t *b = storage_buffer_acquire();
	CHECK(b != NULL && storage_buffer_acquire() == NULL);
	CHECK(!storage_write(0x5000u, s, 4));
	storage_buffer_release();
	CHECK(storage_write(0x5000u, s, 4));
	CHECK(sim_flash_violations() == 0);
}

// A power cut at every unit of a rewrite: after the boot (journal replay) the target is the old or the new sector,
// and the new one whenever the journal header was complete
static void test_journal_cuts(void)
{
	uint8_t old[STORAGE_SECTOR], neu[STORAGE_SECTOR];
	const uint32_t target = 0x6000u;
	uint32_t total;

	fill(old, 3);
	fill(neu, 99);
	sim_flash_create(FLASH_SIZE, &map);
	storage_init();
	storage_sector_write(target, old);
	uint32_t u0 = sim_flash_units();
	storage_sector_write(target, neu);
	total = sim_flash_units() - u0;

	int old_seen = 0, new_seen = 0, bad = 0;
	for (uint32_t cut = 1; cut <= total + 1; cut += (cut < 40 || total - cut < 40 || cut % 97 == 0) ? 1 : 13) {
		sim_flash_create(FLASH_SIZE, &map);
		storage_init();
		storage_sector_write(target, old);
		sim_flash_cut_after(cut);
		bool ok = storage_sector_write(target, neu);
		bool was_cut = sim_flash_is_cut();
		CHECK(ok != was_cut || (ok && !was_cut));
		boot();
		if (memcmp(&sim_flash_data[target], neu, STORAGE_SECTOR) == 0) {
			new_seen++;
		} else if (memcmp(&sim_flash_data[target], old, STORAGE_SECTOR) == 0) {
			old_seen++;
		} else {
			bad++;
			printf("FAIL journal: cut after %u of %u units leaves a mixed sector\n", cut, total);
		}
		// The journal is idle again: a later rewrite works
		CHECK(storage_sector_write(target, old));
		CHECK(memcmp(&sim_flash_data[target], old, STORAGE_SECTOR) == 0);
	}
	CHECK(bad == 0 && old_seen > 0 && new_seen > 0);
	failures += bad != 0;
	printf("journal: %d cut points, old %d new %d (rewrite = %u units)\n", old_seen + new_seen + bad, old_seen,
	       new_seen, total);
}

// --- settings ---

static void test_settings_basic(void)
{
	settings_t s;
	settings_stats_t st;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.seq == 0);
	settings_read(&s);
	CHECK(s.brightness == 100 && s.squelch == SETTINGS_UNSET8 && s.beeps == 1);
	CHECK(s.satellite_index == SETTINGS_UNSET8);
	CHECK((s.accent & SETTINGS_AUDIO_MASK) == 0);	// noise reduction on, AGC off (a record from before them: also 0)
	// Zone shares accepted by default, and by a record that stored the old Off (0) or Ask (1); only 2 turns them off
	CHECK(s.zs_offers == 0 && settings_zs_accept(&s));
	s.zs_offers = 1;
	CHECK(settings_zs_accept(&s));
	s.zs_offers = SETTINGS_ZS_OFF;
	CHECK(!settings_zs_accept(&s));

	settings_t *w = settings_begin();
	w->vfo_rx_hz = 146520000;
	w->squelch = 3;
	strcpy(w->radio_name, "Q0TEST");
	w->accent = SETTINGS_AUDIO_NO_NOISE_REDUCTION | SETTINGS_AUDIO_AGC | 3u;	// beside a highlight color
	settings_end(1000);
	settings_poll(1500);			// not rested yet
	settings_get_stats(&st);
	CHECK(st.dirty && st.saves == 0);
	w = settings_begin();
	w->squelch = 4;				// another change restarts the wait
	settings_end(2500);
	settings_poll(4000);
	settings_get_stats(&st);
	CHECK(st.dirty && st.saves == 0);
	settings_poll(4500);
	settings_get_stats(&st);
	CHECK(!st.dirty && st.saves == 1 && st.seq == SETTINGS_PAGES);	// the last page is record 1, page 0 the last
	// No change, no save
	settings_begin();
	settings_end(5000);
	settings_poll(9000);
	settings_get_stats(&st);
	CHECK(st.saves == 1);

	boot();
	settings_get_stats(&st);
	settings_read(&s);
	CHECK(st.load == SETTINGS_LOADED && st.seq == SETTINGS_PAGES);
	CHECK(s.vfo_rx_hz == 146520000 && s.squelch == 4 && strcmp(s.radio_name, "Q0TEST") == 0);
	CHECK(s.accent == (SETTINGS_AUDIO_NO_NOISE_REDUCTION | SETTINGS_AUDIO_AGC | 3u));

	// A change undone before the save: nothing written
	w = settings_begin();
	w->squelch = 9;
	settings_end(10000);
	w = settings_begin();
	w->squelch = 4;
	settings_end(10100);
	settings_get_stats(&st);
	CHECK(!st.dirty);
	CHECK(sim_flash_violations() == 0);
}

// Many saves: every sector of the ring is used, erases spread evenly, the newest always loads
static void test_settings_wear(void)
{
	settings_stats_t st;
	settings_t s;
	const unsigned sectors = map.settings_size / STORAGE_SECTOR;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	for (uint32_t i = 1; i <= 1000; i++) {
		settings_t *w = settings_begin();
		w->vfo_rx_hz = 430000000u + i;
		settings_end(i * 10);
		CHECK(settings_flush());
	}
	settings_get_stats(&st);
	CHECK(st.saves == 1000 && st.seq == 1000u * SETTINGS_PAGES && st.failures == 0);
	uint32_t lo = 0xFFFFFFFFu, hi = 0;
	for (unsigned k = 0; k < sectors; k++) {
		uint32_t e = sim_flash_erases(map.settings_addr + k * STORAGE_SECTOR);
		lo = e < lo ? e : lo;
		hi = e > hi ? e : hi;
	}
	CHECK(hi - lo <= 1 && lo >= 14);	// 2000 records (two pages a save) / 16 per sector = 125 over 8 sectors
	printf("settings wear: 1000 saves, %u..%u erases per sector over %u sectors\n", lo, hi, sectors);
	boot();
	settings_read(&s);
	CHECK(s.vfo_rx_hz == 430001000u);
	CHECK(sim_flash_violations() == 0);
}

// A power cut at every unit of a save, at a sector boundary and inside a sector: the next boot loads the old or the
// new record, never defaults, and the next save works
static void cut_run(unsigned saves_before)
{
	settings_t s;
	uint32_t total;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	for (unsigned i = 1; i <= saves_before; i++) {
		settings_t *w = settings_begin();
		w->vfo_rx_hz = w->vfo2_rx_hz = 1000u + i;
		settings_end(i);
		settings_flush();
	}
	uint8_t *snapshot = malloc(FLASH_SIZE);
	memcpy(snapshot, sim_flash_data, FLASH_SIZE);
	uint32_t u0 = sim_flash_units();
	settings_t *w = settings_begin();
	w->vfo_rx_hz = w->vfo2_rx_hz = 777777u;
	settings_end(9999);
	settings_flush();
	total = sim_flash_units() - u0;

	int old_seen = 0, new_seen = 0;
	for (uint32_t cut = 1; cut <= total; cut++) {
		memcpy(sim_flash_data, snapshot, FLASH_SIZE);
		boot();
		w = settings_begin();
		w->vfo_rx_hz = w->vfo2_rx_hz = 777777u;
		settings_end(9999);
		sim_flash_cut_after(cut);
		settings_flush();
		boot();
		settings_read(&s);
		if (s.vfo2_rx_hz != s.vfo_rx_hz) {	// both pages of one save, never one of each
			printf("FAIL settings: cut after %u of %u units mixes pages (%u, %u)\n", cut, total, s.vfo_rx_hz,
			       s.vfo2_rx_hz);
			failures++;
		} else if (s.vfo_rx_hz == 777777u) {
			new_seen++;
		} else if (s.vfo_rx_hz == 1000u + saves_before) {
			old_seen++;
		} else {
			printf("FAIL settings: cut after %u of %u units (after %u saves) loads %u\n", cut, total,
			       saves_before, s.vfo_rx_hz);
			failures++;
		}
		// And it keeps working afterwards
		settings_begin()->vfo_rx_hz = 555u;
		settings_end(20000);
		CHECK(settings_flush());
		boot();
		settings_read(&s);
		CHECK(s.vfo_rx_hz == 555u);
	}
	CHECK(old_seen > 0 && new_seen > 0);
	printf("settings cuts after %u saves: %u cut points, old %d new %d\n", saves_before, total, old_seen, new_seen);
	free(snapshot);
}

static void test_settings_cuts(void)
{
	// (slot 0 of the ring holds the ownership mark, so save n goes to slots 2n - 1 and 2n)
	cut_run(1);		// inside a sector
	cut_run(7);		// page 1 in the last slot of a sector, page 0 after the erase of the next
	cut_run(8);		// both pages in the next sector
	cut_run(8 * 8 - 1);	// round the ring: the erase of the first sector again
}

// Records from an older firmware (fewer fields) and a newer one (more), and an incompatible layout
static void test_settings_versions(void)
{
	settings_stats_t st;
	settings_t s;

	for (int variant = 0; variant < 3; variant++) {
		sim_flash_create(FLASH_SIZE, &map);
		uint8_t r[256];
		memset(r, 0xFF, sizeof(r));
		uint16_t n = variant == 0 ? 8 : variant == 1 ? 200 : 8;
		uint16_t layout = variant == 2 ? SETTINGS_LAYOUT + 1 : SETTINGS_LAYOUT;
		memcpy(r, "OSET", 4);
		r[4] = 5; r[5] = r[6] = r[7] = 0;
		r[8] = (uint8_t)layout; r[9] = 0;
		r[10] = (uint8_t)n; r[11] = 0;
		memset(&r[12], 0, n);
		r[12] = 1;		// vfo = 1
		r[13] = 7;		// squelch 7
		uint32_t crc = storage_crc32(0, r, 12u + n);
		memcpy(&r[12 + n], &crc, 4);	// host is little endian like the radio
		memset(&r[252], 0, 4);
		memcpy(&sim_flash_data[map.settings_addr + 3 * STORAGE_SECTOR], r, sizeof(r));
		boot();
		settings_get_stats(&st);
		settings_read(&s);
		if (variant < 2) {
			CHECK(st.load == SETTINGS_UPGRADED && st.seq == 5 && s.vfo == 1 && s.squelch == 7);
			if (variant == 0) {
				CHECK(s.brightness == 100 && s.beeps == 1);	// fields it didn't know: defaults
			}
			// The next save follows it in the same sector
			settings_begin()->squelch = 2;
			settings_end(1);
			CHECK(settings_flush());
			settings_get_stats(&st);
			// the pages at slots 1 .. SETTINGS_PAGES, page 0 last
			CHECK(st.seq == 5u + SETTINGS_PAGES && st.sector == 3 && st.slot == SETTINGS_PAGES);
		} else {
			CHECK(st.load == SETTINGS_DEFAULTS && s.squelch == SETTINGS_UNSET8);
		}
	}
	// Garbage in a slot (a torn write) is skipped, counted, never reused
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_begin()->squelch = 1;
	settings_end(1);
	settings_flush();
	// (slot 0: the ownership mark storage_init wrote on the blank ring, slots 1 .. SETTINGS_PAGES: the record's pages)
	sim_flash_data[map.settings_addr + (SETTINGS_PAGES + 1u) * 256 + 7] = 0x12;	// junk in the next slot
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.skipped == 1 && st.slot == SETTINGS_PAGES);
	settings_begin()->squelch = 2;
	settings_end(2);
	CHECK(settings_flush());
	settings_get_stats(&st);
	CHECK(st.slot == 2u * SETTINGS_PAGES + 1u);	// past the junk slot
	// No flash map: RAM only
	sim_flash.map = NULL;
	CHECK(!storage_init());
	CHECK(settings_init() == SETTINGS_RAM);
	settings_begin()->squelch = 3;
	settings_end(3);
	CHECK(!settings_flush());
	settings_read(&s);
	CHECK(s.squelch == 3);
}

// --- the foreign region guard ---

static void junk(uint32_t addr, uint32_t len, uint8_t seed)
{
	for (uint32_t i = 0; i < len; i++) {
		sim_flash_data[addr + i] = (uint8_t)(seed + i * 13u + (i >> 7));
	}
}

// A boot that may find the region foreign (boot() checks it isn't)
static bool boot_any(void)
{
	sim_flash_power_on();
	bool ok = storage_init();
	settings_init();
	return ok;
}

// A detour's hold while the settings area is claimed: the release goes back to the state before the hold, and the
// claimed area then gets that state saved (not the "nothing stored" filler the claim puts in saved)
static void test_hold_claim(void)
{
	settings_stats_t st;
	settings_t s;

	sim_flash_create(FLASH_SIZE, &map);
	junk(map.settings_addr + 2 * STORAGE_SECTOR, 3000, 7);
	CHECK(!boot_any() && storage_region() == STORAGE_REGION_FOREIGN);
	settings_begin()->squelch = 5;
	settings_end(100);
	CHECK(settings_hold());
	settings_begin()->squelch = 9;		// the detour's change
	settings_end(200);
	CHECK(storage_claim_request());
	settings_poll(6000);			// claimed during the hold: nothing saved yet
	settings_get_stats(&st);
	CHECK(st.saves == 0);
	settings_release(true);
	settings_read(&s);
	CHECK(s.squelch == 5 && s.vfo_ts == 1);	// home, not 0xFF
	settings_get_stats(&st);
	CHECK(st.dirty);
	settings_poll(20000);
	CHECK(boot_any());
	settings_read(&s);
	CHECK(s.squelch == 5);
	CHECK(sim_flash_violations() == 0);
}

static void test_foreign(void)
{
	uint8_t a[STORAGE_SECTOR];
	settings_stats_t st;
	storage_stats_t ss;
	settings_t s;
	const uint32_t ring = map.settings_addr, jr = map.journal_addr;

	// Another firmware's data in the ring and in J0: foreign, nothing erased or programmed there, defaults in RAM
	sim_flash_create(FLASH_SIZE, &map);
	junk(ring + 2 * STORAGE_SECTOR, 3000, 7);
	junk(jr, 100, 9);
	uint8_t *snap = malloc(FLASH_SIZE);
	memcpy(snap, sim_flash_data, FLASH_SIZE);
	uint32_t u0 = sim_flash_units();
	CHECK(!boot_any());
	CHECK(storage_region() == STORAGE_REGION_FOREIGN && !storage_ready());
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_FOREIGN);
	settings_begin()->squelch = 5;
	settings_end(100);
	settings_poll(5000);
	CHECK(!settings_flush());
	settings_read(&s);
	CHECK(s.squelch == 5);			// the radio runs on, from RAM
	fill(a, 5);
	CHECK(!storage_sector_write(0x3000u, a));	// no journal use: codeplug edits and CPS commits fail
	CHECK(!storage_write(0x3000u, a, 16));
	storage_get_stats(&ss);
	CHECK(ss.foreign_refusals == 2 && ss.foreign_slots > 0 && !ss.claim_pending);
	CHECK(sim_flash_units() == u0 && memcmp(snap, sim_flash_data, FLASH_SIZE) == 0);
	// The same at the next boot (nothing was "repaired")
	CHECK(!boot_any() && storage_region() == STORAGE_REGION_FOREIGN);
	CHECK(memcmp(snap, sim_flash_data, FLASH_SIZE) == 0);
	settings_begin()->squelch = 5;		// (the boot started from the defaults again)
	settings_end(200);

	// The debug link's read window: the ring, the journal, the calibration copy; nothing else
	CHECK(storage_debug_read_allowed(ring, map.settings_size));
	CHECK(storage_debug_read_allowed(jr, 2 * STORAGE_SECTOR));
	CHECK(storage_debug_read_allowed(map.calibration_addr, map.calibration_size));
	CHECK(!storage_debug_read_allowed(ring - 1, 2));
	CHECK(!storage_debug_read_allowed(jr + 2 * STORAGE_SECTOR - 1, 2));
	CHECK(!storage_debug_read_allowed(map.calibration_addr + 0x1F0, 0x20));
	CHECK(!storage_debug_read_allowed(0x3000u, 16) && !storage_debug_read_allowed(ring, 0));
	CHECK(!storage_debug_read_allowed(0xFFFFFFF0u, 0x20));

	// Claim: the housekeeping erases the ring and the journal, then saves what the radio runs with
	CHECK(storage_claim_request() && storage_claim_pending());
	settings_poll(6000);
	CHECK(storage_region() == STORAGE_REGION_OURS && storage_ready() && !storage_claim_pending());
	settings_get_stats(&st);
	CHECK(!st.dirty && st.saves == 1);
	CHECK(sim_flash_data[jr] == 0xFF && sim_flash_data[jr + STORAGE_SECTOR + 5] == 0xFF);
	CHECK(sim_flash_data[ring + 2 * STORAGE_SECTOR + 5] == 0xFF);
	CHECK(memcmp(snap + 0x20000, sim_flash_data + 0x20000, FLASH_SIZE - 0x20000) == 0);	// nothing else touched
	CHECK(storage_sector_write(0x3000u, a));
	CHECK(boot_any());
	settings_get_stats(&st);
	settings_read(&s);
	CHECK(st.load == SETTINGS_LOADED && s.squelch == 5);
	CHECK(!storage_claim_request());	// ours: nothing to claim
	CHECK(sim_flash_violations() == 0);

	// Junk beside a valid record of ours (a torn erase in our own ring): ours, the junk is skipped
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_begin()->squelch = 6;
	settings_end(1);
	CHECK(settings_flush());
	junk(ring + 3 * STORAGE_SECTOR, 2000, 3);
	CHECK(boot_any() && storage_region() == STORAGE_REGION_OURS);
	settings_read(&s);
	CHECK(s.squelch == 6);

	// A sector copy in J1 with J0 never written, nothing else: foreign
	sim_flash_create(FLASH_SIZE, &map);
	junk(jr + STORAGE_SECTOR, STORAGE_SECTOR, 1);
	CHECK(!boot_any() && storage_region() == STORAGE_REGION_FOREIGN);
	// Our J0 header (any J1) beside junk in the ring: ours
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	CHECK(storage_sector_write(0x3000u, a));
	memset(sim_flash_data + ring, 0xFF, map.settings_size);	// no settings record (no mark either)
	junk(ring + 5 * STORAGE_SECTOR, 500, 2);
	CHECK(boot_any() && storage_region() == STORAGE_REGION_OURS);

	// A blank region gets the ownership mark; a cut in the middle of a later journal rewrite (J0 erased, J1 full)
	// then never looks foreign
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	CHECK(storage_sector_write(0x3000u, a));
	fill(a, 77);
	u0 = sim_flash_units();
	sim_flash_cut_after(STORAGE_SECTOR + 2u);	// J1 erased and programmed, J0 erased, header not yet
	CHECK(!storage_sector_write(0x3000u, a));
	CHECK(sim_flash_data[jr] == 0xFF && sim_flash_data[jr + STORAGE_SECTOR] != 0xFF);
	CHECK(boot_any() && storage_region() == STORAGE_REGION_OURS);
	// A cut inside the very first mark (a torn magic): still ours
	for (uint32_t cut = 1; cut <= 6; cut++) {
		sim_flash_create(FLASH_SIZE, &map);
		sim_flash_cut_after(cut);
		storage_init();
		CHECK(boot_any() && storage_region() == STORAGE_REGION_OURS);
	}
	free(snap);
}

// The native area on factory reset (storage_native_erase): blank stays blank, our data (the magic) is erased with
// the header sector last, anything else is left alone; a cut in the middle can be finished by running it again.
// And the deferred job the UI hands to the housekeeping task
static const hal_flash_map_t map_native = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0x30000u,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
	.native_addr = 0x30000u, .native_size = 0x8000u,
};

static int job_runs;
static void job(void *ctx) { job_runs += *(int *)ctx; }

static void test_native_and_jobs(void)
{
	const uint32_t na = map_native.native_addr, ns = map_native.native_size;
	static const uint8_t magic[4] = { 0x4F, 0x44, 0x52, 0x4E };
	uint8_t junk[16];
	memset(junk, 0x5A, sizeof(junk));

	sim_flash_create(FLASH_SIZE, &map_native);
	boot();
	CHECK(storage_native_erase() == STORAGE_NATIVE_BLANK);
	// Another firmware's bytes, no magic: untouched
	sim_flash.write(na + 0x5000u, junk, sizeof(junk));
	uint32_t e0 = sim_flash_units();
	CHECK(storage_native_erase() == STORAGE_NATIVE_FOREIGN);
	CHECK(sim_flash_units() == e0 && sim_flash_data[na + 0x5000u] == 0x5A);
	// Ours: everything erased, the header sector last
	sim_flash.write(na, magic, sizeof(magic));
	sim_flash.write(na + 0x2000u, junk, sizeof(junk));
	CHECK(storage_native_erase() == STORAGE_NATIVE_ERASED);
	for (uint32_t a = na; a < na + ns; a++) {
		if (sim_flash_data[a] != 0xFF) {
			CHECK(!"native area not blank");
			break;
		}
	}
	CHECK(sim_flash_erases(na + 0x7000u) == 0 && sim_flash_erases(na + 0x5000u) == 1 && sim_flash_erases(na) == 1);
	// A cut after the first erase: the magic is still there, a second run finishes
	sim_flash.write(na, magic, sizeof(magic));
	sim_flash.write(na + 0x6000u, junk, sizeof(junk));
	sim_flash.write(na + 0x1000u, junk, sizeof(junk));
	sim_flash_cut_after(1);
	CHECK(storage_native_erase() == STORAGE_NATIVE_FAILED);
	sim_flash_power_on();
	CHECK(memcmp(&sim_flash_data[na], magic, 4) == 0 && sim_flash_data[na + 0x6000u] == 0xFF);
	CHECK(storage_native_erase() == STORAGE_NATIVE_ERASED && sim_flash_data[na + 0x1000u] == 0xFF);
	// No native area in the map (a small chip's): nothing to empty, so a factory reset doesn't stop on it
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	e0 = sim_flash_units();
	CHECK(storage_native_erase() == STORAGE_NATIVE_BLANK && sim_flash_units() == e0);

	// Jobs: one at a time, run by the poll, then the next may come
	int one = 1;
	CHECK(!storage_job_busy() && storage_job_post(job, &one));
	CHECK(storage_job_busy() && !storage_job_post(job, &one));
	storage_job_poll();
	CHECK(job_runs == 1 && !storage_job_busy());
	storage_job_poll();
	CHECK(job_runs == 1);
	CHECK(!storage_job_post(NULL, NULL));
	CHECK(sim_flash_violations() == 0);
}


// --- records and the ring at their limits ---

// A record built from the format in docs/spec/settings-store.md 2, written straight into the simulated flash
static void put_record(const hal_flash_map_t *m, unsigned sector, unsigned slot, uint32_t seq, uint16_t layout,
		       uint16_t n, const void *payload, bool commit, bool crc_ok)
{
	uint8_t r[256];
	memset(r, 0xFF, sizeof(r));
	memcpy(r, "OSET", 4);
	memcpy(&r[4], &seq, 4);		// the host is little endian like the radios
	memcpy(&r[8], &layout, 2);
	memcpy(&r[10], &n, 2);
	if (n <= 236) {
		memcpy(&r[12], payload, n);
		uint32_t crc = storage_crc32(0, r, 12u + n) ^ (crc_ok ? 0 : 0x10u);
		memcpy(&r[12 + n], &crc, 4);
	}
	if (commit) {
		memset(&r[252], 0, 4);
	}
	memcpy(&sim_flash_data[m->settings_addr + sector * STORAGE_SECTOR + slot * 256u], r, sizeof(r));
}

// A set saved before the IP gateway ID was appended (page 1 ended at ds_ip_gateway): it loads with the gateway ID 0,
// so a radio updated from it drops off-net packets until the owner sets one
static void test_settings_gateway_upgrade(void)
{
	settings_t s, old;
	settings_stats_t st;
	uint16_t n1 = (uint16_t)(offsetof(settings_t, ds_ip_gateway) - SETTINGS_PAGE_BYTES);

	CHECK(n1 == 32);
	sim_flash_create(FLASH_SIZE, &map);
	settings_defaults(&old);
	old.squelch = 4;
	old.ds_stored = 1;
	old.vfo2_rx_hz = 446006250u;
	old.ds_ip_gateway = 0x123456u;	// past the old page's end: never stored, never read
	put_record(&map, 0, 0, 1, SETTINGS_LAYOUT | (1u << SETTINGS_PAGE_SHIFT), n1, (const uint8_t *)&old + SETTINGS_PAGE_BYTES,
		   true, true);
	put_record(&map, 0, 1, 2, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &old, true, true);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_UPGRADED && st.seq == 2 && s.squelch == 4 && s.ds_stored == 1 &&
	      s.vfo2_rx_hz == 446006250u && s.ds_ip_gateway == 0);
	// The next save stores it, and it loads whole
	settings_begin()->ds_ip_gateway = 9996543u;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && s.ds_ip_gateway == 9996543u && s.vfo2_rx_hz == 446006250u);
}

// Stored power levels count against the board's level count (power_levels): a record from before it (0), or from a
// build whose board had another count, loads with the levels back to the defaults, since the same index may name a
// higher power now; a record of this count keeps them
static void power_record(uint32_t seq, uint8_t levels)
{
	settings_t old;
	settings_defaults(&old);
	old.squelch = 3;
	old.vfo_power = 4;
	old.master_power = 4;
	old.aprs_power = 5;
	old.vfo2_power = 3;
	old.power_levels = levels;
	sim_flash_create(FLASH_SIZE, &map);
	put_record(&map, 0, 0, seq, SETTINGS_LAYOUT | (2u << SETTINGS_PAGE_SHIFT),
		   (uint16_t)(sizeof(settings_t) - 2u * SETTINGS_PAGE_BYTES), (const uint8_t *)&old + 2u * SETTINGS_PAGE_BYTES,
		   true, true);
	put_record(&map, 0, 1, seq + 1u, SETTINGS_LAYOUT | (1u << SETTINGS_PAGE_SHIFT),
		   (uint16_t)SETTINGS_PAGE_BYTES, (const uint8_t *)&old + SETTINGS_PAGE_BYTES, true,
		   true);
	put_record(&map, 0, 2, seq + 2u, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &old, true, true);
	boot();
}

static void test_settings_power_levels(void)
{
	settings_t s;
	settings_stats_t st;

	CHECK(board.power_count == 5);
	settings_defaults(&s);
	CHECK(s.power_levels == 5);
	static const uint8_t other[] = { 0, 2, 9 };	// an older record, then other counts
	for (unsigned i = 0; i < sizeof(other); i++) {
		power_record(1, other[i]);
		settings_read(&s);
		settings_get_stats(&st);
		CHECK(st.load == SETTINGS_LOADED && s.squelch == 3);
		CHECK(s.vfo_power == SETTINGS_UNSET8 && s.vfo2_power == SETTINGS_UNSET8 &&
		      s.master_power == SETTINGS_UNSET8 && s.aprs_power == 0 && s.power_levels == 5);
	}
	power_record(1, 5);
	settings_read(&s);
	CHECK(s.vfo_power == 4 && s.vfo2_power == 3 && s.master_power == 4 && s.aprs_power == 5 && s.power_levels == 5);
	// A level chosen after the reset is saved with the count, and kept
	power_record(1, 0);
	settings_begin()->master_power = 1;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	CHECK(s.master_power == 1 && s.vfo_power == SETTINGS_UNSET8 && s.power_levels == 5);
}

// hal_flash_map_end: where a map's highest area ends, so a driver can refuse a map its chip is too small for
static void test_map_end(void)
{
	hal_flash_map_t m = { .settings_addr = 0x711000u, .settings_size = 0x8000u, .journal_addr = 0x719000u,
			      .openfw_eeprom = 0x700000u, .openfw_flash = 0x720000u, .openfw_end = 0xF00000u,
			      .native_addr = 0xF00000u, .native_size = 0x100000u };
	CHECK(hal_flash_map_end(&m, 4096) == 0x1000000u);	// a 16 MB chip holds it, an 8 MB one doesn't
	m.native_size = 0;
	CHECK(hal_flash_map_end(&m, 4096) == 0xF00000u);
	m.staging_addr = 0xF40000u;
	m.staging_size = 0x40000u;
	CHECK(hal_flash_map_end(&m, 4096) == 0xF80000u);
	m.staging_size = 0x3D000u;
	m.satellite_addr = 0xF7D000u;
	m.satellite_size = 0x3000u;
	CHECK(hal_flash_map_end(&m, 4096) == 0xF80000u);
	hal_flash_map_t low = { .settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
				.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0x10000u };
	CHECK(hal_flash_map_end(&low, 4096) == 0x1B000u);		// the journal's 2 erase units end it
	CHECK(hal_flash_map_end(&low, 0x10000u) == 0x39000u);
	low.calibration_addr = 0x40000u;
	low.calibration_size = 0x1000u;
	CHECK(hal_flash_map_end(&low, 4096) == 0x41000u);
	low.calibration_size = 0;			// an area of size 0 is none, wherever its address points
	low.staging_addr = 0x80000u;
	CHECK(hal_flash_map_end(&low, 4096) == 0x1B000u);
}

// hal_flash_map_for: a board with two chip sizes (a 16 MB map and a 1 MB one) gets the map its chip holds, and a chip
// smaller than both gets none. Before the small map, a 1 MB part stored nothing and lost its settings at every restart
static void test_map_for(void)
{
	const hal_flash_map_t big = { .settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
				      .openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0xE00000u,
				      .native_addr = 0xE00000u, .native_size = 0x100000u,
				      .staging_addr = 0xF00000u, .staging_size = 0x40000u };
	const hal_flash_map_t small = { .settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
					.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0x100000u };
	CHECK(hal_flash_map_for(&big, &small, 0x1000000u, 4096) == &big);
	CHECK(hal_flash_map_for(&big, &small, 0x800000u, 4096) == &small);
	CHECK(hal_flash_map_for(&big, &small, 0x100000u, 4096) == &small);
	CHECK(hal_flash_map_for(&big, &small, 0x80000u, 4096) == NULL);
	CHECK(hal_flash_map_for(&big, NULL, 0x100000u, 4096) == NULL);		// a board with one map: as before
	CHECK(hal_flash_map_for(&big, NULL, 0x1000000u, 4096) == &big);
	CHECK(hal_flash_map_for(NULL, NULL, 0x1000000u, 4096) == NULL);
}

// The crash report's mode and target live in spare bits of accent, theme and updown_home (settings.h): each field
// keeps its own bits whatever the other one does
static void test_crash_bits(void)
{
	settings_t s;
	memset(&s, 0, sizeof s);
	CHECK(settings_crash_mode(&s) == 0 && settings_crash_contact(&s) == 0);	// an older record: off, no target
	s.accent = 5 | SETTINGS_ACCENT_PLAIN;
	s.theme = 2;
	s.updown_home = 1;
	settings_set_crash_mode(&s, 2);
	settings_set_crash_contact(&s, 1024);
	CHECK(settings_crash_mode(&s) == 2 && settings_crash_contact(&s) == 1024);
	CHECK((s.accent & (SETTINGS_ACCENT_COLOR | SETTINGS_ACCENT_PLAIN)) == (5 | SETTINGS_ACCENT_PLAIN));
	CHECK(settings_theme(&s) == 2 && settings_updown_home(&s) == 1);
	for (uint16_t n = 0; n <= 2047; n++) {
		settings_set_crash_contact(&s, n);
		if (settings_crash_contact(&s) != n || settings_theme(&s) != 2 || settings_updown_home(&s) != 1) {
			printf("FAIL crash contact %u: read %u, theme %u, updown %u\n", n, settings_crash_contact(&s),
			       settings_theme(&s), settings_updown_home(&s));
			failures++;
			break;
		}
	}
	settings_set_crash_mode(&s, 1);
	CHECK(settings_crash_mode(&s) == 1 && (s.accent & 0x0F) == (5 | SETTINGS_ACCENT_PLAIN) && !(s.accent & 0xC0));
	CHECK(!(s.updown_home & 0x80));		// bit 7 stays free
	s.theme = 0xFF;				// bits 0-1 have no out-of-range value: 3 is the night theme
	CHECK(settings_theme(&s) == 3);
}

// The Settings > Sound tones share sound_flags with the knob lock: each keeps its bits, and firmware from before the
// tones (which only sets and clears SETTINGS_KNOB_LOCK) leaves them as they are
static void test_sound_flags(void)
{
	settings_t s;
	memset(&s, 0, sizeof s);
	CHECK(settings_tones_off(&s) == 0);		// an older record: every tone on
	s.sound_flags = SETTINGS_KNOB_LOCK;
	settings_set_tones_off(&s, 0x0A);
	CHECK(settings_tones_off(&s) == 0x0A && (s.sound_flags & SETTINGS_KNOB_LOCK));
	settings_set_tones_off(&s, 0xFF);		// only four bits are kept
	CHECK(settings_tones_off(&s) == 0x0F && (s.sound_flags & 0x0Eu) == 0);
	s.sound_flags &= (uint8_t)~SETTINGS_KNOB_LOCK;	// an older firmware's knob change
	CHECK(settings_tones_off(&s) == 0x0F);
	s.sound_flags |= SETTINGS_KNOB_LOCK;
	settings_set_tones_off(&s, 0);
	CHECK(settings_tones_off(&s) == 0 && s.sound_flags == SETTINGS_KNOB_LOCK);
}

// The last dual watch B in beeps bits 1-7 and mic_gain bits 4-7: every code reads back, beeps and the mic gain stay
// Two pages: both load; a save of page 0 alone (an older firmware's) keeps page 1 from before; a page 1 newer than
// page 0 (its save cut before page 0) isn't the set's; a set without page 1 loads page 1's defaults
static void test_settings_pages(void)
{
	settings_t s, pl;
	settings_stats_t st;

	CHECK(SETTINGS_PAGES == 3);	// page 2 since OTAR's net (otar.md 5)
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_t *w = settings_begin();
	w->squelch = 6;
	w->dual_b = 1026;
	w->dual_state = SETTINGS_DUAL_ON | SETTINGS_DUAL_B_SEL;
	w->vfo2_rx_hz = 446006250u;
	w->vfo2_talk = 0x80000000u | 9996543u;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && s.squelch == 6 && s.dual_b == 1026 &&
	      s.dual_state == (SETTINGS_DUAL_ON | SETTINGS_DUAL_B_SEL) && s.vfo2_rx_hz == 446006250u &&
	      s.vfo2_talk == (0x80000000u | 9996543u));

	// A firmware without the owner tag saves page 0 only (after this firmware's SETTINGS_PAGES records): not ours to
	// read beside a tagged set (settings-store.md 2.2), which stays in force
	pl = s;
	pl.squelch = 2;
	put_record(&map, 0, SETTINGS_PAGES + 1u, SETTINGS_PAGES + 1u, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.seq == SETTINGS_PAGES && s.squelch == 6 && s.vfo2_rx_hz == 446006250u &&
	      st.untagged == 1 && !st.untagged_read);
	// and the next save of this firmware goes past it
	settings_begin()->vfo2_rx_hz = 147000000u;
	settings_end(2);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.seq == 2u * SETTINGS_PAGES + 1u && s.squelch == 6 &&
	      s.vfo2_rx_hz == 147000000u);

	// A page 1 newer than page 0 is not the set's
	settings_defaults(&pl);
	pl.squelch = 1;
	pl.vfo2_rx_hz = 440000000u;
	sim_flash_create(FLASH_SIZE, &map);
	put_record(&map, 1, 0, 9, SETTINGS_LAYOUT | (2u << SETTINGS_PAGE_SHIFT),
		   (uint16_t)(sizeof pl - 2u * SETTINGS_PAGE_BYTES), (const uint8_t *)&pl + 2u * SETTINGS_PAGE_BYTES, true,
		   true);
	put_record(&map, 1, 1, 10, SETTINGS_LAYOUT | (1u << SETTINGS_PAGE_SHIFT), SETTINGS_PAGE_BYTES,
		   (const uint8_t *)&pl + SETTINGS_PAGE_BYTES, true, true);
	put_record(&map, 1, 2, 11, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	pl.vfo2_rx_hz = 450000000u;
	put_record(&map, 1, 3, 12, SETTINGS_LAYOUT | (1u << SETTINGS_PAGE_SHIFT), SETTINGS_PAGE_BYTES,
		   (const uint8_t *)&pl + SETTINGS_PAGE_BYTES, true, true);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.seq == 11 && s.squelch == 1 && s.vfo2_rx_hz == 440000000u);
	// The next save follows the newest record (page 1 at 12), with numbers past it
	settings_begin()->squelch = 3;
	settings_end(3);
	CHECK(settings_flush());
	settings_get_stats(&st);
	CHECK(st.seq == 12u + SETTINGS_PAGES && st.sector == 1 && st.slot == 3u + SETTINGS_PAGES);
	boot();
	settings_read(&s);
	CHECK(s.squelch == 3 && s.vfo2_rx_hz == 440000000u);

	// Page 1 in sector 0, then an older firmware's page 0 saves round the ring to the end of sector 7: the next
	// save would erase sector 0, which holds the set's page 1, so it skips to sector 1
	settings_defaults(&pl);
	pl.vfo2_rx_hz = 445000000u;
	sim_flash_create(FLASH_SIZE, &map);
	put_record(&map, 0, 0, 1, SETTINGS_LAYOUT | (1u << SETTINGS_PAGE_SHIFT), SETTINGS_PAGE_BYTES,
		   (const uint8_t *)&pl + SETTINGS_PAGE_BYTES, true, true);
	for (uint32_t i = 1; i < 8u * 16u; i++) {
		pl.squelch = (uint8_t)(i % 10u);
		put_record(&map, i / 16u, i % 16u, 1u + i, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	}
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_UPGRADED && s.vfo2_rx_hz == 445000000u && s.squelch == 7);
	settings_begin()->squelch = 4;
	settings_end(4);
	CHECK(settings_flush());
	settings_get_stats(&st);
	CHECK(st.sector == 1 && st.slot == SETTINGS_PAGES - 1u && st.failures == 0);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && s.squelch == 4 && s.vfo2_rx_hz == 445000000u);
	CHECK(sim_flash_violations() == 0);
}

// The payload is settings_t as in RAM, and layout 1 is frozen: fields are only appended (settings-store.md 3). A
// field that moved would make every stored record load into the wrong fields
static void test_settings_layout(void)
{
	static const struct { size_t got, want; } offs[] = {
		{ offsetof(settings_t, vfo), 0 },
		{ offsetof(settings_t, squelch), 1 },
		{ offsetof(settings_t, zone_index), 2 },
		{ offsetof(settings_t, channel), 4 },
		{ offsetof(settings_t, zone_pos), 6 },
		{ offsetof(settings_t, vfo_rx_hz), 8 },
		{ offsetof(settings_t, vfo_tx_hz), 12 },
		{ offsetof(settings_t, vfo_step_hz), 16 },
		{ offsetof(settings_t, vfo_mode), 20 },
		{ offsetof(settings_t, net_flags), 27 },
		{ offsetof(settings_t, vfo_rx_tone), 28 },
		{ offsetof(settings_t, brightness), 32 },
		{ offsetof(settings_t, usb_mode), 37 },
		{ offsetof(settings_t, accent), 38 },
		{ offsetof(settings_t, vfo_talk_lo), 39 },
		{ offsetof(settings_t, unused_dmr_id), 40 },
		{ offsetof(settings_t, radio_name), 44 },
		{ offsetof(settings_t, privacy_key), 60 },
		{ offsetof(settings_t, privacy_type), 76 },
		{ offsetof(settings_t, privacy_active), 80 },
		{ offsetof(settings_t, snmp_rf_manager), 81 },
		{ offsetof(settings_t, rs_tot_s), 84 },
		{ offsetof(settings_t, rs_stored), 101 },
		{ offsetof(settings_t, rs_backlight_off_s), 108 },
		{ offsetof(settings_t, aprsis_range_km), 110 },
		{ offsetof(settings_t, ds_ars_server), 112 },
		{ offsetof(settings_t, snmp_flags), 119 },
		{ offsetof(settings_t, rs_reply_s), 120 },
		{ offsetof(settings_t, pos_send_s), 130 },
		{ offsetof(settings_t, em_dst), 132 },
		{ offsetof(settings_t, em_stored), 140 },
		{ offsetof(settings_t, cw_wpm), 141 },
		{ offsetof(settings_t, cw_tone_hz), 142 },
		{ offsetof(settings_t, roam_rssi_dbm), 144 },
		{ offsetof(settings_t, roam_check_s), 148 },
		{ offsetof(settings_t, roam_zones), 150 },
		{ offsetof(settings_t, theme), 160 },
		{ offsetof(settings_t, auto_off_min), 164 },
		{ offsetof(settings_t, aprsis_port), 166 },
		{ offsetof(settings_t, roam_beacon_s), 168 },
		{ offsetof(settings_t, rpt_beacon), 172 },
		{ offsetof(settings_t, aprs_power), 173 },
		{ offsetof(settings_t, aprs_cp_path), 174 },
		{ offsetof(settings_t, volume), 175 },
		{ offsetof(settings_t, aprs_flags), 176 },
		{ offsetof(settings_t, aprs_freq_hz), 180 },
		{ offsetof(settings_t, aprs_lat), 184 },
		{ offsetof(settings_t, aprs_alt_m), 196 },
		{ offsetof(settings_t, aprs_symbol), 202 },
		{ offsetof(settings_t, aprs_stored), 209 },
		{ offsetof(settings_t, snmp_rf_gap_s), 210 },
		{ offsetof(settings_t, ds_ip_rule), 212 },
		{ offsetof(settings_t, aprsis_ip), 220 },
		{ offsetof(settings_t, net_link_ip), 224 },
		{ offsetof(settings_t, snmp_read_hash), 228 },
		{ offsetof(settings_t, snmp_write_hash), 232 },
		{ offsetof(settings_t, dual_b), 236 },		// page 1
		{ offsetof(settings_t, dual_state), 238 },
		{ offsetof(settings_t, vfo_index), 239 },
		{ offsetof(settings_t, vfo2_rx_hz), 240 },
		{ offsetof(settings_t, vfo2_talk), 248 },
		{ offsetof(settings_t, vfo2_rx_tone), 252 },
		{ offsetof(settings_t, vfo2_mode), 256 },
		{ offsetof(settings_t, vfo2_tx_tone_type), 262 },
		{ offsetof(settings_t, ds_ip_gateway), 268 },
		{ offsetof(settings_t, zone_jrn_index), 272 },
		{ offsetof(settings_t, zone_jrn_count), 274 },
		{ offsetof(settings_t, zone_jrn_kind), 276 },
		{ offsetof(settings_t, t3_stun), 396 },
		{ offsetof(settings_t, t3_kill), 397 },
		{ offsetof(settings_t, satellite_index), 398 },
		{ offsetof(settings_t, aprs_cp_freq), 399 },
		{ offsetof(settings_t, sig_dmr), 400 },
		{ offsetof(settings_t, sig_fm), 403 },
		{ offsetof(settings_t, reserved11), 406 },
		{ offsetof(settings_t, aes_mi_res), 408 },	// DMR AES (dmr-voice.md 5.1), appended
		{ offsetof(settings_t, zz_flags), 412 },	// the emergency wipe (zeroize.md 5), appended
		{ offsetof(settings_t, zz_why), 413 },
		{ offsetof(settings_t, zz_reserved), 414 },
		{ offsetof(settings_t, zz_salt), 416 },
		{ offsetof(settings_t, zz_hash), 420 },
		{ offsetof(settings_t, otar), 436 },	// OTAR keysets (otar.md 17), appended
		{ offsetof(settings_t, otar_loc_off), 466 },	// Share location (otar.md 7.7), from the reserved octets
		{ offsetof(settings_t, otar_cut), 467 },	// a withdrawn keyset (otar.md 7.9), from the reserved octets
		{ offsetof(settings_t, otar_cut_kid), 469 },
		{ offsetof(settings_t, otar_erase), 470 },	// a withdrawn key still to erase (otar.md 7.9)
		{ offsetof(settings_t, otar_net), 472 },	// OTAR net membership, page 2's first field
		{ offsetof(settings_t, otar_msgnum), 508 },	// OTAR message numbers
		{ offsetof(settings_t, otar_seen), 512 },
		{ offsetof(settings_t, otar_seen_nc), 516 },
		{ offsetof(settings_t, otar_seen_id), 528 },	// whose counter each is (otar.md 7.6), appended
		{ offsetof(settings_t, entropy_seed), 544 },	// the randomness pool's seed (key-fill.md 6.1), appended
		{ offsetof(settings_t, otar_chan), 576 },	// the OTAR net's channel (otar.md 7.8), appended
		{ offsetof(settings_t, otar_sil), 604 },	// OTAR remote silence (otar.md 7.11), appended
		{ offsetof(settings_t, kp_flags), 608 },	// the key PIN (key-pin.md 5), appended
		{ offsetof(settings_t, kp_wipe), 609 },	// was kp_reserved[0]
		{ offsetof(settings_t, kp_reserved), 610 },
		{ offsetof(settings_t, kp_salt), 612 },
		{ offsetof(settings_t, kp_hash), 616 },
	};
	CHECK(sizeof(settings_t) == 632);
	for (unsigned i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
		if (offs[i].got != offs[i].want) {
			printf("FAIL settings_t field %u at %zu, layout 1 has it at %zu\n", i, offs[i].got, offs[i].want);
			failures++;
		}
	}
	// A full 236-byte record as another build of the same layout writes it, byte by byte
	uint8_t pl[236];
	memset(pl, 0, sizeof(pl));
	pl[1] = 4;					// squelch
	pl[8] = 0xA0; pl[9] = 0x69; pl[10] = 0xBB; pl[11] = 0x08;	// vfo_rx_hz 146500000
	memcpy(&pl[44], "W1AW", 4);			// radio_name
	pl[232] = 0x78; pl[233] = 0x56; pl[234] = 0x34; pl[235] = 0x12;	// snmp_write_hash, the last field
	sim_flash_create(FLASH_SIZE, &map);
	put_record(&map, 1, 0, 9, SETTINGS_LAYOUT, sizeof(pl), pl, true, true);
	boot();
	settings_t s;
	settings_stats_t st;
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_UPGRADED && st.seq == 9 && st.sector == 1 && st.slot == 0);	// no page 1: defaults
	CHECK(s.vfo2_cc == 1 && s.dual_b == 0);
	CHECK(s.squelch == 4 && s.vfo_rx_hz == 146500000u && strcmp(s.radio_name, "W1AW") == 0 &&
	      s.snmp_write_hash == 0x12345678u);

	// The DMR VFO's talk target shares bytes with the mode, bandwidth, color code, slot and the old reserved1 (settings-store.md 3):
	// an old record reads as no target, and each setter leaves the others' bits alone
	CHECK(settings_vfo_cc(&s) == 0 && settings_vfo_ts(&s) == 1 && settings_vfo_talk_id(&s) == 0 &&
	      !settings_vfo_talk_private(&s));
	settings_defaults(&s);
	CHECK(settings_vfo_cc(&s) == 1 && settings_vfo_ts(&s) == 1 && settings_vfo_talk_id(&s) == 0);
	settings_set_vfo_cc_ts(&s, 7, 2);
	CHECK(settings_vfo_cc(&s) == 7 && settings_vfo_ts(&s) == 2 && settings_vfo_talk_id(&s) == 0);
	settings_set_vfo_talk(&s, 0xABCDEFu, true);
	CHECK(settings_vfo_cc(&s) == 7 && settings_vfo_ts(&s) == 2 && settings_vfo_talk_id(&s) == 0xABCDEFu &&
	      settings_vfo_talk_private(&s));
	settings_set_vfo_cc_ts(&s, 15, 1);
	CHECK(settings_vfo_cc(&s) == 15 && settings_vfo_ts(&s) == 1 && settings_vfo_talk_id(&s) == 0xABCDEFu &&
	      settings_vfo_talk_private(&s));
	settings_set_vfo_mode_bw(&s, 1, 1);
	CHECK(settings_vfo_mode(&s) == 1 && settings_vfo_bw(&s) == 1 && settings_vfo_talk_id(&s) == 0xABCDEFu);
	settings_set_vfo_talk(&s, 9996543, false);
	CHECK(settings_vfo_cc(&s) == 15 && settings_vfo_ts(&s) == 1 && settings_vfo_talk_id(&s) == 9996543 &&
	      !settings_vfo_talk_private(&s) && s.vfo_talk_lo == (9996543 & 0xFF) && settings_vfo_mode(&s) == 1 &&
	      settings_vfo_bw(&s) == 1);
}

// Records that must not load: a bad CRC, no commit word, a length past the slot, a newer layout; the older valid
// record is in force, and the sequence numbers compare modulo 2^32
static void test_settings_bad_records(void)
{
	settings_t pl, s;
	settings_stats_t st;

	settings_defaults(&pl);
	for (int variant = 0; variant < 4; variant++) {
		sim_flash_create(FLASH_SIZE, &map);
		pl.squelch = 2;
		put_record(&map, 2, 0, 40, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
		pl.squelch = 8;
		if (variant == 0) {
			put_record(&map, 2, 1, 41, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, false);	// CRC
		} else if (variant == 1) {
			put_record(&map, 2, 1, 41, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, false, true);	// no commit
		} else if (variant == 2) {
			put_record(&map, 2, 1, 41, SETTINGS_LAYOUT, 237, &pl, true, true);		// too long
			// (no room for its CRC in the slot: whatever is there can't make it valid)
			memset(&sim_flash_data[map.settings_addr + 2 * STORAGE_SECTOR + 256 + 12], 0, 236);
		} else {
			put_record(&map, 2, 1, 41, SETTINGS_LAYOUT + 1, SETTINGS_PAGE_BYTES, &pl, true, true);	// newer layout
		}
		boot();
		settings_read(&s);
		settings_get_stats(&st);
		if (variant < 3) {
			CHECK(st.load == SETTINGS_UPGRADED && st.seq == 40 && s.squelch == 2 && st.skipped == 1);
		} else {
			// The newest record is a layout this firmware doesn't know: the defaults, and the next save
			// follows it (a newer firmware's records stay until the ring comes round)
			CHECK(st.load == SETTINGS_DEFAULTS && st.seq == 41 && s.squelch == SETTINGS_UNSET8);
			settings_begin()->squelch = 3;
			settings_end(1);
			CHECK(settings_flush());
			settings_get_stats(&st);
			CHECK(st.seq == 41u + SETTINGS_PAGES && st.sector == 2 && st.slot == 1u + SETTINGS_PAGES);
		}
		CHECK(sim_flash_violations() == 0);
	}

	// Sequence wraparound: 0xFFFFFFFF then 0 then 1; the newest is 1, the next save 2
	sim_flash_create(FLASH_SIZE, &map);
	pl.squelch = 5;
	put_record(&map, 4, 15, 0xFFFFFFFFu, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	pl.squelch = 6;
	put_record(&map, 5, 0, 0, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	pl.squelch = 7;
	put_record(&map, 5, 1, 1, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, true, true);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.seq == 1 && s.squelch == 7 && st.sector == 5 && st.slot == 1);
	settings_begin()->squelch = 1;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.seq == 1u + SETTINGS_PAGES && s.squelch == 1);

	// A ring with no free slot and nothing valid (every slot torn): the save erases a sector and works
	sim_flash_create(FLASH_SIZE, &map);
	for (unsigned sec = 0; sec < map.settings_size / STORAGE_SECTOR; sec++) {
		for (unsigned sl = 0; sl < 16; sl++) {
			put_record(&map, sec, sl, sec * 16u + sl, SETTINGS_LAYOUT, SETTINGS_PAGE_BYTES, &pl, false, true);
		}
	}
	boot();
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_DEFAULTS && st.skipped == 8 * 16);
	settings_begin()->squelch = 9;
	settings_end(1);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	CHECK(s.squelch == 9);
	CHECK(sim_flash_violations() == 0);
}

// A worn sector that no longer programs (its slots fail to read back): saves skip its slots, but never by erasing
// the sector that holds the newest valid record, which would leave nothing valid in the ring until the next write
// worked (a power cut there: the settings gone)
static const hal_flash_map_t map_two = {
	.settings_addr = 0x11000u, .settings_size = 0x2000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

static void test_settings_worn_sector(void)
{
	settings_t s;
	settings_stats_t st;

	sim_flash_create(FLASH_SIZE, &map_two);
	boot();
	// Sector 0 full, or full but one slot: the ownership mark and as many saves of SETTINGS_PAGES pages as fit
	const uint32_t fit = 15u / SETTINGS_PAGES;
	for (uint32_t i = 1; i <= fit; i++) {
		settings_begin()->vfo_rx_hz = 440000000u + i;
		settings_end(i);
		CHECK(settings_flush());
	}
	settings_get_stats(&st);
	CHECK(st.sector == 0 && st.slot == fit * SETTINGS_PAGES);
	sim_flash_bad_range(map_two.settings_addr + STORAGE_SECTOR, STORAGE_SECTOR);
	// Saves fail while sector 1 doesn't program; each one walks past 4 of its slots (the first erases sector 1).
	// From the second on, a power cut is armed at the first flash operation of the save: the one that would
	// erase sector 0 is cut. After that boot the last saved value must be there
	bool cut_seen = false;
	for (uint32_t i = 0; i < 8 && !cut_seen; i++) {
		settings_begin()->vfo_rx_hz = 145000000u + i;
		settings_end(100 + i);
		sim_flash_cut_after(i == 0 ? 0 : 1);
		CHECK(!settings_flush());
		cut_seen = sim_flash_is_cut();
		sim_flash_cut_after(0);
	}
	boot();
	settings_read(&s);
	if (s.vfo_rx_hz != 440000000u + fit) {
		printf("FAIL worn sector: failed saves and a cut lose the settings (vfo_rx_hz %u, cut %d)\n", s.vfo_rx_hz,
		       cut_seen);
		failures++;
	}
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED);
	// The sector works again: saves go on
	sim_flash_bad_range(0, 0);
	settings_begin()->vfo_rx_hz = 150000000u;
	settings_end(1000);
	CHECK(settings_flush());
	boot();
	settings_read(&s);
	CHECK(s.vfo_rx_hz == 150000000u);
	CHECK(sim_flash_violations() == 0);
}


// A record that crosses a sector end (an open-firmware channel, zone or contact record can): a power cut at every unit
// of storage_write, and again inside the replay at the next boot, leaves the whole record old or new, never half of
// each; nothing else in the flash changes (the calibration copy included)
static void test_write_across_sectors(void)
{
	uint8_t old[200], neu[200], back[200];
	const uint32_t at = 0x5FA0u;		// 0x60 bytes before the sector end, 0x68 after
	uint8_t cal[0x200];

	for (unsigned i = 0; i < sizeof(old); i++) {
		old[i] = (uint8_t)(0xA0 ^ i);
		neu[i] = (uint8_t)(0x31 + 3u * i);
	}
	for (unsigned i = 0; i < sizeof(cal); i++) {
		cal[i] = (uint8_t)(i * 5u + 2u);
	}
	sim_flash_create(FLASH_SIZE, &map);
	memcpy(&sim_flash_data[map.calibration_addr], cal, sizeof(cal));
	boot();
	CHECK(storage_write(at, old, sizeof(old)));
	uint8_t *snap = malloc(FLASH_SIZE);
	memcpy(snap, sim_flash_data, FLASH_SIZE);
	uint32_t u0 = sim_flash_units();
	CHECK(storage_write(at, neu, sizeof(neu)));
	uint32_t total = sim_flash_units() - u0;
	CHECK(memcmp(&sim_flash_data[at], neu, sizeof(neu)) == 0);
	CHECK(storage_write(at, neu, sizeof(neu)));		// the same again: skipped, nothing programmed
	CHECK(sim_flash_units() - u0 == total);

	int o = 0, n = 0, bad = 0;
	for (uint32_t cut = 1; cut <= total + 1; cut += (cut < 300 || total - cut < 300) ? 1 : 37) {
		memcpy(sim_flash_data, snap, FLASH_SIZE);
		sim_flash_power_on();
		CHECK(storage_init());
		sim_flash_cut_after(cut);
		storage_write(at, neu, sizeof(neu));
		bool was_cut = sim_flash_is_cut();
		// The boot's replay cut too, at a point that moves with the first cut
		sim_flash_power_on();
		sim_flash_cut_after(was_cut ? 1u + cut % 4111u : 0);
		storage_init();
		sim_flash_power_on();
		CHECK(storage_init());
		memcpy(back, &sim_flash_data[at], sizeof(back));
		if (memcmp(back, neu, sizeof(back)) == 0) {
			n++;
		} else if (memcmp(back, old, sizeof(back)) == 0) {
			o++;
		} else {
			bad++;
			if (bad < 4) {
				printf("FAIL write across sectors: cut after %u of %u units leaves a mixed record\n", cut, total);
			}
		}
		// Outside the two sectors, the journal and the settings ring (the ownership mark), nothing changed
		CHECK(memcmp(&sim_flash_data[map.calibration_addr], cal, sizeof(cal)) == 0);
		CHECK(memcmp(sim_flash_data + 0x7000u, snap + 0x7000u, map.settings_addr - 0x7000u) == 0);
		CHECK(memcmp(sim_flash_data, snap, 0x5000u) == 0);
		// The journal is idle again
		CHECK(storage_write(at, old, sizeof(old)) && memcmp(&sim_flash_data[at], old, sizeof(old)) == 0);
	}
	failures += bad;
	CHECK(o > 0 && n > 0);
	printf("write across sectors: %d cut points, old %d new %d (write = %u units)\n", o + n + bad, o, n, total);

	// Longer than the journal takes in one transaction: sector by sector (the CPS-sized path)
	uint8_t *big = malloc(3 * STORAGE_SECTOR);
	memset(big, 0x3C, 3 * STORAGE_SECTOR);
	CHECK(storage_write(0x20800u, big, 3 * STORAGE_SECTOR));
	CHECK(sim_flash_data[0x207FF] == 0xFF && sim_flash_data[0x20800] == 0x3C && sim_flash_data[0x237FF] == 0x3C &&
	      sim_flash_data[0x23800] == 0xFF);
	// Edges: nothing to write, past the end, wrapping round
	CHECK(storage_write(0x3000u, big, 0));
	CHECK(!storage_write(FLASH_SIZE - 4u, big, 8) && !storage_write(0xFFFFFFF0u, big, 0x20));
	free(big);

	// A patch transaction pending in J0 at boot is ours (the foreign guard), even with the settings ring blank
	storage_stats_t ss;
	storage_get_stats(&ss);
	uint32_t replays = ss.replays;
	memcpy(sim_flash_data, snap, FLASH_SIZE);
	sim_flash_power_on();
	storage_init();
	sim_flash_cut_after(STORAGE_SECTOR + 300u);	// J0 programmed, the first sector staged, not yet rewritten
	storage_write(at, neu, sizeof(neu));
	sim_flash_power_on();
	memset(&sim_flash_data[map.settings_addr], 0xFF, map.settings_size);
	CHECK(storage_init() && storage_region() == STORAGE_REGION_OURS);
	CHECK(memcmp(&sim_flash_data[at], neu, sizeof(neu)) == 0);
	storage_get_stats(&ss);
	CHECK(ss.replays == replays + 1);
	free(snap);
	CHECK(sim_flash_violations() == 0);
}

// --- whose record it is: the owner tag (settings-store.md 2.2) ---

// A whole set of `size` bytes written straight into the flash from sector/slot on, the last page first as a save
// writes it; field: the layout field's bits 0-11 (SETTINGS_LAYOUT alone: no owner tag)
static void put_set(unsigned sector, unsigned slot, uint32_t seq, uint16_t field, const void *s, size_t size)
{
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
	CHECK(st.saves == 1 && st.seq == 9u + 2u * SETTINGS_PAGES && st.slot == 2u * SETTINGS_PAGES - 1u);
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
	put_set(0, 2u * SETTINGS_PAGES, 100, SETTINGS_LAYOUT, &other, 528);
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
	CHECK(st.seq == 102u + SETTINGS_PAGES && st.sector == 0 && st.slot == 4u * SETTINGS_PAGES - 1u);
	CHECK(memcmp(snap + map.settings_addr, sim_flash_data + map.settings_addr, 3u * SETTINGS_PAGES * 256u) == 0);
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
	put_set(0, 2u * SETTINGS_PAGES, 100, SETTINGS_LAYOUT, &other, 528);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && st.stale && st.seq == 9u + SETTINGS_PAGES && s.squelch == 4);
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
	put_set(0, SETTINGS_PAGES, 100, SETTINGS_LAYOUT, &other, 528);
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
	CHECK(!secret_found() && ring_records(m) == SETTINGS_PAGES);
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
		CHECK(!secret_found() && ring_records(m) == SETTINGS_PAGES);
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
	CHECK(ring_records(&map_staging) == SETTINGS_PAGES);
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

// settings_read_field: one field of the settings in force, whatever its width, as the struct holds it
static void test_read_field(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	settings_t d, s;
	settings_read(&d);
	CHECK(SETTINGS_FIELD(brightness) == d.brightness && SETTINGS_FIELD(vfo_step_hz) == d.vfo_step_hz);
	settings_t *w = settings_begin();
	w->brightness = 0xA5;
	w->auto_lock_s = 0xBEEF;
	w->vfo_step_hz = 0xDEADBEEFu;
	w->ref_trim_ppb = -1234;
	w->lang[0] = 'i';
	w->lang[1] = 't';
	w->privacy_key[0] = 0x80000001u;
	w->privacy_type[0] = 3;
	settings_end(1);
	settings_read(&s);
	CHECK(SETTINGS_FIELD(brightness) == 0xA5 && SETTINGS_FIELD(auto_lock_s) == 0xBEEF &&
	      SETTINGS_FIELD(vfo_step_hz) == 0xDEADBEEFu);
	CHECK(SETTINGS_FIELD(ref_trim_ppb) == -1234 && SETTINGS_FIELD(ref_trim_ppb) == s.ref_trim_ppb);	// the sign comes back
	CHECK(SETTINGS_FIELD(lang[0]) == 'i' && SETTINGS_FIELD(lang[1]) == 't');
	CHECK(SETTINGS_FIELD(privacy_key[0]) == 0x80000001u && SETTINGS_FIELD(privacy_type[0]) == 3);
	CHECK(SETTINGS_FIELD(zone_index) == s.zone_index && SETTINGS_FIELD(net_flags) == s.net_flags);
	// the last byte of the struct, and ranges that aren't a field
	CHECK(settings_read_field(sizeof(settings_t) - 1, 1) == ((const uint8_t *)&s)[sizeof(settings_t) - 1]);
	CHECK(settings_read_field(sizeof(settings_t), 1) == 0 && settings_read_field(sizeof(settings_t) - 1, 2) == 0);
	CHECK(settings_read_field((size_t)-1, 4) == 0 && settings_read_field(0, 3) == 0 && settings_read_field(0, 8) == 0);
	// the value readers the fields feed give what the struct's do
	CHECK(settings_theme_of(s.theme) == settings_theme(&s) && settings_updown_home_of(s.updown_home) == settings_updown_home(&s));
	CHECK(settings_crash_contact_of(s.theme, s.updown_home) == settings_crash_contact(&s) &&
	      settings_crash_mode_of(s.accent) == settings_crash_mode(&s) &&
	      settings_zs_accept_of(s.zs_offers) == settings_zs_accept(&s));
}

// A section's change is noticed by a sum of the live settings, not against a copy of them (settings.c live_sum):
// a change of any one byte restarts the wait, one that changes nothing doesn't, and settings_end_soon asks what is
// unsaved, so it never depends on the sum. settings_peek reads the settings in force in place
static void test_sections(void)
{
	settings_stats_t st;
	uint32_t t = 100000u;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_poll(t);			// the first save, if the start-up left one to do
	for (size_t i = 0; i < sizeof(settings_t); i++, t += 3u * SETTINGS_SAVE_DELAY_MS) {
		settings_get_stats(&st);
		uint32_t saves = st.saves;
		settings_t *w = settings_begin();
		((uint8_t *)w)[i] ^= 0x5Au;
		settings_end(t);
		w = settings_begin();		// nothing changed: the wait runs from t still
		settings_end(t + 1u);
		settings_poll(t + SETTINGS_SAVE_DELAY_MS - 1u);
		settings_get_stats(&st);
		if (st.saves != saves || !st.dirty) {
			CHECK(false);		// byte i's change didn't restart the wait
			break;
		}
		settings_poll(t + SETTINGS_SAVE_DELAY_MS);
		settings_get_stats(&st);
		if (st.saves != saves + 1u || st.dirty) {
			CHECK(false);
			break;
		}
	}

	// In place: what settings_read copies, and a change shows at once
	settings_t s;
	settings_read(&s);
	const settings_t *p = settings_peek();
	CHECK(memcmp(p, &s, sizeof(s)) == 0);
	settings_peek_end();
	settings_t *w = settings_begin();
	w->squelch = (uint8_t)(s.squelch + 1u);
	settings_end(t);
	p = settings_peek();
	CHECK(p->squelch == (uint8_t)(s.squelch + 1u));
	settings_peek_end();

	// settings_end_soon: the squelch change above is resting; a section that changes nothing itself still has it
	// saved at the next poll
	settings_get_stats(&st);
	uint32_t saves = st.saves;
	CHECK(st.dirty);
	settings_begin();
	settings_end_soon(t + 1u);
	settings_poll(t + 2u);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 1u && !st.dirty);
	// ... its own change too, and with nothing unsaved it saves nothing
	w = settings_begin();
	w->squelch = s.squelch;
	settings_end_soon(t + 3u);
	settings_poll(t + 4u);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 2u && !st.dirty);
	settings_begin();
	settings_end_soon(t + 5u);
	settings_poll(t + 6u);
	settings_poll(t + 6u + SETTINGS_SAVE_DELAY_MS);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 2u);
	CHECK(sim_flash_violations() == 0);
}

int main(void)
{
	test_journal_basic();
	test_journal_cuts();
	test_settings_basic();
	test_settings_wear();
	test_settings_cuts();
	test_settings_versions();
	test_foreign();
	test_hold_claim();
	test_native_and_jobs();
	test_settings_layout();
	test_crash_bits();
	test_read_field();
	test_sections();
	test_sound_flags();
	test_map_end();
	test_map_for();
	test_settings_pages();
	test_settings_gateway_upgrade();
	test_settings_power_levels();
	test_settings_bad_records();
	test_settings_worn_sector();
	test_write_across_sectors();
	test_settings_owner();
	test_settings_lost();
	test_settings_stale();
#if CONFIG_ZEROIZE
	test_scrub_cuts();
	test_scrub_ring();
#endif
	test_save_once();
	test_poll_backoff();
	test_utc_clock();
	sim_flash_free();
	printf("# %s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
