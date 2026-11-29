// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN (keypin.h, docs/spec/key-pin.md)
#include "keypin/keypin.h"
#if CONFIG_KEY_PIN
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "settings/settings.h"
#include "support/sha256.h"

// The last wrong try's uptime, in RAM only. Until one is made since start-up the wait counts from start-up (uptime 0),
// so a restart neither resets the back-off nor makes it longer than it was
static uint32_t last_wrong_ms;

// Zeroes n octets so the compiler can't drop it as a dead store (a secret going out of scope)
static void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n-- > 0) {
		*v++ = 0;
	}
}

// noinline: its SHA-256 state (about 200 bytes with the digest) must not lie in the frame of keypin_try or keypin_set
// while they save the settings, a deep call on the UI task's stack (settings_flush)
__attribute__((noinline)) void keypin_hash(uint32_t salt, const char *pin, uint8_t len, uint8_t out[KEYPIN_HASH_LEN])
{
	static const char label[5] = { 'R', 'F', 'K', 'P', '1' };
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
	sha256_update(&h, &len, 1);		// "1234" and "12340000" can't share a hash
	sha256_update(&h, pin, len);
	sha256_final(&h, d);
	memcpy(out, d, KEYPIN_HASH_LEN);
	wipe(&h, sizeof(h));	// the PIN was in its block
	wipe(d, sizeof(d));
}

static uint8_t wrong_of(const settings_t *st)
{
	return (uint8_t)(st->kp_flags >> SETTINGS_KP_WRONG_SHIFT);
}

static void set_wrong(settings_t *st, uint8_t n)
{
	n = n > KEYPIN_WRONG_MAX ? KEYPIN_WRONG_MAX : n;
	st->kp_flags = (uint8_t)((st->kp_flags & ~(0x0Fu << SETTINGS_KP_WRONG_SHIFT)) | (n << SETTINGS_KP_WRONG_SHIFT));
}

static bool have_store(void);

bool keypin_set(const char *pin, uint8_t len)
{
	if (!keypin_valid(pin, len) || keypin_lost()) {
		return false;	// (lost: no new PIN over keys an older one guarded, spec 5.1; the UI never comes here then)
	}
	uint8_t h[KEYPIN_HASH_LEN], old_hash[KEYPIN_HASH_LEN];
	settings_t *st = settings_begin();
	// Not random (the HAL has none): the uptime mixed into the last salt, so each setting differs (spec 2)
	uint32_t old_salt = st->kp_salt, salt = (old_salt ^ hal_millis()) * 2654435761u + 0x7F4A7C15u;
	uint8_t old_flags = st->kp_flags;
	if (salt == old_salt) {
		salt++;		// the save is checked by the salt (below)
	}
	memcpy(old_hash, st->kp_hash, sizeof(old_hash));
	keypin_hash(salt, pin, len, h);
	st->kp_salt = salt;
	memcpy(st->kp_hash, h, sizeof(h));
	st->kp_flags = SETTINGS_KP_SET;		// the wrong count 0
	settings_end(hal_millis());
	// In the flash before "Key PIN set" is said (spec 7): until 2026-11-29 the save was the delayed one, and a radio
	// switched off within it started with no PIN, or the old one. Not saved on a radio with a settings area: the PIN
	// is as it was, and the caller says so
	(void)settings_flush();
	bool saved = !have_store() || settings_u32_is_saved(offsetof(settings_t, kp_salt), salt);
	if (!saved) {
		st = settings_begin();
		st->kp_salt = old_salt;
		memcpy(st->kp_hash, old_hash, sizeof(old_hash));
		st->kp_flags = old_flags;
		settings_end(hal_millis());
	}
	wipe(h, sizeof(h));
	wipe(old_hash, sizeof(old_hash));
	keypin_note(keypin_is_set());
	return saved;
}

void keypin_clear(void)
{
	settings_t *st = settings_begin();
	st->kp_flags &= SETTINGS_KP_LOST;	// (only a wipe of the keys clears that one, spec 5.1)
	st->kp_salt = 0;
	memset(st->kp_hash, 0, sizeof(st->kp_hash));
	settings_end(hal_millis());
	(void)settings_flush();		// at once, as it is set: a save that fails leaves the PIN in the flash, never half
	keypin_note(false);
}

void keypin_init(void)
{
	keypin_lock();
	keypin_note(keypin_is_set() || keypin_lost());
}

#if CONFIG_ZEROIZE
// The settings were lost with keys still stored (spec 5.1): locked as with a PIN set, and no PIN opens it
bool keypin_lost(void)
{
	return (SETTINGS_FIELD(kp_flags) & SETTINGS_KP_LOST) != 0;
}

bool keypin_lost_suspect(void)
{
	settings_stats_t s;
	settings_get_stats(&s);
	return s.lost || keypin_lost();
}

void keypin_lost_check(bool keys)
{
	settings_stats_t s;
	settings_get_stats(&s);
	settings_t *st = settings_begin();
	if (!keys) {
		st->kp_flags &= (uint8_t)~SETTINGS_KP_LOST;	// nothing left to guard: a radio as new
	} else if (s.lost) {
		st->kp_flags |= SETTINGS_KP_LOST;	// in the first record saved after such a load: it outlives the restart
	}
	bool lost = (st->kp_flags & SETTINGS_KP_LOST) != 0;
	settings_end_soon(hal_millis());
	keypin_note(keypin_is_set() || lost);
}
#endif

// A read, not a change: the UI asks every frame (its status) and at every push into the key screens
bool keypin_is_set(void)
{
	return (SETTINGS_FIELD(kp_flags) & SETTINGS_KP_SET) != 0;
}

uint8_t keypin_wrong(void)
{
	return (uint8_t)(SETTINGS_FIELD(kp_flags) >> SETTINGS_KP_WRONG_SHIFT);
}

uint32_t keypin_wait_ms(uint32_t now_ms)
{
	return keypin_wait_left(keypin_wrong(), last_wrong_ms, now_ms);
}

_Static_assert(offsetof(settings_t, kp_salt) == offsetof(settings_t, kp_flags) + 4u, "kp_flags and kp_reserved: a word");

uint8_t keypin_wipe_after(void)
{
	return (uint8_t)SETTINGS_FIELD(kp_wipe);
}

bool keypin_set_wipe_after(uint8_t n)
{
	if (n != 0 && n != 5u && n != 10u) {
		return false;	// below the back-off's free tries a slip of the finger would wipe; above 15 isn't counted
	}
	settings_t *st = settings_begin();
	st->kp_wipe = n;
	settings_end(hal_millis());
	return true;
}

// Whether the settings in force and the newest record in the flash both hold kp_flags as flags (with kp_wipe as it
// is; kp_reserved is 0)
static bool count_stored(uint8_t flags)
{
	const uint8_t b[4] = { flags, keypin_wipe_after(), 0, 0 };
	uint32_t w;
	memcpy(&w, b, sizeof(w));
	return settings_u32_is_saved(offsetof(settings_t, kp_flags), w);
}

// A settings area to save to (none: the settings, and the PIN with them, live in RAM until the restart)
static bool have_store(void)
{
	settings_stats_t s;
	settings_get_stats(&s);
	return s.load != SETTINGS_RAM && s.load != SETTINGS_FOREIGN;
}

keypin_result_t keypin_try(const char *pin, uint8_t len, uint32_t now_ms)
{
	uint8_t want[KEYPIN_HASH_LEN], got[KEYPIN_HASH_LEN];
	settings_t *st = settings_begin();
	bool set = (st->kp_flags & SETTINGS_KP_SET) != 0;
	uint8_t wrong = wrong_of(st);
	uint32_t salt = st->kp_salt;
	bool wait = keypin_wait_left(wrong, last_wrong_ms, now_ms) != 0;
	memcpy(want, st->kp_hash, sizeof(want));
	if (set && !wait) {
		set_wrong(st, (uint8_t)(wrong + 1u));	// counted as wrong before it is looked at (below)
	}
	uint8_t counted = st->kp_flags;
	settings_end(hal_millis());
	if (!set) {
		wipe(want, sizeof(want));
		return KEYPIN_NOT_SET;
	}
	if (wait) {
		wipe(want, sizeof(want));
		return KEYPIN_WAIT;	// not even hashed: the back-off is what limits the tries
	}
	// The try is in the flash before the PIN is compared (spec 4): whoever cuts the power the moment the radio says
	// "wrong" (the screen, the debug link's keypin.unlocked) finds it counted at the next start. settings_flush writes
	// and reads back before it returns; under a detour's hold it stores these fields alone and says false, so the
	// record is what is asked. Not stored on a radio that has a settings area: not compared, and not counted either
	(void)settings_flush();
	if (!count_stored(counted) && have_store()) {
		wipe(want, sizeof(want));
		st = settings_begin();
		if (st->kp_flags == counted) {
			set_wrong(st, wrong);
		}
		settings_end(hal_millis());
		return KEYPIN_UNSAVED;
	}
	uint8_t diff = 1;
	if (keypin_valid(pin, len)) {
		keypin_hash(salt, pin, len, got);
		diff = 0;
		for (unsigned i = 0; i < KEYPIN_HASH_LEN; i++) {
			diff |= (uint8_t)(want[i] ^ got[i]);	// constant time: a timing gives nothing away
		}
		wipe(got, sizeof(got));
	}
	wipe(want, sizeof(want));
	if (diff == 0) {
		st = settings_begin();
		set_wrong(st, 0);
		// At the next settings poll: a power cut before it leaves one wrong try counted, never one too few
		settings_end_soon(hal_millis());
		return KEYPIN_RIGHT;
	}
	last_wrong_ms = now_ms;		// counted and stored above
	// Wipe after N wrong PINs (spec 4.1): this was the Nth in a row. The mark of a keys-only wipe owed (settings
	// otar_wipe_pend, in every build with the wipe: a radio that starts with it wipes then, zeroize_boot, and only
	// the wipe clears it) is in the flash before the caller is told, so cutting the power now doesn't save the keys.
	// A whole wipe a net control is owed (2) stays one. The count stays at N: the wipe starts it again when it is
	// done (zeroize_run), not this try, so a cut before the wipe can't buy N fresh tries with no wait (until
	// 2026-11-29 the count went to 0 here; under a detour's hold the mark is stored with the count, settings.c)
	st = settings_begin();
	uint8_t limit = st->kp_wipe;
	bool wipe_now = limit != 0 && wrong_of(st) >= limit;
	if (wipe_now) {
#if CONFIG_ZEROIZE
		// (bits 4-7 count the runs of an owed wipe that failed, zeroize.md 4.6: a whole wipe stays one with its
		// count, anything else becomes a keys-only wipe owed afresh)
		if ((st->otar_wipe_pend & 0x0Fu) != 2u) {
			st->otar_wipe_pend = 1u;
		}
		st->zz_why = SETTINGS_WHY_PIN;	// said at the next start (zeroize.md 4.7)
		// Radio silence ends with this wipe (radio-silence.md 4): its Off is behind the PIN nobody has, and the
		// keys-only wipe keeps the PIN. Stored with the mark, so the wipe a restart runs ends it too; the UI tells
		// the radio core, which holds its own copy until the restart
		st->rs_flags &= (uint8_t)~SETTINGS_RS_SILENCE;
#endif
	}
	settings_end(hal_millis());
	if (wipe_now) {
		(void)settings_flush();
		return KEYPIN_WIPE;
	}
	return KEYPIN_WRONG;
}
#endif
