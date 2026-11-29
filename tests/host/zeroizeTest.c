// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe (core/zeroize, docs/spec/zeroize.md) on a simulated NOR flash with the real storage, settings
// store and codeplug: the code's hash, the key sequence, and whole wipes in both scopes. After a wipe no copy of a key
// is anywhere in the flash (old settings records, the journal's copy, the staging area), the sectors erased are
// exactly the expected ones and every other sector (the calibration window, the DMR ID database, the voice prompts,
// the custom data) is byte for byte as before; the RAM copies are cleared, the key fill hook runs, failures are
// reported and don't stop the other steps
#define _GNU_SOURCE	// memmem
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zeroize/zeroize.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "radio/radio.h"
#include "hal_time.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}
void storage_quick_lock(void) {}
void storage_quick_unlock(void) {}

// Time: hal_delay_ms moves the clock (the wipe waits for the radio core)
static uint32_t now_ms;
uint32_t hal_millis(void) { return now_ms; }
void hal_delay_ms(uint32_t ms) { now_ms += ms; }

// The radio core: RREQ_ZEROIZE answered at once, unless radio_stuck
static int radio_zeroizes;
static bool radio_stuck;
void radio_req_zeroize(void) { radio_zeroizes++; }
bool radio_zeroize_busy(void) { return radio_stuck; }

// What other features hold: key fill's hook, the crash record
static int hook_calls, crash_clears;
static int otar_hooks;		// ... and the OTAR engine's, counted over the whole test
void zeroize_ram_hook(void) { hook_calls++; }
void zeroize_otar_hook(void) { otar_hooks += hook_calls == 1; }	// after key fill's
void crash_clear(void) { crash_clears++; }

#define FLASH_SIZE	0x400000u
#define EE		0x000000u
#define FL		0x020000u
#define CAL		0x010000u
#define SETTINGS	0x011000u
#define SETTINGS_SIZE	0x008000u
#define JOURNAL		0x019000u
#define NATIVE		0x300000u
#define NATIVE_SIZE	0x040000u
#define STAGING		0x340000u
#define STAGING_SIZE	0x040000u
#define SECTOR		STORAGE_SECTOR

static const hal_flash_map_t map = {
	.settings_addr = SETTINGS, .settings_size = SETTINGS_SIZE, .journal_addr = JOURNAL,
	.openfw_eeprom = EE, .openfw_flash = FL, .openfw_end = NATIVE,
	.calibration_addr = CAL, .calibration_size = 0x200u,
	.native_addr = NATIVE, .native_size = NATIVE_SIZE, .staging_addr = STAGING, .staging_size = STAGING_SIZE,
};

static uint32_t uid[3] = { 0x11223344u, 0x55667788u, 0x99AABBCCu };
static bool chip(hal_chip_t *c)
{
	memset(c, 0, sizeof(*c));
	memcpy(c->uid, uid, sizeof(uid));
	return true;
}
static int reboots;
static bool reboot(uint8_t mode) { reboots += mode == HAL_REBOOT_NORMAL; return true; }
static const hal_system_t sys = { .chip = chip, .reboot = reboot };
static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };
const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash,
			.system = &sys };

// Secrets: a traffic key and a system secret in the codeplug settings area, a privacy key in the settings store
static const uint8_t traffic_key[32] = "TRAFFIC-KEY-0123456789abcdefghij";
static const uint8_t sys_secret[16] = "SYSTEM-SECRET-XY";
#define PRIVACY_KEY	0x4B3Cu

static bool found(const void *pat, size_t n)
{
	for (uint32_t a = 0; a + n <= FLASH_SIZE; a++) {
		if (sim_flash_data[a] == ((const uint8_t *)pat)[0] && memcmp(&sim_flash_data[a], pat, n) == 0) {
			if (getenv("ZZ_DEBUG"))
				printf("  found at 0x%06x\n", (unsigned)a);
			return true;
		}
	}
	return false;
}

static bool blank(uint32_t addr, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		if (sim_flash_data[addr + i] != 0xFF) {
			return false;
		}
	}
	return true;
}

// Valid settings records whose page 0 holds a privacy key
static int records_with_key(void)
{
	int n = 0;
	for (uint32_t a = SETTINGS; a < SETTINGS + SETTINGS_SIZE; a += STORAGE_SLOT_SIZE) {
		const uint8_t *r = &sim_flash_data[a];
		if (storage_slot_check(r) != STORAGE_SLOT_VALID || (r[9] >> 4) != 0 || (r[10] | r[11] << 8) == 0) {
			continue;
		}
		const uint8_t *k = &r[STORAGE_SLOT_HDR + offsetof(settings_t, privacy_key)];
		for (unsigned i = 0; i < sizeof(((settings_t *)0)->privacy_key); i++) {
			if (k[i] != 0) {
				n++;
				break;
			}
		}
	}
	return n;
}

static uint8_t *before;		// the flash before the wipe

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	settings_init();
	codeplug_init();
	radio_zeroizes = hook_calls = crash_clears = 0;
	radio_stuck = false;
}

// A radio in use: what must survive outside the codeplug, a stored codeplug with keys, a privacy key saved many times
static void populate(void)
{
	memset(&sim_flash_data[CAL], 0xCA, 0x200);				// the calibration window
	memcpy(&sim_flash_data[FL], "CUSTDATA", 8);				// custom data (boot image, melody)
	memcpy(&sim_flash_data[FL + 0x30000u], "IdN\x59" "001", 7);		// the DMR ID database
	memcpy(&sim_flash_data[FL + 0x8F400u], "VP\0\0", 4);			// the voice prompts, the next sector
	memcpy(&sim_flash_data[FL + 0x7A000u], "below", 5);			// just below the flash codeplug
	channel_t ch;
	CHECK(codeplug_channel(1, &ch));
	strcpy(ch.name, "Secret net");
	CHECK(codeplug_set_channel(5, &ch));					// a stored codeplug
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
	uint8_t rec[5 + sizeof(traffic_key)] = { 0, 1, 1, 0, 0 };
	memcpy(&rec[5], traffic_key, sizeof(traffic_key));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, rec, sizeof(rec)));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_SYS_KEY, sys_secret, sizeof(sys_secret)));	// last: J1 holds the area
	CHECK(zeroize_code_set("2468"));
	for (int i = 0; i < 12; i++) {
		settings_t *st = settings_begin();
		st->privacy_type[0] = 2;
		st->privacy_key[0] = PRIVACY_KEY;
		st->privacy_active = 1;
		st->brightness = (uint8_t)(40 + i);
		settings_end(hal_millis());
		CHECK(settings_flush());
	}
	memcpy(&sim_flash_data[STAGING + 0x1E000u + 64u], traffic_key, sizeof(traffic_key));	// a staged image's area
	// Nothing native written yet (it is ours with its magic): one sector with it, to see it emptied
	memcpy(&sim_flash_data[NATIVE], "ODRN", 4);
	memcpy(&sim_flash_data[NATIVE + 0x1000u], "native data", 11);
	// The secrets are where the wipe must find them
	CHECK(found(traffic_key, sizeof(traffic_key)) && found(sys_secret, sizeof(sys_secret)));
	CHECK(memmem(&sim_flash_data[JOURNAL + SECTOR], SECTOR, sys_secret, sizeof(sys_secret)) != NULL);	// J1
	CHECK(records_with_key() >= 12);
	memcpy(before, sim_flash_data, FLASH_SIZE);
}

// Every sector outside the given ranges as before
static bool unchanged_except(const uint32_t (*r)[2], unsigned n)
{
	bool ok = true;
	for (uint32_t a = 0; a < FLASH_SIZE; a += SECTOR) {
		bool skip = false;
		for (unsigned i = 0; i < n; i++) {
			skip = skip || (a >= r[i][0] && a < r[i][0] + r[i][1]);
		}
		if (!skip && memcmp(&sim_flash_data[a], &before[a], SECTOR) != 0) {
			printf("  sector 0x%06x changed\n", (unsigned)a);
			ok = false;
		}
	}
	return ok;
}

static void test_hash(void)
{
	fresh();
	uint8_t a[ZEROIZE_HASH_LEN], b[ZEROIZE_HASH_LEN];
	zeroize_hash(1, "1234", a);
	zeroize_hash(2, "1234", b);
	CHECK(memcmp(a, b, sizeof(a)) != 0);			// the salt changes it
	zeroize_hash(1, "1235", b);
	CHECK(memcmp(a, b, sizeof(a)) != 0);
	uid[0] ^= 1u;
	zeroize_hash(1, "1234", b);
	uid[0] ^= 1u;
	CHECK(memcmp(a, b, sizeof(a)) != 0);			// so does the radio's UID
	zeroize_hash(1, "1234", b);
	CHECK(memcmp(a, b, sizeof(a)) == 0);

	CHECK(!zeroize_code_is_set() && !zeroize_code_check("0000"));
	CHECK(!zeroize_code_set("12a4"));			// digits only
	CHECK(zeroize_code_set("1234") && zeroize_code_is_set());
	CHECK(zeroize_code_check("1234") && !zeroize_code_check("1243") && !zeroize_code_check("4321"));
	settings_t st;
	settings_read(&st);
	CHECK(memmem(&st, sizeof(st), "1234", 4) == NULL);	// never the code itself
	uint32_t salt = st.zz_salt;
	now_ms += 777;
	CHECK(zeroize_code_set("1234"));
	settings_read(&st);
	CHECK(st.zz_salt != salt);				// a new salt each time
	CHECK(settings_flush());
	settings_init();					// after a restart
	CHECK(zeroize_code_check("1234"));
	zeroize_code_clear();
	CHECK(!zeroize_code_is_set() && !zeroize_code_check("1234"));

	// The options, with their defaults
	CHECK(!zeroize_keys_only() && zeroize_confirm() && zeroize_tries() == 0);
	zeroize_set_keys_only(true);
	zeroize_set_confirm(false);
	zeroize_set_tries(5);
	CHECK(zeroize_keys_only() && !zeroize_confirm() && zeroize_tries() == 5);
	zeroize_set_tries(99);
	CHECK(zeroize_tries() == ZEROIZE_TRIES_MAX);
}

static void test_sequence(void)
{
	zeroize_seq_t s;
	char c[ZEROIZE_CODE_LEN];
	zeroize_seq_reset(&s);
	CHECK(!zeroize_seq_end(&s, c));				// # alone
	const char *d = "2468";
	for (int i = 0; i < 4; i++) {
		zeroize_seq_digit(&s, d[i]);
	}
	CHECK(zeroize_seq_end(&s, c) && memcmp(c, "2468", 4) == 0);
	CHECK(s.n == 0);					// starts over
	for (int i = 0; i < 3; i++) {
		zeroize_seq_digit(&s, '1');
	}
	CHECK(!zeroize_seq_end(&s, c));				// three digits: no code
	for (int i = 0; i < 5; i++) {
		zeroize_seq_digit(&s, (char)('1' + i));
	}
	CHECK(!zeroize_seq_end(&s, c));				// five: no code either, not the last four
	for (int i = 0; i < 300; i++) {
		zeroize_seq_digit(&s, '9');			// never wraps round to four
	}
	CHECK(!zeroize_seq_end(&s, c));
}

static void test_wipe_all(void)
{
	fresh();
	populate();
	uint8_t f = zeroize_run(false);
	CHECK(f == 0);
	// No copy of a key anywhere
	CHECK(!found(traffic_key, sizeof(traffic_key)) && !found(sys_secret, sizeof(sys_secret)));
	CHECK(records_with_key() == 0);
	// Erased: the EEPROM image, the flash image's codeplug, the journal, the staging area, the native area
	CHECK(blank(EE, 0x10000u));
	CHECK(blank(FL + 0x7B000u, 0x14000u));
	CHECK(blank(JOURNAL, 2u * SECTOR));
	CHECK(blank(STAGING, STAGING_SIZE));
	CHECK(blank(NATIVE, NATIVE_SIZE));
	// ... and nothing else changed but the settings ring (the ownership mark and the defaults saved)
	static const uint32_t changed[][2] = { { EE, 0x10000u }, { FL + 0x7B000u, 0x14000u }, { JOURNAL, 2u * SECTOR },
		{ STAGING, STAGING_SIZE }, { NATIVE, NATIVE_SIZE }, { SETTINGS, SETTINGS_SIZE } };
	CHECK(unchanged_except(changed, sizeof(changed) / sizeof(changed[0])));
	CHECK(sim_flash_data[CAL] == 0xCA && sim_flash_data[CAL + 0x1FF] == 0xCA);
	CHECK(memcmp(&sim_flash_data[FL + 0x8F400u], "VP", 2) == 0 && memcmp(&sim_flash_data[FL], "CUSTDATA", 8) == 0);
	CHECK(sim_flash_violations() == 0);
	// RAM: the radio core asked twice (before the settings and at the end), the hook, the crash record
	CHECK(radio_zeroizes == 2 && hook_calls == 1 && crash_clears == 1);
	// The radio comes back on the built-in set, the settings at their defaults (the code gone with them)
	CHECK(codeplug_source() == CODEPLUG_BUILTIN);
	CHECK(storage_region() == STORAGE_REGION_OURS);
	settings_init();
	settings_t st;
	settings_read(&st);
	CHECK(st.privacy_key[0] == 0 && st.privacy_type[0] == 0 && st.brightness == 100 && st.zz_flags == 0);
	codeplug_init();
	CHECK(codeplug_source() == CODEPLUG_BUILTIN);
	uint32_t id;
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	// Settings saved afterwards work as on a new radio
	settings_t *w = settings_begin();
	w->brightness = 70;
	settings_end(hal_millis());
	CHECK(settings_flush());
	settings_init();
	settings_read(&st);
	CHECK(st.brightness == 70);
}

static void test_wipe_keys_only(void)
{
	fresh();
	populate();
	zeroize_set_keys_only(true);
#if CONFIG_OTAR
	settings_begin()->otar.ks_active = 6;	// a net's keysets: they name keys the wipe erases (otar.md 21)
	settings_end(1);
	// ... and what else describes the net: its channel, its net controls' IDs and message numbers, a withdrawn keyset,
	// an open rekey run
	settings_t *sn = settings_begin();
	sn->otar_chan.rx_hz = 446006250u;
	sn->otar_seen = 77;
	sn->otar_seen_nc[1] = 78;
	sn->otar_seen_id[0] = 4674131u;
	sn->otar_cut[1] = 9;
	sn->otar_cut_kid = 90;
	sn->otar_run[0] = 1;
	sn->otar_run[1] = 91;
	sn->otar_wipe_pend = 1;		// a net control's wipe owed (otar.md 7.5): done by this wipe
	sn->otar_msgnum = 4000;
	settings_end(1);
#endif
	// The net's roster (otar.md 13): a net control of the net wiped away, who could command this radio in the next one
	uint8_t member[37] = { 0x47, 0x52, 0x53, 1, 0 };
	memset(&member[5], 0x5C, 32);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 2u, member, sizeof(member)));
	CHECK(settings_flush());
	memcpy(before, sim_flash_data, FLASH_SIZE);
	uint8_t f = zeroize_run(true);
	CHECK(f == 0);
	CHECK(!found(traffic_key, sizeof(traffic_key)) && !found(sys_secret, sizeof(sys_secret)));
	CHECK(records_with_key() == 0);
	CHECK(blank(JOURNAL, 2u * SECTOR) && blank(STAGING, STAGING_SIZE));
	// Changed: the settings area's sector, the settings ring, the journal and the staging area; the codeplug stays
	static const uint32_t changed[][2] = { { EE + CODEPLUG_KV_ADDR, SECTOR }, { JOURNAL, 2u * SECTOR },
		{ STAGING, STAGING_SIZE }, { SETTINGS, SETTINGS_SIZE } };
	CHECK(unchanged_except(changed, sizeof(changed) / sizeof(changed[0])));
	codeplug_init();
	CHECK(codeplug_source() == CODEPLUG_OPENFW);
	channel_t ch;
	CHECK(codeplug_channel(5, &ch) && strcmp(ch.name, "Secret net") == 0);
	uint32_t id;
	uint8_t v[64];
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 3100999);	// the area's other keys kept
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, v, sizeof(v)) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY, v, sizeof(v)) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 2u, v, sizeof(v)) == -1);	// the roster gone
	// The settings kept, but the keys; the wipe code and its options too
	settings_init();
	settings_t st;
	settings_read(&st);
	CHECK(st.privacy_key[0] == 0 && st.privacy_type[0] == 0 && st.privacy_active == 0);
	CHECK(st.brightness == 51);
#if CONFIG_OTAR
	CHECK(st.otar.ks_active == 0);
	CHECK(st.otar_chan.rx_hz == 0 && st.otar_seen == 0 && st.otar_seen_nc[1] == 0 && st.otar_seen_id[0] == 0);
	CHECK(st.otar_cut[1] == 0 && st.otar_cut_kid == 0 && st.otar_run[0] == 0 && st.otar_run[1] == 0);
	CHECK(st.otar_msgnum == 4000);	// this radio's own message number only ever goes up
	CHECK(st.otar_wipe_pend == 0);
#endif
	CHECK(zeroize_code_check("2468") && zeroize_keys_only());
	CHECK(radio_zeroizes == 2 && hook_calls == 1);
	CHECK(sim_flash_violations() == 0);
}

// A wipe owed from before a power cut (settings otar_wipe_pend: the Nth wrong key PIN, key-pin.md 4.1, or a net
// control's wipe) runs at the next start, with OTAR or without (zeroize_boot, called by the start-up task): the mark
// was saved before the wipe started
static void test_owed_at_start(void)
{
	uint8_t v[64];

	// Nothing owed: nothing runs
	fresh();
	populate();
	reboots = 0;
	CHECK(zeroize_owed() == 0 && !zeroize_boot() && radio_zeroizes == 0 && reboots == 0);
	CHECK(found(traffic_key, sizeof(traffic_key)));
	// The mark of a keys-only wipe saved, then the power cut before the wipe ran: the next start wipes the keys,
	// keeps the channels, clears the mark and restarts
	settings_begin()->otar_wipe_pend = 1;
	settings_end(1);
	CHECK(settings_flush());
	CHECK(storage_init());
	settings_init();
	codeplug_init();
	CHECK(zeroize_owed() == 1 && zeroize_boot() && reboots == 1);
	CHECK(!found(traffic_key, sizeof(traffic_key)) && !found(sys_secret, sizeof(sys_secret)) && records_with_key() == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, v, sizeof(v)) == -1);
	channel_t ch;
	CHECK(codeplug_channel(5, &ch) && strcmp(ch.name, "Secret net") == 0);
	CHECK(zeroize_code_check("2468"));		// a keys-only wipe: the settings stay
	// The start after it: nothing owed, so the OTAR engine's look for the mark finds none (nothing is wiped twice)
	CHECK(storage_init());
	settings_init();
	radio_zeroizes = 0;
	CHECK(SETTINGS_FIELD(otar_wipe_pend) == 0 && zeroize_owed() == 0 && !zeroize_boot() && radio_zeroizes == 0 && reboots == 1);
	// The whole radio owed (a net control's WIPE, 2): keys and codeplug
	fresh();
	populate();
	settings_begin()->otar_wipe_pend = 2;
	settings_end(1);
	CHECK(settings_flush());
	CHECK(storage_init());
	settings_init();
	codeplug_init();
	CHECK(zeroize_owed() == 2 && zeroize_boot() && reboots == 2);
	CHECK(!found(traffic_key, sizeof(traffic_key)) && codeplug_source() == CODEPLUG_BUILTIN);
	CHECK(storage_init());
	settings_init();
	CHECK(zeroize_owed() == 0);
	// The keys' step fails: the mark stays (the next start tries again) and the radio doesn't restart. Another value
	// is no mark
	fresh();
	populate();
	settings_begin()->otar_wipe_pend = 1;
	settings_end(1);
	CHECK(settings_flush());
	sim_flash_bad_read(EE + CODEPLUG_KV_ADDR, 16);
	CHECK(zeroize_boot() && reboots == 2);
	sim_flash_bad_read(0, 0);
	CHECK(zeroize_owed() == 1);
	CHECK(zeroize_boot() && reboots == 3 && zeroize_owed() == 0);
	settings_begin()->otar_wipe_pend = 7;
	settings_end(1);
	CHECK(zeroize_owed() == 0 && !zeroize_boot());
	CHECK(sim_flash_violations() == 0);
}

static bool secret_left(void)
{
	return memmem(sim_flash_data, FLASH_SIZE, traffic_key, sizeof(traffic_key)) != NULL ||
	       memmem(sim_flash_data, FLASH_SIZE, sys_secret, sizeof(sys_secret)) != NULL || records_with_key() != 0;
}

// A wipe with the power cut after every flash unit of it, then a start as the firmware makes it (zeroize_boot, and
// nothing by hand): no copy of a key is left in the flash, whichever unit the cut fell on. The mark of the wipe owed
// stays through the settings scrub, whose erases of the old records come after the new set is in force (zeroize.md
// 4.6); the wipe that ran to its end leaves no mark and the key PIN's count at 0
static void wipe_cut_run(bool keys_only)
{
	fresh();
	populate();
	settings_t *st = settings_begin();
	st->otar_wipe_pend = keys_only ? 1 : 2;		// saved before the wipe starts, as the Nth wrong PIN does
	st->kp_flags = (uint8_t)(SETTINGS_KP_SET | (5u << SETTINGS_KP_WRONG_SHIFT));
	st->kp_wipe = 5;
	settings_end(1);
	CHECK(settings_flush());
	uint8_t *snap = malloc(FLASH_SIZE);
	memcpy(snap, sim_flash_data, FLASH_SIZE);
	uint32_t u0 = sim_flash_units();
	CHECK(zeroize_run(keys_only) == 0 && !secret_left());
	uint32_t total = sim_flash_units() - u0;
	CHECK(zeroize_owed() == 0 && SETTINGS_FIELD(kp_flags) == (keys_only ? SETTINGS_KP_SET : 0));
	CHECK(storage_init());
	settings_init();
	CHECK(zeroize_owed() == 0 && SETTINGS_FIELD(kp_flags) == (keys_only ? SETTINGS_KP_SET : 0));	// in the flash

	unsigned left = 0, resumed = 0;
	for (uint32_t cut = 1; cut <= total; cut++) {
		memcpy(sim_flash_data, snap, FLASH_SIZE);
		sim_flash_power_on();
		(void)storage_init();
		settings_init();
		codeplug_init();
		sim_flash_cut_after(cut);
		(void)zeroize_run(keys_only);
		sim_flash_power_on();
		(void)storage_init();
		settings_init();
		codeplug_init();
		if (zeroize_owed() != 0) {
			resumed++;
			(void)zeroize_boot();
		}
		left += secret_left();
	}
	CHECK(left == 0 && resumed != 0);
	if (getenv("ZZ_DEBUG"))
		printf("  wipe cuts (%s): %u units, %u resumed, %u with a key left\n", keys_only ? "keys" : "all",
		       (unsigned)total, resumed, left);
	free(snap);
}

// "Settings lost, keys still stored" (settings kp_flags bit 1, key-pin.md 5.1) ends with the keys out of the flash:
// a wipe of either scope clears the mark, one whose keys step failed keeps it, and so does a wipe on a radio whose
// storage it can't write
static void test_lost_mark(void)
{
	settings_t st;

	fresh();
	populate();
	settings_begin()->kp_flags = SETTINGS_KP_LOST;
	settings_end(1);
	CHECK(settings_flush());
	sim_flash_bad_read(EE + CODEPLUG_KV_ADDR, 16);
	CHECK((zeroize_run(true) & ZEROIZE_FAIL_KEYS) != 0);
	sim_flash_bad_read(0, 0);
	CHECK(SETTINGS_FIELD(kp_flags) == SETTINGS_KP_LOST);
	sim_flash_bad_read(EE + CODEPLUG_KV_ADDR, 16);
	CHECK((zeroize_run(false) & ZEROIZE_FAIL_KEYS) != 0);	// the whole wipe: the settings go, the mark stays
	sim_flash_bad_read(0, 0);
	CHECK(SETTINGS_FIELD(kp_flags) == SETTINGS_KP_LOST && !zeroize_code_is_set());
	CHECK(zeroize_run(true) == 0 && SETTINGS_FIELD(kp_flags) == 0);
	settings_init();					// and in the flash
	settings_read(&st);
	CHECK(st.kp_flags == 0);
	fresh();
	populate();
	settings_begin()->kp_flags = SETTINGS_KP_LOST | SETTINGS_KP_SET;
	settings_end(1);
	CHECK(zeroize_run(true) == 0 && SETTINGS_FIELD(kp_flags) == SETTINGS_KP_SET);	// the PIN itself is kept
	settings_begin()->kp_flags = SETTINGS_KP_LOST;
	settings_end(1);
	CHECK(zeroize_run(false) == 0 && SETTINGS_FIELD(kp_flags) == 0);
	// No storage this wipe can write (another firmware's settings area): the keys in the flash aren't touched, so
	// the mark stays
	fresh();
	populate();
	memset(&sim_flash_data[SETTINGS], 0x5A, SETTINGS_SIZE);
	memset(&sim_flash_data[JOURNAL], 0x5A, 2u * SECTOR);
	CHECK(!storage_init());
	CHECK(settings_init() == SETTINGS_FOREIGN);
	settings_begin()->kp_flags = SETTINGS_KP_LOST;
	settings_end(1);
	(void)zeroize_run(true);
	CHECK(SETTINGS_FIELD(kp_flags) == SETTINGS_KP_LOST && found(traffic_key, sizeof(traffic_key)));
	// ... until it is claimed. A claim asked for and not yet done is done by the wipe first (the PIN screen's wipe on
	// such a radio, key-pin.md 5.1): the keys go, the mark with them, and the settings are saved in the claimed ring
	CHECK(storage_claim_request());
	CHECK(zeroize_run(true) == 0 && storage_region() == STORAGE_REGION_OURS);
	CHECK(SETTINGS_FIELD(kp_flags) == 0 && !found(traffic_key, sizeof(traffic_key)) && !found(sys_secret, sizeof(sys_secret)));
	CHECK(storage_init());
	CHECK(settings_init() == SETTINGS_LOADED);
	settings_read(&st);
	CHECK(st.kp_flags == 0);
}

static void test_failures(void)
{
	// A codeplug sector that can't be read back: reported, and every other step still ran
	fresh();
	populate();
	sim_flash_bad_read(FL + 0x80000u, 16);
	uint8_t f = zeroize_run(false);
	sim_flash_bad_read(0, 0);
	CHECK((f & ZEROIZE_FAIL_CODEPLUG) != 0 && (f & ~ZEROIZE_FAIL_CODEPLUG) == 0);
	CHECK(!found(traffic_key, sizeof(traffic_key)) && records_with_key() == 0);
	CHECK(blank(EE, 0x10000u) && blank(STAGING, STAGING_SIZE));
	CHECK(hook_calls == 1);
	// Run again (OK on the wipe screen): it finishes
	CHECK(zeroize_run(false) == 0);

	// The radio core doesn't answer: said, after the wait; the flash is wiped all the same
	fresh();
	populate();
	radio_stuck = true;
	f = zeroize_run(true);
	CHECK(f == ZEROIZE_FAIL_RADIO);
	CHECK(!found(traffic_key, sizeof(traffic_key)) && records_with_key() == 0);

	// No flash map: nothing was ever stored, so only RAM
	sim_flash_create(FLASH_SIZE, NULL);
	CHECK(!storage_init());
	settings_init();
	codeplug_init();
	radio_zeroizes = hook_calls = 0;
	radio_stuck = false;
	otar_hooks = 0;
	CHECK(zeroize_run(false) == 0 && radio_zeroizes == 2 && hook_calls == 1);
	CHECK(otar_hooks == 1);		// the OTAR engine's RAM step, once per wipe (zeroize_otar_hook)
}

static void test_erase_guard(void)
{
	fresh();
	memset(&sim_flash_data[CAL], 0xCA, 0x200);
	// Only inside the open-firmware images, the native and staging areas, never the calibration, ring or journal
	CHECK(!storage_erase(CAL, SECTOR));
	CHECK(!storage_erase(SETTINGS, SECTOR));
	CHECK(!storage_erase(JOURNAL, SECTOR));
	CHECK(!storage_erase(EE + 0xF000u, 2u * SECTOR));	// runs past the EEPROM image into the calibration
	CHECK(!storage_erase(NATIVE + NATIVE_SIZE + STAGING_SIZE, SECTOR));	// past every area
	CHECK(!storage_erase(EE + 1u, SECTOR) && !storage_erase(EE, 100u));	// whole sectors
	CHECK(sim_flash_data[CAL] == 0xCA);
	memset(&sim_flash_data[EE + 0x2000u], 0x00, 16);
	CHECK(storage_erase(EE + 0x2000u, SECTOR) && blank(EE + 0x2000u, SECTOR));
	CHECK(storage_erase(STAGING, SECTOR) && storage_erase(NATIVE, SECTOR));
	uint32_t erases = sim_flash_erases(EE + 0x3000u);
	CHECK(storage_erase(EE + 0x3000u, SECTOR) && sim_flash_erases(EE + 0x3000u) == erases);	// blank: no erase
}

// --- An OTAR net rekeyed every hour (otar.md 9): what one rekey costs the flash, and that an old key is gone ---
// The storage calls of one cycle on a member, in the order the engine and the radio core make them (ui_svc_otar.c
// tek_job, radio_aes.c otar_save / erase_job): TIME and REKEY taken (a settings save each: otar_seen), the new key
// stored (codeplug_traffic_key_set: one codeplug_kv_set), the next keyset saved, the changeover saved, the previous
// keyset dropped and saved, the old key removed (codeplug_traffic_key_remove: one codeplug_kv_remove). A net control
// makes the same two writes of the area and about as many saves. The engine itself is not run here (otarEngineTest)

#define REKEY_CYCLES	600u		// past the 8-bit key ID's wrap twice
#define REKEY_SAVES	5u		// settings saves per cycle (above)
#define REKEY_RATED	100000u		// erase cycles per sector a serial NOR flash is rated for (Puya P25Q, GD25Q)

static uint32_t rekey_rng = 0x2545F491u;
static void rekey_key(uint8_t k[32])
{
	for (unsigned i = 0; i < 32; i++) {
		rekey_rng ^= rekey_rng << 13;
		rekey_rng ^= rekey_rng >> 17;
		rekey_rng ^= rekey_rng << 5;
		k[i] = (uint8_t)(rekey_rng >> 11);
	}
}

static bool key_in(uint32_t addr, uint32_t len, const uint8_t k[32])
{
	return memmem(&sim_flash_data[addr], len, k, 32) != NULL;
}

// Anywhere a key or a copy of the area could be: the area's sector and its continuation, the journal, the ring, the
// staging area
static bool key_anywhere(const uint8_t k[32])
{
	return key_in(EE + 0xE000u, 2u * SECTOR, k) || key_in(JOURNAL, 2u * SECTOR, k) ||
	       key_in(SETTINGS, SETTINGS_SIZE, k) || key_in(STAGING, STAGING_SIZE, k);
}

static uint32_t erases_in(uint32_t addr, uint32_t len, uint32_t *most)
{
	uint32_t sum = 0;
	*most = 0;
	for (uint32_t a = addr; a < addr + len; a += SECTOR) {
		uint32_t e = sim_flash_erases(a);
		sum += e;
		*most = e > *most ? e : *most;
	}
	return sum;
}

static unsigned traffic_records(void)
{
	codeplug_kv_cursor_t c;
	uint16_t k;
	unsigned n = 0;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, CODEPLUG_KEY_ZONE_TAG - 1u);
	while (codeplug_kv_next(&c, &k, NULL, 0) >= 0) {
		n++;
	}
	return n;
}

static void rekey_save(void)
{
	settings_t *st = settings_begin();
	st->otar_seen++;
	settings_end(hal_millis());
	CHECK(settings_flush());
}

static void wear_line(const char *what, uint32_t most, uint32_t sum)
{
	double per = (double)most / REKEY_CYCLES;
	printf("WEAR %-34s %6.3f erases per rekey on its most erased sector (%u in all): %7.1f years to %u at one rekey an hour\n",
	       what, per, (unsigned)sum, per > 0 ? REKEY_RATED / (per * 8760.0) : 0.0, (unsigned)REKEY_RATED);
}

// The key owed an erase, as the radio task names it to a store (radio_aes.c owed_ids, otar.md 37)
static bool wear_owed_on;
static uint8_t wear_owed_id;
static uint8_t wear_owed(uint8_t system, uint8_t alg, uint8_t ids[CODEPLUG_TRAFFIC_OWED])
{
	if (!wear_owed_on || system != 0 || alg != 1) {
		return 0;
	}
	ids[0] = wear_owed_id;
	return 1;
}

// coalesce false: the old key removed by a write of its own when its overlap ends (until 2026-11-29). True: owed
// then, and removed by the next key's store in the same rewrite. The key area's erases
static uint32_t rekey_wear(bool coalesce)
{
	static uint8_t keys[REKEY_CYCLES + 1u][32];
	uint32_t m;

	fresh();
	codeplug_traffic_owed(wear_owed);
	wear_owed_on = false;
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));	// the area holds other settings too
	// The net's first key, active
	uint8_t kid = 1, kid_prev;
	rekey_key(keys[0]);
	CHECK(codeplug_traffic_key_set(0, 1, kid, keys[0], 32));
	uint32_t kv0 = erases_in(EE + 0xE000u, SECTOR, &m), kvc0 = erases_in(EE + 0xF000u, SECTOR, &m);
	uint32_t j00 = erases_in(JOURNAL, SECTOR, &m), j10 = erases_in(JOURNAL + SECTOR, SECTOR, &m);
	uint32_t ring0 = erases_in(SETTINGS, SETTINGS_SIZE, &m), ringmost0 = m;
	uint32_t units0 = sim_flash_units();
	int leaks = 0;

	for (unsigned c = 1; c <= REKEY_CYCLES; c++) {
		rekey_save();						// TIME taken
		rekey_save();						// REKEY taken
		// The new key under the next free ID (an 8-bit counter that wraps) in the free record
		kid_prev = kid;
		kid = (uint8_t)(kid + 1u);
		rekey_key(keys[c]);
		// The store, 45 minutes after the last changeover: with it goes the key owed since that overlap ended
		CHECK(codeplug_traffic_key_set(0, 1, kid, keys[c], 32));
		wear_owed_on = false;
		rekey_save();						// the next keyset (and the owed mark cleared)
		CHECK(traffic_records() == 2);				// the active key and the next one
		if (c >= 2 && key_anywhere(keys[c - 2u])) {
			leaks++;					// the key before the active one: in no sector from here on
		}
		rekey_save();						// the changeover: the new key active, the old one kept 30 min
		CHECK(key_in(EE + 0xE000u, SECTOR, keys[c - 1u]) && key_in(EE + 0xE000u, SECTOR, keys[c]));
		rekey_save();						// the overlap's end
		uint8_t got[32];
		if (coalesce) {
			// The old key is owed an erase: still stored, for at most 20 minutes, until the next key's store
			wear_owed_on = true;
			wear_owed_id = kid_prev;
			CHECK(traffic_records() == 2);
		} else {
			CHECK(codeplug_traffic_key_remove(0, 1, kid_prev));
			// Only the active key is stored, and the old key's octets are in no sector: not in the area, not in the
			// journal's copy of it (J1 holds the area as last written: without the key), not in a settings record
			CHECK(traffic_records() == 1);
			if (key_anywhere(keys[c - 1u])) {
				leaks++;
			}
		}
		CHECK(codeplug_traffic_key(0, 1, kid, got, sizeof(got)) == 32 && memcmp(got, keys[c], 32) == 0);
	}
	CHECK(leaks == 0);
	uint32_t kv = erases_in(EE + 0xE000u, SECTOR, &m) - kv0, kvc = erases_in(EE + 0xF000u, SECTOR, &m) - kvc0;
	uint32_t j0 = erases_in(JOURNAL, SECTOR, &m) - j00, j1 = erases_in(JOURNAL + SECTOR, SECTOR, &m) - j10;
	if (coalesce) {
		// No key comes after the last one: the owed key is erased alone when its 20 minutes are over
		CHECK(key_anywhere(keys[REKEY_CYCLES - 1u]));
		CHECK(codeplug_traffic_key_remove(0, 1, wear_owed_id));
		wear_owed_on = false;
	}
	// At the end: not one of the 600 old keys anywhere, and the area as long as after the first cycle
	for (unsigned c = 0; c < REKEY_CYCLES; c++) {
		if (key_anywhere(keys[c])) {
			leaks++;
		}
	}
	CHECK(leaks == 0 && key_in(EE + 0xE000u, SECTOR, keys[REKEY_CYCLES]));
	uint16_t length = 0, entries = 0;
	CHECK(codeplug_kv_info(&length, &entries) == CODEPLUG_KV_VALID && entries == 2);	// the ARS server and one key

	uint32_t ring = erases_in(SETTINGS, SETTINGS_SIZE, &m) - ring0, ringmost = m - ringmost0;
	uint32_t programmed = sim_flash_units() - units0 - (kv + kvc + j0 + j1 + ring);
	printf("WEAR %s: %u rekeys, %u settings saves each: %u bytes programmed per rekey\n",
	       coalesce ? "old key erased with the next key's store" : "old key erased by its own write",
	       (unsigned)REKEY_CYCLES, (unsigned)REKEY_SAVES, (unsigned)(programmed / REKEY_CYCLES));
	wear_line("key area sector (EEPROM 0xE000)", kv, kv);
	wear_line("its continuation (0xF000)", kvc, kvc);
	wear_line("journal J0 (header)", j0, j0);
	wear_line("journal J1 (the sector's copy)", j1, j1);
	wear_line("settings ring (8 sectors)", ringmost, ring);
	// What the storage layer costs: each write of the area is one journaled sector rewrite (J1, J0 and the sector
	// erased once each). A rekey made two (the store, the erase); with the erase in the store's rewrite it makes one
	// (otar.md 37). The ring goes round once in 128 slots
	uint32_t per = coalesce ? 1u : 2u;
	CHECK(kv == per * REKEY_CYCLES && j0 == per * REKEY_CYCLES && j1 == per * REKEY_CYCLES && kvc == 0);
	CHECK(ringmost <= REKEY_CYCLES * REKEY_SAVES * SETTINGS_PAGES / 128u + 2u);
	CHECK(sim_flash_violations() == 0);
	codeplug_traffic_owed(NULL);
	return kv;
}

static void test_rekey_wear(void)
{
	uint32_t was = rekey_wear(false), is = rekey_wear(true);
	printf("WEAR key area erases per rekey: %.2f before, %.2f now\n", (double)was / REKEY_CYCLES,
	       (double)is / REKEY_CYCLES);
	CHECK(is == REKEY_CYCLES && was == 2u * is);
}

int main(void)
{
	before = malloc(FLASH_SIZE);
	test_hash();
	test_sequence();
	test_wipe_all();
	test_wipe_keys_only();
	test_owed_at_start();
	test_lost_mark();
	wipe_cut_run(true);
	wipe_cut_run(false);
	test_failures();
	test_erase_guard();
	test_rekey_wear();
	sim_flash_free();
	free(before);
	if (failures != 0) {
		printf("zeroizeTest: %d FAILED\n", failures);
		return 1;
	}
	printf("zeroizeTest: all passed\n");
	return 0;
}
