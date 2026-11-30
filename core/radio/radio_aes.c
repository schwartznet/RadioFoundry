// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
#include "config.h"
#if CONFIG_DMR_AES
#include <string.h>
#include "board.h"
#include "codeplug/codeplug_records.h"
#include "dmr/dmrAes.h"
#include "dmr/dmrArc4.h"
#include "dmr/dmrData.h"
#include "dmr/dmrPrivacy.h"
#include "radio/radio.h"
#include "radio/radio_aes.h"
#include "settings/settings.h"
#if CONFIG_OTAR
#include "otar/otar_keys.h"
#include "storage/storage.h"
#include "support/utc_clock.h"
#include "hal_rtc.h"
#if CONFIG_SATELLITE_TLE
#include "position/position.h"
#endif
#endif

static dmrAesState_t channel_keys;
static uint16_t channel_key_ref;
static uint8_t channel_key_alg;
static uint8_t channel_key_system;
static bool channel_tx_allowed;
static dmrAesSeq_t aes_seq;		// the radio's MI sequence, every key

#if CONFIG_OTAR
// OTAR keysets (docs/spec/otar.md 8): the radio task's copy of settings_t.otar, written back on every change
static otar_keys_t otar;
static bool prev_live;			// the previous keyset is in its overlap (RAM: a restart ends it)
static uint32_t prev_end_ms;
// The previous keyset's keys after its overlap (OTAR_F_OWED, otar.md 37). owed_live: waiting for the next key's store
// to remove them, since owed_ms; owed_wait: given to the erase queue. Neither (after a restart): erased at once
static bool owed_live, owed_wait;
static uint32_t owed_ms;
static uint32_t gps_ms;			// when the GPS time was last taken
static uint8_t rtc_check;		// the board's clock after a start: 0 not read, 1 read once, 2 done
static int64_t rtc_first_s;		// its first read, and when
static uint32_t rtc_first_ms;
static uint32_t rtc_set_ms;		// when this radio last set it from GPS (0: not since the start)

#define RTC_KEEP_MS	(6u * 3600u * 1000u)	// GPS sets the board's clock again after this
#define RTC_CHECK_MS	3000u	// the board's clock is read twice this far apart: it must have counted that time
#define OTAR_TIME_MOVE_S	(48 * 3600)	// a net control's TIME moves a clock it set at most this far (otar.md 7.4)

// The board's real-time clock (hal_rtc.h): set from a GPS or hand-set time, and marked as holding UTC
static void rtc_keep(int64_t unix_s, uint32_t now_ms)
{
	if (!hal_rtc_set(unix_s))
		return;
	rtc_set_ms = now_ms | 1u;
	settings_t *st = settings_begin();
	bool mark = st->otar_rtc != 1u;
	st->otar_rtc = 1;
	settings_end(mark ? now_ms : 0);
}
// The previous keyset's keys to erase, by the housekeeping task (a storage job). failed: the keys whose record is still
// there after the job (a flash error): queued again (radio_aes_poll)
static struct {
	volatile bool posted;
	uint8_t system, n;
	uint8_t kids[OTAR_CKRS];
	uint8_t failed[OTAR_CKRS], nfailed;
	volatile bool done;	// a job ran (posted went false): poll looks at failed and the saved pending key
	uint8_t sweep;		// ... and OTAR's leftovers in system after the kids (otar.md 39): SWEEP_*
} erase;
// The sweep of keys OTAR stored that nothing names (codeplug_traffic_sweep), with every erase job and every store
// (SWEEP_UNNAMED: the keysets' and the owed keys stay); a job of its own at the start, and out of the net (SWEEP_ALL:
// every one of the system)
enum { SWEEP_NONE, SWEEP_UNNAMED, SWEEP_ALL };
static uint8_t sweep_due;

static uint16_t next_heard;		// calls heard under the next keyset's key (radio_otar_view_t.next_heard)
static uint32_t next_heard_mi;		// ... the last one's MI: a call counts once
static uint8_t deferred_lost;		// requests held over an over that found no room (radio_otar_view_t.defer_lost)

static void otar_save(uint32_t now_ms)
{
	settings_t *st = settings_begin();
	st->otar = otar;
	settings_end(now_ms);
}

// Keys named by no keyset any more (a withdrawn next keyset, a next keyset replaced by another key ID), erased once
// no other erase is running (radio_aes_poll): a key thought compromised must not stay in the codeplug
static uint8_t erase_q[OTAR_CKRS * 2u];
static uint8_t erase_qn;

static uint8_t erase_sys;	// the system the queued keys are of: kept when key updates are turned off with keys queued

static void erase_later(uint8_t kid)
{
	if (otar_on(&otar))
		erase_sys = otar_system(&otar);
	for (uint8_t i = 0; i < erase_qn; i++)
		if (erase_q[i] == kid)
			return;
	if (erase_qn < sizeof erase_q)
		erase_q[erase_qn++] = kid;
}

_Static_assert(4u * OTAR_CKRS <= CODEPLUG_TRAFFIC_KEEP, "otar_named: the owed keys and three keysets' of every CKR");

// The key IDs the keysets k name, and the keys owed an erase, when k manages system: what a sweep of OTAR's keys leaves
// (codeplug_traffic_sweep, otar.md 39). False when k doesn't manage it
static bool otar_named(const otar_keys_t *k, uint8_t system, uint8_t keep[CODEPLUG_TRAFFIC_KEEP], uint8_t *n)
{
	if (!otar_on(k) || otar_system(k) != system)
		return false;
	static const uint8_t which[] = { OTAR_ACTIVE, OTAR_NEXT, OTAR_PREV };
	uint8_t nk = otar_owed(k, keep);
	for (unsigned w = 0; w < sizeof which; w++)
		for (uint8_t ckr = 1; ckr <= OTAR_CKRS; ckr++)
			nk = (uint8_t)(nk + otar_kid(k, which[w], ckr, &keep[nk]));
	*n = nk;
	return true;
}

static void erase_job(void *ctx)
{
	(void)ctx;
	uint8_t probe[32];
	erase.nfailed = 0;
	for (uint8_t j = 0; j < erase.n; j++) {
		// Removed, or not there: done. Still there after a refused remove: failed, tried again
		if (!codeplug_traffic_key_remove(erase.system, DMR_AES_ALG_AES256, erase.kids[j]) &&
		    codeplug_traffic_key(erase.system, DMR_AES_ALG_AES256, erase.kids[j], probe, sizeof probe) > 0)
			erase.failed[erase.nfailed++] = erase.kids[j];
	}
	memset(probe, 0, sizeof probe);
	// ... and with them the keys OTAR stored that nothing names (otar.md 39): what the saved keysets name and the keys
	// owed stay (their erase folds into the next store, 37); out of the net none does. None goes when key updates
	// went off or moved to another system meanwhile
	{
		settings_t *st = settings_begin();
		const otar_keys_t k = st->otar;
		settings_end(0);
		uint8_t keep[CODEPLUG_TRAFFIC_KEEP], nk = 0;
		bool all = erase.sweep == SWEEP_ALL;
		if ((all || otar_named(&k, erase.system, keep, &nk)) &&
		    codeplug_traffic_sweep(erase.system, DMR_AES_ALG_AES256, all ? NULL : keep, nk) < 0 && all)
			sweep_due = SWEEP_ALL;	// a flash error: tried again
		erase.sweep = SWEEP_NONE;
	}
	erase.n = 0;
	erase.done = true;
	erase.posted = false;
}

// A key saved as still to erase (settings otar_erase), so a power loss before the erase can't leave it: a withdrawn
// key, or one the keysets are about to forget (forget_keys). [1] its key ID; [0] its system + 2 (erase_sys, set by
// the erase_later before this), so a start with key updates off, or on for another system, erases it where it is.
// 1: a mark of a build before 2026-11-29, or system 254: the managed system's, as it was. 0: none
static void erase_mark(uint8_t kid, bool pending, uint32_t now_ms)
{
	uint8_t on = !pending ? 0u : erase_sys <= 253u ? (uint8_t)(erase_sys + 2u) : 1u;
	settings_t *st = settings_begin();
	bool change = st->otar_erase[0] != on || (pending && st->otar_erase[1] != kid);
	st->otar_erase[0] = on;
	st->otar_erase[1] = pending ? kid : 0u;
	settings_end(change ? now_ms : 0);
}

// Keys the keysets are about to forget while they are still in the codeplug: the previous keyset's at a changeover
// inside its overlap or before its owed erase ran, the owed ones when key updates are started again, turned off or
// reset. Queued, and named by the saved erase mark in the settings record that forgets them (otar.md 37, 38): the mark
// goes when the erase job has run (erase_poll), and a start that finds it erases the key. Until 2026-11-29 only the
// queue in RAM named them, and a power cut in the second before the job left the key with nothing naming it. The
// mark holds one key: with more than one CKR in use the others are in the queue alone
static void forget_keys(const uint8_t *kids, uint8_t n, uint32_t now_ms)
{
	for (uint8_t i = 0; i < n; i++)
		erase_later(kids[i]);
	if (n != 0)
		erase_mark(kids[0], true, now_ms);
}

// Of the previous keyset's keys, those OTAR stored (CODEPLUG_TRAFFIC_F_OTAR), kept in kids; their count. Its overlap
// ending erases no other: keyset 1's key is the channel's own a join started on, loaded by hand, and stays the user's
// (otar.md 39). Until 2026-11-29 joining a net on a channel erased that key an hour after the first catch-up
static uint8_t otar_stored(uint8_t *kids, uint8_t n)
{
	uint8_t m = 0;
	for (uint8_t i = 0; i < n; i++)
		if (codeplug_traffic_key_otar(otar_system(&otar), DMR_AES_ALG_AES256, kids[i]))
			kids[m++] = kids[i];
	return m;
}

// The previous keyset ends: no longer heard, and its keys that no keyset still names erased from the codeplug. Through
// the queue (erase_later), as a withdrawn key: erased at a later poll, after an erase still running, and asked again
// while the job slot is taken. Until 2026-11-28 the keys stayed for good when the slot was taken at that moment, and a
// changeover during a running erase overwrote the previous keyset's key IDs before they were erased (otar.md 32)
static void drop_prev(uint32_t now_ms)
{
	uint8_t kids[OTAR_CKRS];
	prev_live = false;
	owed_live = owed_wait = false;
	uint8_t n = otar_stored(kids, otar_drop_prev(&otar, kids));
	forget_keys(kids, n, now_ms);
	otar_save(now_ms);
}

static bool erase_poll(uint32_t now_ms);

// The keys owed are gone from the codeplug: the saved mark goes
static void owed_clear(uint32_t now_ms)
{
	uint8_t kids[OTAR_CKRS];
	owed_live = owed_wait = false;
	(void)otar_drop_prev(&otar, kids);
	otar_save(now_ms);
}

// The keys owed an erase (OTAR_F_OWED) erased now, alone. The mark stays in the settings until they are gone
// (otar_poll), so a power cut on the way can't leave them: the next start erases them
static void owed_now(void)
{
	uint8_t kids[OTAR_CKRS];
	uint8_t n = otar_stored(kids, otar_owed(&otar, kids));
	for (uint8_t i = 0; i < n; i++)
		erase_later(kids[i]);
	owed_live = false;
	owed_wait = true;
}

// ... when the keysets are started again, stopped or reset right after: nothing of them will name those keys
static void owed_out(uint32_t now_ms)
{
	uint8_t kids[OTAR_CKRS];
	uint8_t n = otar_stored(kids, otar_owed(&otar, kids));
	owed_live = owed_wait = false;
	forget_keys(kids, n, now_ms);
}

// The previous keyset's overlap ends: no call is heard under it from now. Its keys are owed an erase, saved as such
// (otar.md 37). wait: the erase may wait OTAR_OWED_MS for the next key's store, which then removes them in its own
// rewrite of the sector (owed_ids), one rewrite per rekey on an hourly schedule instead of two; else they go now
static void retire_prev(uint32_t now_ms, bool wait)
{
	prev_live = false;
	owed_live = owed_wait = false;
	if (otar_retire_prev(&otar)) {
		(void)codeplug_traffic_owed_done();	// nothing left over from an earlier store
		owed_live = true;
		owed_ms = now_ms;
		if (!wait)
			owed_now();
	}
	otar_save(now_ms);
}

_Static_assert(OTAR_CKRS <= CODEPLUG_TRAFFIC_OWED,
	       "owed_ids: otar_owed writes up to OTAR_CKRS key IDs into the store's list");

// codeplug_traffic_owed: what a store may remove with its own write, from the saved keysets as they are at the store
// (a wipe or a keyset started again in between leaves nothing owed). Runs on the housekeeping task
// ... and what its keysets name, which the store's sweep of OTAR's keys leaves (otar.md 39)
static uint8_t owed_ids(uint8_t system, uint8_t alg, uint8_t ids[CODEPLUG_TRAFFIC_OWED], uint8_t keep[CODEPLUG_TRAFFIC_KEEP],
			uint8_t *nkeep)
{
	settings_t *st = settings_begin();
	const otar_keys_t k = st->otar;
	settings_end(0);
	if (alg != DMR_AES_ALG_AES256 || !otar_named(&k, system, keep, nkeep))
		return 0;
	return otar_owed(&k, ids);
}

static void change_over(uint32_t now_ms)
{
	if (otar.flags & (OTAR_F_PREV | OTAR_F_OWED))
		drop_prev(now_ms);	// an older previous keyset: its overlap is cut short, its keys go now
	if (!otar_change_over(&otar))
		return;
	prev_live = true;
	prev_end_ms = now_ms + OTAR_GRACE_MS;
	otar_save(now_ms);
}

static bool clock_minutes(uint32_t now_ms, uint32_t *min)
{
	int64_t s;
	if (!utc_clock_now(now_ms, &s, NULL))
		return false;
	*min = otar_minutes(s);
	return *min != 0;
}

// Between overs: the GPS time taken once a minute, a due changeover made, the overlap ended. True: the keys changed
static bool otar_poll(uint32_t now_ms)
{
	// After a restart: the board's clock, when this firmware set it, and only when it counts. Read twice RTC_CHECK_MS
	// apart, it must have moved on by that time (within a second): a clock chip that holds a time but doesn't run
	// (seen on a radio, otar.md 20) is left out and the radio waits for GPS
	if (rtc_check == 0) {
		rtc_check = 2;
		if (SETTINGS_FIELD(otar_rtc) == 1u && hal_rtc_get(&rtc_first_s)) {
			rtc_first_ms = now_ms;
			rtc_check = 1;
		}
	} else if (rtc_check == 1 && (uint32_t)(now_ms - rtc_first_ms) >= RTC_CHECK_MS) {
		rtc_check = 2;
		int64_t s;
		uint8_t src = UTC_SRC_NONE;
		int64_t had;
		bool clock = utc_clock_now(now_ms, &had, &src);
		if (hal_rtc_get(&s) && !(clock && src == UTC_SRC_GPS)) {
			int64_t counted = s - rtc_first_s, passed = (int64_t)((now_ms - rtc_first_ms) / 1000u);
			if (counted >= passed - 1 && counted <= passed + 1)
				utc_clock_set(s, now_ms, UTC_SRC_RTC);
		}
	}
#if CONFIG_SATELLITE_TLE
	if (gps_ms == 0 || (uint32_t)(now_ms - gps_ms) >= 60000u) {
		uint32_t d, t;
		gps_ms = now_ms | 1u;
		if (position_utc_fields(&d, &t, now_ms)) {
			// ddmmyy and hhmmss, as the GPS sends them
			uint32_t m = otar_from_civil((uint16_t)(2000u + d % 100u), (uint8_t)((d / 100u) % 100u),
						     (uint8_t)(d / 10000u), (uint8_t)(t / 10000u), (uint8_t)((t / 100u) % 100u));
			if (m != 0) {
				int64_t s = OTAR_EPOCH_UNIX + (int64_t)m * 60 + (int64_t)(t % 100u);
				utc_clock_set(s, now_ms, UTC_SRC_GPS);
				if (rtc_set_ms == 0 || (uint32_t)(now_ms - rtc_set_ms) >= RTC_KEEP_MS)
					rtc_keep(s, now_ms);
			}
		}
	}
#else
	(void)gps_ms;
#endif
	utc_clock_keep(now_ms);		// carried over the millisecond clock's wrap (49.7 days)
	if (!otar_on(&otar))
		return erase_poll(now_ms);	// keys queued when key updates were turned off still go
	uint32_t min = 0;
	bool clock_ok = clock_minutes(now_ms, &min);
	if (otar_due(&otar, clock_ok, min)) {
		change_over(now_ms);
		return true;
	}
	// The overlap's end. In a net the old key's erase waits for the next key's store (retire_prev); a radio in no net
	// (key updates by hand, or it left) has no key coming: its old key goes now
	if (prev_live && (int32_t)(now_ms - prev_end_ms) >= 0) {
		retire_prev(now_ms, (SETTINGS_FIELD(otar_net.flags) & OTAR_NET_IN) != 0);
		return true;
	}
	if (!prev_live && (otar.flags & OTAR_F_PREV)) {
		retire_prev(now_ms, false);	// held from before a restart
		return true;
	}
	if (otar.flags & OTAR_F_OWED) {
		if (!owed_live && !owed_wait) {
			owed_now();	// owed from before a restart (a power cut between the overlap's end and the erase)
		} else if (owed_live && codeplug_traffic_owed_done()) {
			owed_clear(now_ms);	// the next key's store removed them
		} else if (owed_live && ((uint32_t)(now_ms - owed_ms) >= OTAR_OWED_MS ||
					 !(SETTINGS_FIELD(otar_net.flags) & OTAR_NET_IN))) {
			owed_now();	// no key came in time, or the radio left its net: erased alone
		}
	}
	return erase_poll(now_ms);
}

static bool erase_poll(uint32_t now_ms)
{
	// A finished job: its failed keys queued again; the saved withdrawn key cleared once erased (nothing queued for it)
	if (erase.done && !erase.posted) {
		erase.done = false;
		for (uint8_t i = 0; i < erase.nfailed; i++)
			erase_later(erase.failed[i]);
		erase.nfailed = 0;
		settings_t *st = settings_begin();
		uint8_t pend = st->otar_erase[0], pk = st->otar_erase[1];
		settings_end(0);
		bool queued = false;
		for (uint8_t i = 0; i < erase_qn; i++)
			queued |= erase_q[i] == pk;
		if (pend && !queued)
			erase_mark(0, false, now_ms);
	}
	// Keys queued by DROP_NEXT and NEXT_AT (erase_later), one erase at a time; a key a keyset names again stays
	if ((erase_qn != 0 || sweep_due != SWEEP_NONE) && !erase.posted) {
		if (sweep_due == SWEEP_UNNAMED && otar_on(&otar))
			erase_sys = otar_system(&otar);
		erase.system = erase_sys;
		erase.n = 0;
		// One job takes OTAR_CKRS keys; the rest stay queued for the job after it (until 2026-11-29 they were dropped)
		uint8_t left = 0;
		for (uint8_t i = 0; i < erase_qn; i++) {
			uint8_t k = erase_q[i], have;
			bool named = (otar_kid(&otar, OTAR_ACTIVE, 1, &have) && have == k) ||
				     (otar_kid(&otar, OTAR_NEXT, 1, &have) && have == k) ||
				     (otar_kid(&otar, OTAR_PREV, 1, &have) && have == k);
			if (named)
				continue;
			if (erase.n < OTAR_CKRS)
				erase.kids[erase.n++] = k;
			else
				erase_q[left++] = k;
		}
		erase_qn = left;
		if (erase.n != 0 || sweep_due != SWEEP_NONE) {
			erase.posted = true;
			erase.sweep = sweep_due;
			sweep_due = SWEEP_NONE;
			if (!storage_job_post(erase_job, NULL)) {
				erase.posted = false;	// asked again at the next poll
				sweep_due = erase.sweep;
				erase.sweep = SWEEP_NONE;
				for (uint8_t i = 0; i < erase.n; i++)
					erase_later(erase.kids[i]);
				erase.n = 0;
			}
		}
	}
	// The keys owed, erased alone: the mark goes once nothing of it is queued, running or failed
	if (owed_wait && (otar.flags & OTAR_F_OWED) && erase_qn == 0 && !erase.posted && !erase.done)
		owed_clear(now_ms);
	return false;
}

// Requests held over an over (radio_aes_otar_defer). A net control asks to change over right as its last CHANGEOVER
// copy goes out, and a member to make a stored key next while traffic may be on: neither may be lost
#define OTAR_DEFER	4u
static struct {
	uint8_t op;
	uint32_t value;
} deferred[OTAR_DEFER];
static uint8_t deferred_n;

static bool otar_request(uint8_t op, uint32_t value, const channel_t *ch, uint32_t now_ms);

// In the order asked: a request that comes after the over, before the held ones are made (radio_aes_poll), goes
// behind them. A DROP_NEXT made before the NEXT_AT it follows would find nothing to drop, and the key would become
// the next keyset after the engine gave it up (otar.md 32)
bool radio_aes_otar_request(uint8_t op, uint32_t value, const channel_t *ch, uint32_t now_ms)
{
	if (deferred_n != 0 && op != RADIO_OTAR_CLOCK && op != RADIO_OTAR_TIME) {
		radio_aes_otar_defer(op, value);
		return false;
	}
	return otar_request(op, value, ch, now_ms);
}

static bool otar_request(uint8_t op, uint32_t value, const channel_t *ch, uint32_t now_ms)
{
	uint32_t min = 0;
	switch (op) {
	case RADIO_OTAR_START:
		if (ch->kind != CODEPLUG_KIND_DMR_AES)
			return false;
		prev_live = false;
		owed_out(now_ms);	// keys still owed an erase go now: the keysets below forget them
		otar_start(&otar, ch->system, (uint8_t)value);
		break;
	case RADIO_OTAR_FORGET: {
		// Out of the net (otar.md 39): its keys go. Every key OTAR stored in the system (marked), and the active and next
		// keysets' keys, marked or not (stored before the mark), the active one first: the saved erase mark names it
		// over a power cut. Not keyset 1's: that is the channel's own key key updates started on, the user's
		if (!otar_on(&otar))
			return false;
		uint8_t kids[2], n = 0;
		prev_live = false;
		owed_out(now_ms);
		if (otar.ks_active != 1u)
			n = (uint8_t)(n + otar_kid(&otar, OTAR_ACTIVE, 1, &kids[n]));
		n = (uint8_t)(n + otar_kid(&otar, OTAR_NEXT, 1, &kids[n]));
		forget_keys(kids, n, now_ms);
		erase_sys = otar_system(&otar);
		sweep_due = SWEEP_ALL;
		otar_stop(&otar);
		break;
	}
	case RADIO_OTAR_STOP:
		prev_live = false;
		owed_out(now_ms);
		otar_stop(&otar);
		break;
	case RADIO_OTAR_NEXT: {
		// value: the key ID in bits 0-7, the minutes to the changeover in bits 8-23 (0: by hand)
		uint32_t mins = (value >> 8) & 0xFFFFu;
		if (mins != 0 && !clock_minutes(now_ms, &min))
			return false;	// no clock to change over by
		if (!otar_set_next(&otar, 1, (uint8_t)value, mins != 0 ? min + mins : 0, mins != 0))
			return false;
		break;
	}
	case RADIO_OTAR_NEXT_AT: {
		uint32_t at = value >> 8;	// UTC minutes since 2026, 24 bits: 31 years
		uint8_t old;
		bool replaced = otar_kid(&otar, OTAR_NEXT, 1, &old) && old != (uint8_t)value;
		if (!otar_set_next(&otar, 1, (uint8_t)value, at, at != 0))
			return false;
		if (replaced)
			erase_later(old);	// the next keyset's old key, named by no keyset now
		break;
	}
	case RADIO_OTAR_CLEAR_NEXT:
		otar_clear_next(&otar);
		break;
	case RADIO_OTAR_DROP_NEXT:
		// A WITHDRAW (otar.md 7.9): the next keyset dropped, only the one named, and its key erased from the codeplug
		// (the key ID is free again). The active and previous keysets never name it: a REKEY refuses a key ID in use
		if (!(otar.flags & OTAR_F_NEXT) || otar.kid_next[0] != (uint8_t)value)
			return false;
		otar_clear_next(&otar);
		erase_later((uint8_t)value);	// erased at the next poll, after any erase still running
		erase_mark((uint8_t)value, true, now_ms);	// kept until erased, over a restart too
		break;
	case RADIO_OTAR_NEXT_KS:
		// The net's keyset number for the next keyset (otar.md 7.1): only above the active one, so a radio never goes
		// back to an older keyset
		// ... with the rank of the backup net control that sent the key (bits 16-18, OTAR_F_BY_MASK; otar.md 36)
		if (!(otar.flags & OTAR_F_NEXT) || (value >> OTAR_NEXT_KS_BY_SHIFT) > 7u ||
		    !otar_ks_newer((uint16_t)value, otar.ks_active))
			return false;
		otar.ks_next = (uint16_t)value;
		otar.flags = (uint8_t)((otar.flags & (uint8_t)~OTAR_F_BY_MASK) |
				       ((value >> OTAR_NEXT_KS_BY_SHIFT) << OTAR_F_BY_SHIFT));
		break;
	case RADIO_OTAR_NOW:
		if (!(otar.flags & OTAR_F_NEXT))
			return false;
		change_over(now_ms);
		return true;	// saved by change_over
	case RADIO_OTAR_RESET: {
		// A radio that joined again after a silent revoke (otar.md 7.12): the net's active keyset, whatever this radio's
		// numbers were, and every other key it held erased (a throwaway among them)
		uint8_t kid = (uint8_t)value, old;
		uint16_t ks = (uint16_t)(value >> 8);
		if (!otar_on(&otar) || ks == 0)
			return false;
		// OTAR_RESET_KEEP_NEXT: a member that was behind takes the net's active key while it holds the key of an open
		// rekey run as its next keyset (otar.md 7.1). That one stays, with its number and changeover, so the radio
		// changes over with the net; and never back to a number below the active one (the request can come late)
		const otar_keys_t was = otar;
		bool keep = false;
		if (value & OTAR_RESET_KEEP_NEXT) {
			if (otar_ks_newer(was.ks_active, ks))
				return false;
			keep = (was.flags & OTAR_F_NEXT) && otar_ks_newer(was.ks_next, ks) && was.kid_next[0] != kid;
		}
		static const uint8_t which[] = { OTAR_ACTIVE, OTAR_NEXT, OTAR_PREV };
		for (unsigned i = 0; i < sizeof which; i++)
			if (otar_kid(&otar, which[i], 1, &old) && old != kid && !(keep && old == was.kid_next[0]))
				erase_later(old);
		uint8_t system = otar_system(&otar);
		prev_live = false;
		owed_out(now_ms);	// (the queue never erases a key a keyset names: not kid)
		otar_start(&otar, system, kid);
		otar.ks_active = ks;
		if (keep) {
			(void)otar_set_next(&otar, 1, was.kid_next[0], was.changeover, (was.flags & OTAR_F_OWN_CLOCK) != 0);
			otar.ks_next = was.ks_next;
		}
		break;
	}
	case RADIO_OTAR_DROP_PREV:
		// A silent revoke (otar.md 7.12): the key this radio changed over from goes at once, not after the overlap
		if (otar.flags & OTAR_F_OWED)
			owed_now();	// its overlap was over and its erase waited for the next key (otar.md 37): now
		if (!(otar.flags & OTAR_F_PREV))
			return false;
		retire_prev(now_ms, false);
		return true;	// saved by retire_prev
	case RADIO_OTAR_CLOCK:
		utc_clock_set((int64_t)value, now_ms, UTC_SRC_HAND);
		rtc_keep((int64_t)value, now_ms);
		return false;
	case RADIO_OTAR_TIME: {
		// otar.md 7.4: only a radio with no clock but the net's takes it, and moves that one at most 48 hours. Not
		// kept in the board's clock: GPS, the board's clock or a time set by hand stays first
		int64_t had = 0;
		uint8_t src = UTC_SRC_NONE;
		bool clock = utc_clock_now(now_ms, &had, &src);
		int64_t d = (int64_t)value - had;
		if (!clock || (src == UTC_SRC_NET && d <= OTAR_TIME_MOVE_S && d >= -OTAR_TIME_MOVE_S))
			utc_clock_set((int64_t)value, now_ms, UTC_SRC_NET);
		return false;
	}
	default:
		return false;
	}
	otar_save(now_ms);
	return true;
}

bool radio_aes_otar_view(radio_otar_view_t *v, uint32_t now_ms)
{
	radio_otar_view_t n;
	memset(&n, 0, sizeof n);
	n.on = otar_on(&otar);
	n.system = otar_system(&otar);
	n.keyset = otar.ks_active;
	n.next_keyset = otar.ks_next;
	n.has_kid = otar_kid(&otar, OTAR_ACTIVE, 1, &n.kid);
	n.has_next = otar_kid(&otar, OTAR_NEXT, 1, &n.next_kid);
	n.has_prev = prev_live && otar_kid(&otar, OTAR_PREV, 1, &n.prev_kid);
	n.changeover = otar.changeover;
	n.by_clock = (otar.flags & OTAR_F_OWN_CLOCK) != 0;
	int64_t s;
	n.clock_ok = utc_clock_now(now_ms, &s, &n.clock_src);
	n.now_min = n.clock_ok ? otar_minutes(s) : 0;
	n.next_heard = next_heard;
	n.defer_lost = deferred_lost;
	bool changed = memcmp(&n, v, sizeof n) != 0;
	*v = n;
	return changed;
}

// Load the key ID's key of system into slot: false when the codeplug doesn't hold it
static bool load_slot(uint8_t slot, uint8_t system, uint8_t kid)
{
	uint8_t key[DMR_AES_KEY_BYTES];
	bool ok = codeplug_traffic_key(system, DMR_AES_ALG_AES256, kid, key, sizeof key) == sizeof key &&
		  dmrAesSetKey(&channel_keys, slot, DMR_AES_ALG_AES256, kid, key);
	dmrAesWipe(key, sizeof key);
	return ok;
}
#endif


static uint8_t radio_aes_alg(const channel_t *ch)
{
	return ch->aes_alg == DMR_ARC4_ALG || ch->aes_alg == DMR_AES_ALG_AES128 ? ch->aes_alg : DMR_AES_ALG_AES256;
}

void radio_aes_start(uint32_t saved)
{
	dmrAesSeqStart(&aes_seq, saved);	// TX waits for the next reservation
#if CONFIG_OTAR
	settings_t *st = settings_begin();
	otar = st->otar;
	uint8_t pend = st->otar_erase[0];
	uint8_t pk = st->otar_erase[1];
	settings_end(0);
	prev_live = false;	// a previous keyset kept over a restart is dropped at the first poll
	owed_live = owed_wait = false;	// ... and keys owed an erase go then
	sweep_due = otar_on(&otar) ? SWEEP_UNNAMED : SWEEP_NONE;	// ... and those OTAR stored that nothing names (39)
	codeplug_traffic_owed(owed_ids);
	if (pend != 0) {
		// A key whose erase a power loss cut short (radio_aes_poll checks no keyset names it), in the system the
		// mark names (erase_mark)
		erase_later(pk);
		if (pend >= 2u)
			erase_sys = (uint8_t)(pend - 2u);
	}
#endif
}

#if CONFIG_OTAR
// For the host test alone (nothing in the firmware calls it, so the linker drops it): the erase queue, a posted job's
// record and the requests held, as a power cut leaves them. radio_aes_start then reads the settings
void radio_aes_test_reset(void);
void radio_aes_test_reset(void)
{
	memset(&erase, 0, sizeof erase);
	erase_qn = 0;
	erase_sys = 0;
	deferred_n = 0;
}
#endif

uint8_t radio_aes_tx_deny(const channel_t *ch)
{
	if (!ch->aes_ref || channel_key_ref != ch->aes_ref || channel_key_alg != radio_aes_alg(ch) ||
	    channel_key_system != ch->system || !channel_tx_allowed)
		return TXDENY_AES_KEY;
	return aes_seq.left == 0 ? TXDENY_AES_WAIT : TXDENY_NONE;
}

#if CONFIG_OTAR
// The call stack's hook, and a count of the calls heard under the managed system's next keyset's key: nobody sends
// under it before the net changed over, so the OTAR engine asks its net control (otar.md 32). Once per call (its MI)
static bool call_hook(uint8_t ambe27[27], const struct dmr_crypt_pos *pos, bool tx, void *ctx)
{
	bool ok = dmrAesCallHook(ambe27, pos, tx, ctx);
	uint8_t kid;
	if (ok && !tx && otar_on(&otar) && channel_key_system == otar_system(&otar) && otar_kid(&otar, OTAR_NEXT, 1, &kid) &&
	    pos->key_id == kid && pos->mi != next_heard_mi) {
		next_heard_mi = pos->mi;
		next_heard++;
	}
	return ok;
}
#endif

typedef struct {
	int tx_id;		// the channel's TX key ID, -1 = none
	uint8_t next;		// the next free slot for another key
	uint8_t alg;		// the keys' algorithm (the channel's)
} load_ctx_t;

static bool load_key(uint16_t key_id, const uint8_t *key, int len, void *ctx)
{
	load_ctx_t *l = (load_ctx_t *)ctx;

	// The PI header carries 8 bits of key ID: a key past them can't be named by a call
	if (len != (int)dmrAesKeyBytes(l->alg) || key_id > 0xFF)
		return true;
	if ((int)key_id == l->tx_id) {
		dmrAesSetKey(&channel_keys, 0, l->alg, (uint8_t)key_id, key);
	} else if (l->next < DMR_AES_KEY_SLOTS) {
		dmrAesSetKey(&channel_keys, l->next++, l->alg, (uint8_t)key_id, key);
	}
	// Full: walk on only while the TX key may be still to come
	return l->next < DMR_AES_KEY_SLOTS || (l->tx_id >= 0 && channel_keys.keys[0].alg == 0);
}

bool radio_aes_configure(const channel_t *ch, dmr_call_config_t *cfg)
{
	// The call stack refuses an over it can't encrypt, even if it gets past the radio task's TX check.
	cfg->tx_crypt_required = ch->kind == CODEPLUG_KIND_DMR_AES;
	// Encrypted only: digital monitor (hear_all, set before) still plays everything, as it does other color codes
	cfg->listen.encrypted_only = radio_aes_enc_only(ch, cfg->listen.hear_all);
	if (!cfg->tx_crypt_required) {
		if (channel_key_ref != 0 || dmrAesHasKeys(&channel_keys)) {
			dmrAesClearKeys(&channel_keys);
			channel_key_ref = 0;
			channel_tx_allowed = false;
		}
		return false;
	}

	codeplug_system_t sys;
	uint8_t block[CODEPLUG_SYS_HDR];
	uint8_t alg = radio_aes_alg(ch);
	channel_tx_allowed = false;
	channel_key_ref = 0;
	channel_key_alg = alg;
	channel_key_system = ch->system;
	dmrAesClearKeys(&channel_keys);
	bool sys_ok = codeplug_system(ch->system, &sys, block, 0) >= 0 && sys.type == CODEPLUG_SYSTYPE_DMR_AES;
#if CONFIG_OTAR
	if (sys_ok && alg == DMR_AES_ALG_AES256 && ch->aes_ref && ch->aes_ref <= 256 && otar_on(&otar) &&
	    otar_system(&otar) == ch->system) {
		// A managed system (otar.md 8): the channel's reference is a CKR; TX with the active keyset's key, RX with
		// the active, the next and, through the overlap, the previous one, chosen by each call's key ID
		uint8_t ckr = otar_ckr(ch->aes_ref), kid;
		if (otar_kid(&otar, OTAR_ACTIVE, ckr, &kid) && load_slot(0, ch->system, kid)) {
			dmrAesSetTx(&channel_keys, 0);
			channel_key_ref = ch->aes_ref;
			channel_tx_allowed = (sys.flags & CODEPLUG_SYS_TX) != 0;
		}
		if (otar_kid(&otar, OTAR_NEXT, ckr, &kid))
			(void)load_slot(1, ch->system, kid);
		if (prev_live && otar_kid(&otar, OTAR_PREV, ckr, &kid))
			(void)load_slot(2, ch->system, kid);
	} else
#endif
	if (sys_ok) {
		// Every key of the system of the channel's algorithm (AES-256, AES-128 or ARC4): slot 0 for the channel's
		// TX key, the rest heard by the PI header's key ID
		load_ctx_t l = { .tx_id = ch->aes_ref && ch->aes_ref <= 256 ? (int)ch->aes_ref - 1 : -1, .next = 1,
				 .alg = alg };
		codeplug_traffic_keys(ch->system, alg, load_key, &l);
		if (dmrAesSetTx(&channel_keys, 0)) {
			channel_key_ref = ch->aes_ref;
			channel_tx_allowed = (sys.flags & CODEPLUG_SYS_TX) != 0;
		}
	}
	channel_keys.seq = &aes_seq;
	if (!dmrAesHasKeys(&channel_keys))
		return false;
#if CONFIG_OTAR
	cfg->crypt = call_hook;
#else
	cfg->crypt = dmrAesCallHook;
#endif
	cfg->crypt_ctx = &channel_keys;
	if (!dmrAesTxKey(&channel_keys, &cfg->tx_crypt_alg, &cfg->tx_crypt_key_id))
		return false;
	cfg->crypt_mi = dmrAesNewMi;
	cfg->tx_fid = DMR_PRIVACY_FID;
	cfg->tx_svc |= DMR_PRIVACY_SERVICE_OPTION;
	return true;
}

void radio_aes_wipe(void)
{
	dmrAesClearKeys(&channel_keys);	// keeps the MI sequence: positions already sent stay used
	channel_key_ref = 0;
	channel_key_system = 0;
	channel_tx_allowed = false;
}

bool radio_aes_enc_only(const channel_t *ch, bool monitor)
{
	return ch->kind == CODEPLUG_KIND_DMR_AES && (ch->aes_opts & CODEPLUG_AES_ENC_ONLY) != 0 && !monitor;
}

bool radio_aes_data_config(const channel_t *ch, bool monitor, dmrDataPrivacy_t *p)
{
	if (ch->kind != CODEPLUG_KIND_DMR_AES)
		return false;
	// AES-256 OFB, a new MI from the radio's sequence for every packet. Without the key no data packet goes, and none
	// is sent in the clear
	memset(p, 0, sizeof *p);
	// Encrypted only: clear packets dropped even without the key (13.3); digital monitor turns it off
	p->rxClearDrop = radio_aes_enc_only(ch, monitor);
	uint8_t alg, kid;
	// Packet data has an AES-256 form only: on an AES-128 or ARC4 channel it is held back, never sent in the clear
	if (!dmrAesTxKey(&channel_keys, &alg, &kid) || alg != DMR_AES_ALG_AES256) {
		p->mode = DMR_DATA_PRIVACY_BLOCK;
		return true;
	}
	p->mode = DMR_DATA_PRIVACY_ENCRYPT;
	p->alg = DMR_AES_DATA_ALG;
	p->keyId = kid;
	p->crypt = dmrAesDataCrypt;
	p->newMi = dmrAesDataMi;
	p->ctx = &channel_keys;
	return true;
}

#if CONFIG_OTAR
// A request already held isn't held twice (a net control asks its DROP_NEXT again every 2 s until it is made, and
// filled the four places during a long over). One that finds no room is counted (radio_otar_view_t.defer_lost, the
// debug link's otar.defer_lost): the engine asks again for what it needs made (otar.md 32)
void radio_aes_otar_defer(uint8_t op, uint32_t value)
{
	// Only the same request as the last one held is a repeat. One held earlier with others after it is asked for again
	// on purpose: change over now, a new next key, change over now (until 2026-11-29 the second was dropped)
	if (deferred_n != 0 && deferred[deferred_n - 1u].op == op && deferred[deferred_n - 1u].value == value)
		return;
	if (deferred_n < OTAR_DEFER) {
		deferred[deferred_n].op = op;
		deferred[deferred_n].value = value;
		deferred_n++;
	} else if (deferred_lost < 0xFFu) {
		deferred_lost++;
	}
}
#endif

bool radio_aes_poll(const channel_t *ch, uint32_t own_id, uint32_t now_ms)
{
	bool keys = false;
#if CONFIG_OTAR
	for (uint8_t i = 0; i < deferred_n; i++)
		keys = otar_request(deferred[i].op, deferred[i].value, ch, now_ms) || keys;
	deferred_n = 0;
	keys = otar_poll(now_ms) || keys;
#endif
	dmrAesSeqSettle(&aes_seq);
	uint32_t stored = SETTINGS_FIELD(aes_mi_res);

	if (aes_seq.pending != 0) {
		if (stored != aes_seq.pending) {
			dmrAesSeqDropPending(&aes_seq);		// overwritten by a restore: ask again
		} else if (settings_u32_is_saved(offsetof(settings_t, aes_mi_res), stored)) {
			dmrAesSeqReserved(&aes_seq, stored);
		}
		return keys;
	}
	// Repair a restored reservation even off AES channels, without rewinding or allocating positions.
	if (aes_seq.end != 0 && stored != aes_seq.end) {
		settings_t *st = settings_begin();
		st->aes_mi_res = aes_seq.end;
		settings_end(now_ms);
		return keys;
	}
	if (ch->kind != CODEPLUG_KIND_DMR_AES)
		return keys;
	if (aes_seq.next == 0) {
		if (channel_key_ref == 0)
			return keys;
		hal_chip_t chip;
		memset(&chip, 0, sizeof(chip));
		if (board.system == NULL || board.system->chip == NULL || !board.system->chip(&chip))
			memset(chip.uid, 0, sizeof(chip.uid));
		aes_seq.next = dmrAesSeqSeed(channel_keys.keys[0].key, chip.uid, own_id, now_ms);	// the TX key
	}
	uint32_t r = dmrAesSeqReserve(&aes_seq);
	if (r != 0) {
		settings_t *st = settings_begin();
		st->aes_mi_res = r;
		settings_end(now_ms);
	}
	return keys;
}
#endif
