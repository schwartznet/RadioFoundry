// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe (zeroize.h, docs/spec/zeroize.md)
#include "zeroize/zeroize.h"
#if CONFIG_ZEROIZE
#include "board.h"
#include "hal_time.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "otar/otar_net.h"
#include "radio/radio.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "support/sha256.h"
#if CONFIG_CRASH_LOG
#include "crash/crash.h"
#endif

#define RADIO_WAIT_MS	1000u	// the radio core's answer to RREQ_ZEROIZE (4.2)

// Zeroes n octets so the compiler can't drop it as a dead store (a secret going out of scope)
static void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n-- > 0) {
		*v++ = 0;
	}
}

void zeroize_hash(uint32_t salt, const char code[ZEROIZE_CODE_LEN], uint8_t out[ZEROIZE_HASH_LEN])
{
	static const char label[5] = { 'R', 'F', 'Z', 'Z', '1' };
	uint8_t uid[12] = { 0 }, s[4];
	hal_chip_t c;
	if (board.system != NULL && board.system->chip != NULL && board.system->chip(&c)) {
		for (unsigned i = 0; i < 12u; i++) {
			uid[i] = (uint8_t)(c.uid[i / 4u] >> (8u * (i % 4u)));
		}
	}
	for (unsigned i = 0; i < 4u; i++) {
		s[i] = (uint8_t)(salt >> (8u * i));
	}
	sha256_t h;
	uint8_t d[SHA256_LEN];
	sha256_init(&h);
	sha256_update(&h, label, sizeof(label));
	sha256_update(&h, uid, sizeof(uid));
	sha256_update(&h, s, sizeof(s));
	sha256_update(&h, code, ZEROIZE_CODE_LEN);
	sha256_final(&h, d);
	memcpy(out, d, ZEROIZE_HASH_LEN);
	wipe(&h, sizeof(h));	// the code was in its block
	wipe(d, sizeof(d));
}

static bool digits(const char code[ZEROIZE_CODE_LEN])
{
	for (unsigned i = 0; i < ZEROIZE_CODE_LEN; i++) {
		if (code[i] < '0' || code[i] > '9') {
			return false;
		}
	}
	return true;
}

bool zeroize_code_set(const char code[ZEROIZE_CODE_LEN])
{
	if (!digits(code)) {
		return false;
	}
	uint8_t h[ZEROIZE_HASH_LEN];
	settings_t *st = settings_begin();
	// Not random (the HAL has none): the uptime mixed into the last salt, so each setting differs (spec 2)
	uint32_t salt = (st->zz_salt ^ hal_millis()) * 2654435761u + 0x9E3779B9u;
	zeroize_hash(salt, code, h);
	st->zz_salt = salt;
	memcpy(st->zz_hash, h, sizeof(h));
	st->zz_flags |= SETTINGS_ZZ_SET;
	settings_end(hal_millis());
	return true;
}

void zeroize_code_clear(void)
{
	settings_t *st = settings_begin();
	st->zz_flags &= (uint8_t)~SETTINGS_ZZ_SET;
	st->zz_salt = 0;
	memset(st->zz_hash, 0, sizeof(st->zz_hash));
	settings_end(hal_millis());
}

bool zeroize_code_is_set(void)
{
	settings_t *st = settings_begin();
	bool set = (st->zz_flags & SETTINGS_ZZ_SET) != 0;
	settings_end(hal_millis());
	return set;
}

bool zeroize_code_check(const char code[ZEROIZE_CODE_LEN])
{
	uint8_t want[ZEROIZE_HASH_LEN], got[ZEROIZE_HASH_LEN];
	settings_t *st = settings_begin();
	bool set = (st->zz_flags & SETTINGS_ZZ_SET) != 0;
	uint32_t salt = st->zz_salt;
	memcpy(want, st->zz_hash, sizeof(want));
	settings_end(hal_millis());
	if (!set || !digits(code)) {
		return false;
	}
	zeroize_hash(salt, code, got);
	uint8_t diff = 0;
	for (unsigned i = 0; i < ZEROIZE_HASH_LEN; i++) {
		diff |= (uint8_t)(want[i] ^ got[i]);	// constant time: a timing gives nothing away
	}
	return diff == 0;
}

static uint8_t flags(void)
{
	settings_t *st = settings_begin();
	uint8_t f = st->zz_flags;
	settings_end(hal_millis());
	return f;
}

static void set_flags(uint8_t clear, uint8_t set)
{
	settings_t *st = settings_begin();
	st->zz_flags = (uint8_t)((st->zz_flags & ~clear) | set);
	settings_end(hal_millis());
}

bool zeroize_keys_only(void) { return (flags() & SETTINGS_ZZ_KEYS_ONLY) != 0; }
bool zeroize_confirm(void) { return (flags() & SETTINGS_ZZ_NO_CONFIRM) == 0; }
uint8_t zeroize_tries(void) { return (uint8_t)(flags() >> SETTINGS_ZZ_TRIES_SHIFT); }
void zeroize_set_keys_only(bool on) { set_flags(SETTINGS_ZZ_KEYS_ONLY, on ? SETTINGS_ZZ_KEYS_ONLY : 0); }
void zeroize_set_confirm(bool on) { set_flags(SETTINGS_ZZ_NO_CONFIRM, on ? 0 : SETTINGS_ZZ_NO_CONFIRM); }

void zeroize_set_tries(uint8_t n)
{
	n = n > ZEROIZE_TRIES_MAX ? ZEROIZE_TRIES_MAX : n;
	set_flags((uint8_t)(0x0Fu << SETTINGS_ZZ_TRIES_SHIFT), (uint8_t)(n << SETTINGS_ZZ_TRIES_SHIFT));
}

__attribute__((weak)) void zeroize_ram_hook(void)
{
}

__attribute__((weak)) void zeroize_otar_hook(void)
{
}

// The radio core's answer to RREQ_ZEROIZE, up to RADIO_WAIT_MS (the housekeeping task may wait: nothing else runs on it)
static bool radio_cleared(void)
{
	uint32_t t0 = hal_millis();
	while (radio_zeroize_busy()) {
		if (hal_millis() - t0 >= RADIO_WAIT_MS) {
			return false;
		}
		hal_delay_ms(10);
	}
	return true;
}

// --- The mark of a wipe owed (settings otar_wipe_pend, spec 4.6): bits 0-1 what is owed (ZEROIZE_OWED_*), bits 2-3 zero
// (anything else there is no mark), bits 4-7 the runs that came to their end with a flash step failed ---
#define OWED_FAILS_SHIFT	4

static uint8_t owed_kind(uint8_t pend)
{
	return (pend & 0x0Cu) == 0 ? (uint8_t)(pend & 0x03u) : 0u;
}

// A save the wipe waits for. A detour's hold stores the mark with the key PIN's fields and still answers false
// (settings.c kp_through): not a save that failed
static bool flushed(void)
{
	bool ok = settings_flush();
#if CONFIG_RADIO_DETOUR
	ok = ok || settings_held();
#endif
	return ok;
}

// The wipe (zeroize_run), or what is left of one (zeroize_boot). want ZEROIZE_OWED_CLEANUP: the keys went in an
// earlier run and only old copies are owed (the settings scrub, the purge). Then nothing is taken out of the codeplug
// or the settings and no key in RAM is dropped: keys loaded since that wipe stay
static uint8_t run(uint8_t want)
{
	const bool keys_only = want == ZEROIZE_OWED_KEYS, cleanup = want == ZEROIZE_OWED_CLEANUP;
	uint8_t failed = 0;
	// A claim of the settings area asked for and not yet done is done first, as the housekeeping task's poll does it
	// (this task): storage that isn't ours takes no write, and the keys in the flash would stay (the wipe key-pin.md
	// 5.1 starts). The poll also attaches the settings store to the claimed ring and saves the settings there, the
	// mark of lost settings in them; until 2026-11-29 the claim ran alone, the mark below was never saved, and a
	// power cut after the claim left a blank ring of ours: a radio that started open with its keys still stored
	if (storage_claim_pending()) {
		settings_poll(hal_millis());
	}
	bool flash = storage_ready();
	// Another firmware's settings area that wasn't claimed, or whose claim failed (an erase error): the keys in the
	// codeplug can't be erased, and the wipe says so instead of "done" and a restart into the same state. A radio
	// with no flash map at all has stored no key: only RAM is cleared, and that is all of it
	if (!flash && storage_region() == STORAGE_REGION_FOREIGN) {
		failed |= ZEROIZE_FAIL_KEYS;
	}
	// First, without waiting: the radio core drops its key, so it can't write it back into the settings while
	// they are erased (it saves the key in use with the channel, settings-store.md 2)
	if (!cleanup) {
		radio_req_zeroize();
	}
	// The mark of this wipe owed, in the flash before anything is erased (already there for the key PIN's wipe and a
	// net control's; now for every wipe): it stays through the scrub and is cleared after the last flash step, so a
	// power cut anywhere leaves a radio that starts with the mark and wipes again (zeroize_boot). Until 2026-11-29
	// the mark was cleared before the scrub: a cut during the scrub's erases left old records, keys in them, behind
	// a valid new set, and nothing finished it. A whole wipe owed (2) stays one. The count of runs that failed
	// stays with the mark
	uint8_t mark = want, fails = 0;
	if (flash) {
		settings_t *sm = settings_begin();
		uint8_t was = owed_kind(sm->otar_wipe_pend);
		if (was != 0) {
			fails = (uint8_t)(sm->otar_wipe_pend >> OWED_FAILS_SHIFT);
			mark = was == ZEROIZE_OWED_ALL && !cleanup ? ZEROIZE_OWED_ALL : mark;
		}
		sm->otar_wipe_pend = (uint8_t)(mark | (fails << OWED_FAILS_SHIFT));
		settings_end(hal_millis());
		(void)settings_flush();
	}
	if (cleanup) {
		goto scrub;
	}
	// 1. The keys in the flash: the codeplug settings area's first, then the privacy key slots
	if (flash) {
		static const uint16_t secrets[] = {
			CODEPLUG_KEY_SYS_KEY, CODEPLUG_KEY_SYS_KEY + 0xFFu,		// system secrets
			CODEPLUG_KEY_TRAFFIC, CODEPLUG_KEY_ZONE_TAG - 1u,		// traffic keys
			// An OTAR net's roster (otar.md 13): public keys, no secret, but it names who may command this radio.
			// Left behind, a net control of the net wiped away would be listed again in the next net joined
			CODEPLUG_KEY_OTAR_ROSTER, CODEPLUG_KEY_OTAR_ROSTER + OTAR_ROSTER_MAX - 1u,
			// ... and the names its members were given (otar.md 45), which go with it
			CODEPLUG_KEY_OTAR_NAME, CODEPLUG_KEY_OTAR_NAME + OTAR_ROSTER_MAX - 1u,
		};
		bool ok = keys_only ? codeplug_kv_remove_ranges(secrets, sizeof(secrets) / sizeof(secrets[0]) / 2u) :
				      codeplug_wipe_keys();
		failed |= ok ? 0 : ZEROIZE_FAIL_KEYS;
	}
	failed |= radio_cleared() ? 0 : ZEROIZE_FAIL_RADIO;
	settings_t *st = settings_begin();
	uint8_t kp_lost = st->kp_flags & SETTINGS_KP_LOST;
	if (keys_only) {
		memset(st->privacy_key, 0, sizeof(st->privacy_key));
		memset(st->privacy_type, 0, sizeof(st->privacy_type));
		st->privacy_active = 0;
		// In every build, with OTAR or without: the fields are in every build's settings, key fill keeps the pool's
		// seed without OTAR, and a radio that was in a net under a build with OTAR still holds the rest. Until
		// 2026-11-29 a build without OTAR kept them all through every wipe
		memset(&st->otar_net, 0, sizeof(st->otar_net));	// the radio's X25519 key pair and its net (otar.md 5)
		memset(st->entropy_seed, 0, sizeof(st->entropy_seed));	// the randomness pool's seed (key-fill.md 6.1)
		memset(&st->otar, 0, sizeof(st->otar));	// its keysets: the keys they name are gone (otar.md 21)
		// What else describes the net wiped away, as Leave the net clears it: its channel, its net controls' DMR IDs
		// and message numbers, a withdrawn keyset and an open rekey run. This radio's own message number stays: it
		// only ever goes up
		memset(&st->otar_chan, 0, sizeof(st->otar_chan));
		st->otar_seen = 0;
		memset(st->otar_seen_nc, 0, sizeof(st->otar_seen_nc));
		memset(st->otar_seen_id, 0, sizeof(st->otar_seen_id));
		memset(st->otar_cut, 0, sizeof(st->otar_cut));
		st->otar_cut_kid = 0;
		memset(st->otar_run, 0, sizeof(st->otar_run));
	} else {
		uint8_t why = st->zz_why;
		uint8_t killed = st->otar_sil & SETTINGS_OSIL_KILLED;	// a net control's kill (otar.md 65.3) outlives its wipe
		settings_defaults(st);		// as a factory reset: the wipe code goes too
		st->zz_why = why;		// ... but why, said at the next start (4.7)
		st->otar_sil |= killed;
	}
	// The scrubbed set holds the mark (cleared below, when all went). With the keys out of a keys-only wipe it names
	// the clean-up alone: a start that finds it scrubs again and takes no key away. (A whole wipe owed stays one
	// through a keys-only run: the codeplug is still owed)
	if (mark == ZEROIZE_OWED_KEYS && !(failed & ZEROIZE_FAIL_KEYS)) {
		mark = ZEROIZE_OWED_CLEANUP;
	}
	st->otar_wipe_pend = flash ? (uint8_t)(mark | (fails << OWED_FAILS_SHIFT)) : 0;
	// "Settings lost, keys still stored" (key-pin.md 5.1) ends with the keys out of the flash, and only then: not when
	// that step failed, nor on a radio whose storage this wipe can't write
	st->kp_flags = (uint8_t)((st->kp_flags & ~SETTINGS_KP_LOST) | (flash && !(failed & ZEROIZE_FAIL_KEYS) ? 0 : kp_lost));
	settings_end(hal_millis());
scrub:
	if (flash && !settings_scrub()) {
		failed |= ZEROIZE_FAIL_SETTINGS;
	}
	// 2. The codeplug
	if (flash && want == ZEROIZE_OWED_ALL) {
		failed |= codeplug_wipe() ? 0 : ZEROIZE_FAIL_CODEPLUG;
		failed |= storage_native_erase() == STORAGE_NATIVE_FAILED ? ZEROIZE_FAIL_NATIVE : 0;
	}
	// 3. What a copy on write flash still keeps of all that
	if (flash && !storage_purge()) {
		failed |= ZEROIZE_FAIL_PURGE;
	}
	if (flash) {
		const uint8_t step = failed & (uint8_t)~ZEROIZE_FAIL_RADIO;
		settings_t *se = settings_begin();
		if (step == 0) {
			// Every flash step went: the wipe is done, the mark goes (one more save). The key PIN's count of wrong
			// tries starts again with it, not before (key-pin.md 4.1)
			// ... unless a whole wipe was owed and this run was a keys-only one: the codeplug is still owed
			se->otar_wipe_pend = (mark == ZEROIZE_OWED_ALL && want != ZEROIZE_OWED_ALL) ?
				(uint8_t)(mark | (fails << OWED_FAILS_SHIFT)) : 0;
			se->kp_flags &= (uint8_t)~(0x0Fu << SETTINGS_KP_WRONG_SHIFT);
		} else {
			// A step failed: the mark stays and says what is still owed. With the keys and the codeplug gone only
			// the clean-up is, which takes no key loaded from here on; until 2026-11-29 the mark stayed a wipe's
			// and every start wiped again, the keys loaded since included. This run is counted: after
			// ZEROIZE_BOOT_TRIES of them a start no longer tries (zeroize_boot)
			if (!(step & (ZEROIZE_FAIL_KEYS | ZEROIZE_FAIL_CODEPLUG | ZEROIZE_FAIL_NATIVE)) &&
			    (mark != ZEROIZE_OWED_ALL || want == ZEROIZE_OWED_ALL)) {
				mark = ZEROIZE_OWED_CLEANUP;
			}
			fails = (uint8_t)(fails < 15u ? fails + 1u : 15u);
			se->otar_wipe_pend = (uint8_t)(mark | (fails << OWED_FAILS_SHIFT));
		}
		settings_end(hal_millis());
		// The save that clears the mark failed: said as the settings' step, so no restart follows. The flash still
		// holds the mark, and a restart would run the wipe again, and again for as long as the save fails
		if (!flushed() && step == 0) {
			failed |= ZEROIZE_FAIL_SETTINGS;
		}
	}
	if (cleanup) {
		return failed;
	}
	// 4. RAM: the radio core again (a key set meanwhile), what other features hold, the crash record's stack words
	radio_req_zeroize();
	zeroize_ram_hook();
	zeroize_otar_hook();
#if CONFIG_CRASH_LOG
	crash_clear();
#endif
	failed |= radio_cleared() ? 0 : ZEROIZE_FAIL_RADIO;
	return failed;
}

uint8_t zeroize_run(bool keys_only)
{
	return run(keys_only ? ZEROIZE_OWED_KEYS : ZEROIZE_OWED_ALL);
}

uint8_t zeroize_owed(void)
{
	return owed_kind(SETTINGS_FIELD(otar_wipe_pend));
}

static bool unfinished;		// zeroize_boot found a wipe owed and the radio came up with it still owed

bool zeroize_unfinished(void)
{
	return unfinished;
}

bool zeroize_boot(void)
{
	uint8_t pend = SETTINGS_FIELD(otar_wipe_pend), owed = owed_kind(pend);
	unfinished = false;
	if (owed == 0) {
		return false;
	}
	// As the wipe's job (ui_svc_zeroize.c): the restart when every step went. A step that failed leaves the radio
	// running and the mark in place, counted; the next start tries again, ZEROIZE_BOOT_TRIES starts in all. After
	// that the radio comes up as it is and says so: a flash that fails the same step every time is not worn further
	// at every start, and nothing is wiped behind the user's back for good. Only runs that came to their end count,
	// so cutting the power during a start's wipe never uses one up
	uint8_t failed = ZEROIZE_FAIL_SETTINGS;
	if ((uint8_t)(pend >> OWED_FAILS_SHIFT) < ZEROIZE_BOOT_TRIES) {
		failed = run(owed);
		if (failed == 0 && board.system != NULL && board.system->reboot != NULL) {
			board.system->reboot(HAL_REBOOT_NORMAL);
		}
	}
	unfinished = (failed & (uint8_t)~ZEROIZE_FAIL_RADIO) != 0;
	return true;
}
#endif
