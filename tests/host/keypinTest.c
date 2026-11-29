// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN (core/keypin, docs/spec/key-pin.md) on a simulated NOR flash with the real storage and settings store:
// the hash and its construction, set / check / clear, 4 to 8 digits only, the back-off's times, the wrong count kept
// over a restart, a factory reset clearing it, and the PIN never stored as typed
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "keypin/keypin.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "support/sha256.h"
#include "hal_time.h"
#include "board.h"
#include "sim/sim_flash.h"

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}
void storage_quick_lock(void) {}
void storage_quick_unlock(void) {}

static uint32_t now_ms = 1000;
uint32_t hal_millis(void) { return now_ms; }
void hal_delay_ms(uint32_t ms) { now_ms += ms; }

#define FLASH_SIZE	0x400000u
static const hal_flash_map_t map = {
	.settings_addr = 0x011000u, .settings_size = 0x008000u, .journal_addr = 0x019000u,
	.openfw_eeprom = 0, .openfw_flash = 0x020000u, .openfw_end = 0x300000u,
	.calibration_addr = 0x010000u, .calibration_size = 0x200u,
	.native_addr = 0x300000u, .native_size = 0x040000u, .staging_addr = 0x340000u, .staging_size = 0x040000u,
};

static uint32_t uid[3] = { 0x11223344u, 0x55667788u, 0x99AABBCCu };
static bool chip(hal_chip_t *c)
{
	memset(c, 0, sizeof(*c));
	memcpy(c->uid, uid, sizeof(uid));
	return true;
}
static const hal_system_t sys = { .chip = chip };
static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };
const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash,
			.system = &sys };

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	settings_init();
	now_ms = 1000;
}

static bool in_flash(const void *pat, size_t n)
{
	for (uint32_t a = 0; a + n <= FLASH_SIZE; a++) {
		if (sim_flash_data[a] == ((const uint8_t *)pat)[0] && memcmp(&sim_flash_data[a], pat, n) == 0)
			return true;
	}
	return false;
}

// The spec's construction, built here on its own: SHA-256("RFKP1" | UID (12 octets, little endian words) | salt
// (little endian) | length | PIN), its first 16 octets
static void spec_hash(uint32_t salt, const char *pin, uint8_t len, uint8_t out[16])
{
	uint8_t m[5 + 12 + 4 + 1 + 8];
	size_t n = 0;
	memcpy(m, "RFKP1", 5);
	n = 5;
	for (unsigned i = 0; i < 12; i++)
		m[n++] = (uint8_t)(uid[i / 4] >> (8 * (i % 4)));
	for (unsigned i = 0; i < 4; i++)
		m[n++] = (uint8_t)(salt >> (8 * i));
	m[n++] = len;
	memcpy(&m[n], pin, len);
	n += len;
	uint8_t d[SHA256_LEN];
	sha256_t h;
	sha256_init(&h);
	sha256_update(&h, m, n);
	sha256_final(&h, d);
	memcpy(out, d, 16);
}

static void test_hash(void)
{
	uint8_t a[16], b[16];
	keypin_hash(0x12345678u, "1234", 4, a);
	spec_hash(0x12345678u, "1234", 4, b);
	CHECK(memcmp(a, b, 16) == 0);
	keypin_hash(0x12345679u, "1234", 4, b);
	CHECK(memcmp(a, b, 16) != 0);			// the salt counts
	keypin_hash(0x12345678u, "12340", 5, b);
	CHECK(memcmp(a, b, 16) != 0);			// so does the length
	uid[0] ^= 1u;
	keypin_hash(0x12345678u, "1234", 4, b);
	uid[0] ^= 1u;
	CHECK(memcmp(a, b, 16) != 0);			// and the radio's UID
}

static void test_set_check_clear(void)
{
	fresh();
	CHECK(!keypin_is_set());
	CHECK(keypin_try("1234", 4, now_ms) == KEYPIN_NOT_SET);
	CHECK(!keypin_set("123", 3));			// 4 to 8 digits only
	CHECK(!keypin_set("123456789", 9));
	CHECK(!keypin_set("12a4", 4));
	CHECK(!keypin_is_set());
	CHECK(keypin_set("73914", 5));
	CHECK(keypin_is_set() && keypin_wrong() == 0);
	CHECK(keypin_try("73914", 5, now_ms) == KEYPIN_RIGHT);
	CHECK(keypin_try("7391", 4, now_ms) == KEYPIN_WRONG);	// a prefix is wrong
	CHECK(keypin_try("739140", 6, now_ms) == KEYPIN_WRONG);
	CHECK(keypin_try("739", 3, now_ms) == KEYPIN_WRONG);	// too short: counted as a try too
	CHECK(keypin_wrong() == 3);
	settings_t s;
	settings_read(&s);
	CHECK((s.kp_flags & SETTINGS_KP_SET) && s.kp_salt != 0 && s.kp_reserved[0] == 0);
	uint8_t want[16];
	spec_hash(s.kp_salt, "73914", 5, want);
	CHECK(memcmp(s.kp_hash, want, 16) == 0);
	// The PIN is never stored as typed (the hash and salt are): not in any record in the flash
	CHECK(settings_flush());
	CHECK(!in_flash("73914", 5));
	// A new salt each time it is set
	uint32_t salt1 = s.kp_salt;
	now_ms += 17;
	CHECK(keypin_set("73914", 5));
	settings_read(&s);
	CHECK(s.kp_salt != salt1 && keypin_wrong() == 0);	// and setting it starts the count again
	keypin_clear();
	settings_read(&s);
	CHECK(!keypin_is_set() && s.kp_flags == 0 && s.kp_salt == 0);
	for (unsigned i = 0; i < 16; i++)
		CHECK(s.kp_hash[i] == 0);
	CHECK(keypin_try("73914", 5, now_ms) == KEYPIN_NOT_SET);
}

static void test_delays(void)
{
	CHECK(keypin_delay_ms(0) == 0 && keypin_delay_ms(1) == 0 && keypin_delay_ms(2) == 0);
	CHECK(keypin_delay_ms(3) == 30000u);
	CHECK(keypin_delay_ms(4) == 60000u);
	CHECK(keypin_delay_ms(5) == 120000u);
	CHECK(keypin_delay_ms(6) == 240000u);
	CHECK(keypin_delay_ms(7) == 480000u);
	CHECK(keypin_delay_ms(8) == 900000u);		// 960 s capped at 15 min
	CHECK(keypin_delay_ms(15) == 900000u);
	CHECK(keypin_delay_ms(255) == 900000u);
	CHECK(keypin_wait_left(3, 1000, 1000) == 30000u);
	CHECK(keypin_wait_left(3, 1000, 31000) == 0);
	CHECK(keypin_wait_left(3, 1000, 30999) == 1);
	CHECK(keypin_wait_left(2, 1000, 1000) == 0);
	CHECK(keypin_wait_left(3, 0xFFFFF000u, 0x1000u) == 30000u - 0x2000u);	// over the uptime's wrap
}

static void test_backoff(void)
{
	fresh();
	CHECK(keypin_set("2580", 4));
	// Three wrong tries are free
	for (int i = 0; i < 3; i++) {
		CHECK(keypin_wait_ms(now_ms) == 0);
		CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
		now_ms += 100;
	}
	CHECK(keypin_wrong() == 3);
	CHECK(keypin_wait_ms(now_ms) == 30000u - 100u);
	// Meanwhile not even the right PIN is tried, and the count stays
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_WAIT);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WAIT);
	CHECK(keypin_wrong() == 3);
	now_ms += 30000u;
	CHECK(keypin_wait_ms(now_ms) == 0);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);	// the 4th: 60 s
	CHECK(keypin_wrong() == 4 && keypin_wait_ms(now_ms) == 60000u);
	now_ms += 60000u;
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);	// the 5th: 120 s
	CHECK(keypin_wait_ms(now_ms) == 120000u);
	// The count survives a restart, with no settings poll in between (test_stored_first)
	settings_init();
	CHECK(keypin_wrong() == 5 && keypin_is_set());
	// The right PIN after the wait opens and starts the count again
	now_ms += 120000u;
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	CHECK(keypin_wrong() == 0 && keypin_wait_ms(now_ms) == 0);
	// The count saturates at 15
	for (int i = 0; i < 20; i++) {
		now_ms += KEYPIN_WAIT_MAX_MS;
		(void)keypin_try("1111", 4, now_ms);
	}
	CHECK(keypin_wrong() == KEYPIN_WRONG_MAX && keypin_wait_ms(now_ms) == KEYPIN_WAIT_MAX_MS);
	CHECK(keypin_is_set());				// the bit 0 the count shares an octet with stays
}

// A restart: what the flash holds is all that is left
static void restart(void)
{
	CHECK(storage_init());
	settings_init();
	keypin_init();
}

// A try is counted in the flash before the PIN is compared (spec 4): a power cut at the moment the radio answers, with
// no settings poll since, finds it counted. A try that can't be stored isn't compared
static void test_stored_first(void)
{
	fresh();
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	restart();				// the power cut on "wrong": no poll, no flush
	CHECK(keypin_is_set() && keypin_wrong() == 1);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	restart();
	CHECK(keypin_wrong() == 2);
	// The right PIN: counted first too, the count starts again at the next poll
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	CHECK(keypin_wrong() == 0);
	settings_poll(now_ms);
	restart();
	CHECK(keypin_wrong() == 0);
	// A power cut between the right PIN and that poll leaves a try counted, never one too few
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	restart();
	CHECK(keypin_wrong() == 2);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	settings_poll(now_ms);
	// A settings area that takes no write: the try isn't stored, so the PIN isn't compared (the right one neither)
	// and nothing is counted
	sim_flash_bad_range(map.settings_addr, map.settings_size);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_UNSAVED);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_UNSAVED);
	CHECK(keypin_wrong() == 0 && keypin_wait_ms(now_ms) == 0);
	// ... and a new PIN that can't be saved isn't set: the old one stays, here and after a restart
	CHECK(!keypin_set("9999", 4));
	sim_flash_bad_range(0, 0);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	// A new PIN is in the flash when keypin_set returns: a restart at once, with no settings poll, holds it
	CHECK(keypin_set("4711", 4));
	restart();
	CHECK(keypin_is_set() && keypin_try("4711", 4, now_ms) == KEYPIN_RIGHT);
	// ... and so is turning it off
	keypin_clear();
	restart();
	CHECK(!keypin_is_set());
	CHECK(keypin_set("2580", 4));
	settings_poll(now_ms);
	// Wipe after N wrong PINs (spec 4.1): off by default; 5 or 10, nothing else. The Nth wrong PIN in a row says
	// wipe, with the count back at 0 and (where there is one) the mark of a keys-only wipe owed in the flash already:
	// a restart at that instant finds the mark. The right PIN before the Nth starts the count again
	CHECK(keypin_wipe_after() == 0 && !keypin_set_wipe_after(3) && !keypin_set_wipe_after(11));
	CHECK(keypin_set_wipe_after(5) && keypin_wipe_after() == 5);
	settings_poll(now_ms);
	for (int i = 0; i < 4; i++) {
		now_ms += 16u * 60u * 1000u;
		CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	}
	now_ms += 16u * 60u * 1000u;
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	settings_poll(now_ms);
	// Radio silence on meanwhile: its Off asks for the PIN (spec 6), so the wipe a forgotten PIN ends in ends it,
	// in the same save as the mark (radio-silence.md 4). A wrong PIN short of the Nth doesn't
	settings_t *rs = settings_begin();
	rs->rs_flags = SETTINGS_RS_SILENCE | SETTINGS_RS_KEY_BEEP;
	settings_end(now_ms);
	CHECK(settings_flush());
	for (int i = 0; i < 4; i++) {
		now_ms += 16u * 60u * 1000u;
		CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	}
	CHECK(SETTINGS_FIELD(rs_flags) == (SETTINGS_RS_SILENCE | SETTINGS_RS_KEY_BEEP));
	now_ms += 16u * 60u * 1000u;
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WIPE);
	restart();
#if CONFIG_ZEROIZE
	CHECK(SETTINGS_FIELD(rs_flags) == SETTINGS_RS_KEY_BEEP);	// silence off in the flash, the other bits kept
#endif
	// The count stays at N until the wipe has run (zeroize_run starts it again, zeroizeTest): a power cut before the
	// wipe buys no fresh tries, and a further wrong try says wipe again
	CHECK(keypin_wrong() == 5 && keypin_is_set() && keypin_wipe_after() == 5);
#if CONFIG_ZEROIZE
	// In every build with the wipe, OTAR or not (keypinTestNoOtar): zeroize_boot wipes at that start
	CHECK(SETTINGS_FIELD(otar_wipe_pend) == 1u);
	// ... and why, said at the start after it (zeroize.md 4.7)
	CHECK(SETTINGS_FIELD(zz_why) == SETTINGS_WHY_PIN);
#endif
	now_ms += 16u * 60u * 1000u;
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WIPE && keypin_wrong() == 6);
#if CONFIG_ZEROIZE
	// A mark that counts its failed runs (bits 4-7, zeroize.md 4.6): a whole wipe owed stays one, with its count; the
	// clean-up alone, or a keys-only wipe whose runs failed, becomes a keys-only wipe owed afresh
	static const uint8_t was[] = { 0x22, 0x13, 0x31 }, is[] = { 0x22, 1, 1 };
	for (unsigned i = 0; i < sizeof was; i++) {
		settings_begin()->otar_wipe_pend = was[i];
		settings_end(now_ms);
		now_ms += 16u * 60u * 1000u;
		CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WIPE && SETTINGS_FIELD(otar_wipe_pend) == is[i]);
	}
#endif
	settings_t *wd = settings_begin();	// the wipe done, as zeroize_run ends: the mark and the count go
	wd->otar_wipe_pend = 0;
	wd->kp_flags &= (uint8_t)~(0x0Fu << SETTINGS_KP_WRONG_SHIFT);
	settings_end(now_ms);
	CHECK(settings_flush());
	// A try is still stored before it is compared with the limit set (the stored word holds the limit too)
	now_ms += 16u * 60u * 1000u;
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG && keypin_wrong() == 1);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	// Turning the PIN off keeps the choice; it counts again once a PIN is set
	CHECK(keypin_set_wipe_after(0) && keypin_wipe_after() == 0);
	settings_poll(now_ms);
	// At the top of the count nothing is left to store: no write for a try
	for (int i = 0; i < 20; i++) {
		now_ms += KEYPIN_WAIT_MAX_MS;
		(void)keypin_try("1111", 4, now_ms);
	}
	settings_stats_t before, after;
	settings_get_stats(&before);
	now_ms += KEYPIN_WAIT_MAX_MS;
	CHECK(keypin_try("1111", 4, now_ms) == KEYPIN_WRONG);
	settings_get_stats(&after);
	CHECK(after.saves == before.saves && keypin_wrong() == KEYPIN_WRONG_MAX);
	// A wrong try costs one save, whatever else waits
	fresh();
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	settings_get_stats(&before);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	settings_get_stats(&after);
	CHECK(after.saves == before.saves + 1u);
}

// A radio with no settings area keeps the settings, and the PIN, in RAM: tries work as before, counted there
static void test_no_store(void)
{
	static hal_flash_map_t none;
	none = map;
	none.settings_size = 0;
	sim_flash_create(FLASH_SIZE, &none);
	(void)storage_init();
	CHECK(settings_init() == SETTINGS_RAM);
	keypin_init();
	CHECK(keypin_set("2580", 4));
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	CHECK(keypin_wrong() == 1);
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
	CHECK(keypin_wrong() == 0);
}

#if CONFIG_RADIO_DETOUR
// A detour's hold (settings_hold) saves nothing and its release puts the settings back: not the key PIN's fields. A
// wrong try during a hold is stored during it and still counted after it
static void test_hold(void)
{
	fresh();
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	CHECK(settings_hold());
	settings_t *st = settings_begin();
	st->brightness = 40;			// the hold's own change
	settings_end(now_ms);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);	// stored, so compared
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	settings_release(true);
	CHECK(keypin_wrong() == 2 && keypin_is_set());		// the release doesn't start the count again
	CHECK(SETTINGS_FIELD(brightness) == 100);		// and still drops the rest
	CHECK(settings_flush());
	// A power cut during the hold: the tries are in the flash, the hold's change isn't
	CHECK(settings_hold());
	st = settings_begin();
	st->brightness = 40;
	settings_end(now_ms);
	CHECK(keypin_try("0000", 4, now_ms) == KEYPIN_WRONG);
	settings_release(false);		// the test's restart: the hold is in RAM
	restart();
	CHECK(keypin_wrong() == 3 && SETTINGS_FIELD(brightness) == 100);
#if CONFIG_ZEROIZE
	// The Nth wrong PIN during a hold: the mark of the wipe owed is stored with the count, and the release keeps it
	CHECK(keypin_try("2580", 4, now_ms + KEYPIN_WAIT_MAX_MS) == KEYPIN_RIGHT);
	CHECK(keypin_set_wipe_after(5) && settings_flush());
	CHECK(settings_hold());
	for (int i = 0; i < 5; i++) {
		now_ms += 16u * 60u * 1000u;
		CHECK(keypin_try("0000", 4, now_ms) == (i < 4 ? KEYPIN_WRONG : KEYPIN_WIPE));
	}
	settings_release(true);
	CHECK(SETTINGS_FIELD(otar_wipe_pend) == 1u && keypin_wrong() == 5);
	restart();				// a power cut then: both are in the flash
	CHECK(SETTINGS_FIELD(otar_wipe_pend) == 1u && keypin_wrong() == 5);
	settings_t *wd = settings_begin();
	wd->otar_wipe_pend = 0;
	wd->kp_wipe = 0;
	wd->kp_flags &= (uint8_t)~(0x0Fu << SETTINGS_KP_WRONG_SHIFT);
	settings_end(now_ms);
	CHECK(settings_flush());
#endif
	// A PIN cleared during a hold stays cleared
	now_ms += KEYPIN_WAIT_MAX_MS;
	CHECK(settings_hold());
	keypin_clear();
	settings_release(true);
	CHECK(!keypin_is_set());
	CHECK(settings_flush());
	restart();
	CHECK(!keypin_is_set());
}
#endif

#if CONFIG_ZEROIZE
// Every settings record in the ring made another firmware's: its owner tag changed, its CRC right again. The ring
// still holds valid records, none of them ours: the load takes the defaults (settings-store.md 2.2)
static void ring_retag(void)
{
	for (uint32_t a = map.settings_addr; a < map.settings_addr + map.settings_size; a += STORAGE_SLOT_SIZE) {
		uint8_t *r = &sim_flash_data[a];
		uint16_t n = (uint16_t)(r[10] | (r[11] << 8));
		if (storage_slot_check(r) != STORAGE_SLOT_VALID || n == 0) {
			continue;	// free, or the ownership mark
		}
		uint16_t f = (uint16_t)(((r[8] | (r[9] << 8)) & 0xF00Fu) | (0x33u << SETTINGS_OWNER_SHIFT));
		r[8] = (uint8_t)f;
		r[9] = (uint8_t)(f >> 8);
		uint32_t crc = storage_crc32(0, r, STORAGE_SLOT_HDR + n);
		for (unsigned i = 0; i < 4; i++) {
			r[STORAGE_SLOT_HDR + n + i] = (uint8_t)(crc >> (8 * i));
		}
	}
}

// What app.c does at start-up after keypin_init: `keys`, whether the codeplug settings area holds a key
static settings_load_t restart_lost(bool keys)
{
	(void)storage_init();
	settings_load_t load = settings_init();
	keypin_init();
	if (keypin_lost_suspect()) {
		keypin_lost_check(keys);
	}
	return load;
}

// Settings lost with keys still stored (spec 5.1): the radio never comes up with its keys open and no PIN
static void test_lost(void)
{
	settings_stats_t s;

	// A new radio (a blank ring), keys loaded before anything was saved: nothing was lost, nothing locks
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(restart_lost(true) == SETTINGS_DEFAULTS);
	settings_get_stats(&s);
	CHECK(!s.lost && !keypin_lost_suspect() && !keypin_lost() && !keypin_guard());
	// A PIN set and stored; then the ring holds only records that aren't ours (another firmware ran and saved):
	// the defaults, no PIN. With keys still stored the radio is locked, and no PIN opens it or can be set
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	ring_retag();
	CHECK(restart_lost(true) == SETTINGS_DEFAULTS);
	settings_get_stats(&s);
	CHECK(s.lost && !keypin_is_set());
	CHECK(keypin_lost() && keypin_guard());
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_NOT_SET && keypin_guard());
	CHECK(!keypin_set("1111", 4) && !keypin_is_set() && keypin_guard());
	// A power cut before the first save: the load says the same again
	CHECK(restart_lost(true) == SETTINGS_DEFAULTS && keypin_lost() && keypin_guard());
	// The first save holds the mark: from then on the record loads, and the radio stays locked at every start
	settings_poll(now_ms);
	CHECK(restart_lost(true) == SETTINGS_LOADED);
	settings_get_stats(&s);
	CHECK(!s.lost && keypin_lost() && keypin_guard() && !keypin_is_set());
	keypin_clear();				// (not reachable from the UI then) doesn't clear it either
	CHECK(keypin_lost());
	(void)storage_init();
	settings_init();
	keypin_init();				// on its own, before the look for keys: locked
	CHECK(keypin_guard());
	// The keys wiped (zeroize_run clears the mark, zeroizeTest) or none left: open again, and a PIN can be set
	CHECK(restart_lost(false) == SETTINGS_LOADED);
	CHECK(!keypin_lost() && !keypin_guard());
	settings_poll(now_ms);
	CHECK(restart_lost(true) == SETTINGS_LOADED && !keypin_lost() && !keypin_guard());
	CHECK(keypin_set("2580", 4) && keypin_guard());
	// Lost with no key stored: nothing to guard, the radio is as new
	CHECK(settings_flush());
	ring_retag();
	CHECK(restart_lost(false) == SETTINGS_DEFAULTS);
	settings_get_stats(&s);
	CHECK(s.lost && !keypin_lost() && !keypin_guard() && !keypin_is_set());
	// A ring damaged past reading looks like another firmware's area (no valid record: SETTINGS_FOREIGN, nothing
	// saved until it is claimed): locked with keys, at every start
	fresh();
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	memset(&sim_flash_data[map.settings_addr], 0x5A, map.settings_size);
	CHECK(restart_lost(true) == SETTINGS_FOREIGN);
	settings_get_stats(&s);
	CHECK(s.lost && keypin_lost() && keypin_guard() && !keypin_is_set());
	CHECK(restart_lost(true) == SETTINGS_FOREIGN && keypin_guard());
	CHECK(restart_lost(false) == SETTINGS_FOREIGN && !keypin_guard());
	// A PIN that is set is the lock itself: an ordinary start is never "lost"
	fresh();
	CHECK(keypin_set("2580", 4));
	CHECK(settings_flush());
	CHECK(restart_lost(true) == SETTINGS_LOADED && !keypin_lost_suspect() && !keypin_lost() && keypin_guard());
	CHECK(keypin_try("2580", 4, now_ms) == KEYPIN_RIGHT);
}
#endif

static void test_reset(void)
{
	fresh();
	CHECK(keypin_set("1234", 4));
	settings_t *st = settings_begin();
	settings_defaults(st);				// a factory reset (and the emergency wipe of keys and codeplug)
	settings_end(now_ms);
	CHECK(!keypin_is_set() && keypin_wrong() == 0);
	// A record from before the key PIN reads no PIN: its fields are past the end of the old record, read as 0
	settings_t d;
	settings_defaults(&d);
	CHECK(d.kp_flags == 0 && d.kp_salt == 0);
}

int main(void)
{
	test_hash();
	test_set_check_clear();
	test_delays();
	test_backoff();
	test_stored_first();
	test_no_store();
#if CONFIG_RADIO_DETOUR
	test_hold();
#endif
	test_reset();
#if CONFIG_ZEROIZE
	test_lost();
#endif
	if (failures) {
		printf("# FAILED keypinTest: %d of %d checks\n", failures, checks);
		return 1;
	}
	printf("# PASSED keypinTest: %d checks\n", checks);
	return 0;
}
