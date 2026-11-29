// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR keysets (docs/spec/otar.md 8): which key IDs a managed system's channels use, the next keyset waiting for its
// changeover and the previous one kept through the overlap. Pure: no RTOS, no flash, no radio mode. The keys
// themselves stay traffic key records of the system; a keyset names them by key ID, one per common key reference
// (CKR 1..OTAR_CKRS). Held in the settings record (settings_t.otar), so it is the radio's own, not the shared codeplug's
#ifndef RFOUNDRY_OTAR_KEYS_H
#define RFOUNDRY_OTAR_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#define OTAR_CKRS		4u
#define OTAR_GRACE_MS		(30u * 60u * 1000u)	// the previous keyset kept after a changeover (8)
// UTC minutes count from 2026-01-01 00:00 UTC (otar.md 7.1); 0 = "by hand only"
#define OTAR_EPOCH_UNIX		1767225600LL

// flags
#define OTAR_F_NEXT		0x01u	// a next keyset is held
#define OTAR_F_PREV		0x02u	// the previous keyset is held (until the overlap ends, or the next start)
#define OTAR_F_OWN_CLOCK	0x04u	// the next keyset may become active by this radio's clock at changeover
// The previous keyset's overlap is over and its keys are still to erase from the codeplug (otar.md 37): kid_prev and
// prev_mask name them, no call is heard under them any more (OTAR_F_PREV is clear). Erased with the next key's store,
// or alone OTAR_OWED_MS later, or at the next start. A record from before reads none; a build from before ignores it
#define OTAR_F_OWED		0x08u
// An old key stays at most this long after its overlap. As long as the overlap: on a schedule of a key an hour the
// next key is made 45 minutes after a key switch and switched to on the hour, so the wait covers that whole run, and
// every member the run reaches before its switch pays one write (otar.md 38; 20 minutes until 2026-11-29: only the
// members reached in the run's first 5 minutes)
#define OTAR_OWED_MS		(30u * 60u * 1000u)
// Bits 5-7: the rank (1-4) of the backup net control whose REKEY gave this radio its next keyset; 0: the authority's,
// this radio's own, or not known (a record from before). Between two backups' keys under one number the
// better-ranked one's is the net's (otar.md 10, 36). Gone with the next keyset (otar_clear_next, a changeover)
#define OTAR_F_BY_MASK		0xE0u
#define OTAR_F_BY_SHIFT		5u
// With the radio task's next-keyset-number request: the number in bits 0-15, that rank in bits 16-18
#define OTAR_NEXT_KS_BY_SHIFT	16u

enum { OTAR_ACTIVE, OTAR_NEXT, OTAR_PREV };

// Keyset numbers go round (otar.md 36): after 65535 comes 2. 0 stays "none", and 1 stays the number a radio starts
// on (otar_start): a net is on keyset 1 only until its first rekey, so a radio on keyset 1 has taken no key since it
// started and is behind every other number, as it always was. From 2 to 65535 a number is newer than another when
// it is 1 to 32766 steps further round, so "only go up" holds across the top: a radio that was off sees the net's
// number as newer as long as it missed fewer than 32767 rekeys. The ring has 65534 numbers: at exactly half way
// (32767 steps either way) neither is newer, or each would be newer than the other. Anything is newer than none
#define OTAR_KS_MAX		0xFFFFu
#define OTAR_KS_FIRST		1u
static inline uint16_t otar_ks_after(uint16_t ks) { return ks >= OTAR_KS_MAX ? 2u : (uint16_t)(ks + 1u); }
// How many steps a is past b: 0 the same number. Round the ring when a is the lower one (neither is keyset 1 then)
static inline uint16_t otar_ks_ahead(uint16_t a, uint16_t b)
{
	return a >= b ? (uint16_t)(a - b) : (uint16_t)(a + (OTAR_KS_MAX - 1u - b));
}
static inline bool otar_ks_newer(uint16_t a, uint16_t b)
{
	if (a == 0 || b == 0)
		return a != 0;
	if (a == OTAR_KS_FIRST || b == OTAR_KS_FIRST)
		return a != OTAR_KS_FIRST;
	uint16_t d = otar_ks_ahead(a, b);
	return d != 0 && d < 0x7FFFu;
}

// With the radio task's reset request (its value: the key ID, the keyset number from bit 8): the next keyset stays when
// its number is above the new active one's and it names another key (otar.md 7.1: the net's active key taken by a radio
// that already holds the key of an open rekey run), and nothing goes back to a number below the active one
#define OTAR_RESET_KEEP_NEXT	0x1000000u

typedef struct {
	uint32_t changeover;		// UTC minutes the next keyset becomes active; 0: by hand (or net control) only
	uint16_t ks_active;		// keyset numbers: only go up, round the ring (otar_ks_newer); 0 = none
	uint16_t ks_next;
	uint8_t system;			// the managed system + 1; 0 = OTAR off
	uint8_t flags;			// OTAR_F_*
	uint8_t mask;			// CKRs held: bits 0-3 the active keyset's, bits 4-7 the next one's
	uint8_t prev_mask;		// bits 0-3 the previous keyset's
	uint8_t kid_active[OTAR_CKRS];
	uint8_t kid_next[OTAR_CKRS];
	uint8_t kid_prev[OTAR_CKRS];
} otar_keys_t;

// This radio's place in a net (otar.md 5, 6; phase 2): the net, its rank (0 member, 1-4 net control) and its X25519
// private key. In the settings record, never the codeplug (which is shared) or a file; the emergency wipe clears it
#define OTAR_NET_IN		0x01u	// flags: in a net
#define OTAR_NET_REMOVED	0x02u	// ... and a net control told this radio it is revoked (otar.md 7.5)
#define OTAR_NET_SCRUB		0x04u	// the settings ring still holds older copies of a key pair zeroed at Leave or at
					// "Removed": the ring's scrub is owed, also over a restart and in no net (otar.md 36)
typedef struct {
	uint16_t net_id;
	uint8_t rank;
	uint8_t flags;
	uint8_t priv[32];		// all zeros: no key pair yet
} otar_net_t;

// The net's channel (otar.md 7.8): where its messages go. A net has no channel of its own, so this names the one its
// net control set (or the one this radio started or joined on), for the Net screen to say where to go. In the settings
// record; rx_hz 0: none. The talkgroup isn't part of it: the messages to one radio don't use it
#define OTAR_CHAN_NAME		16u
#define OTAR_CHAN_TS2		0x10u	// cc_ts: bits 0-3 the color code, this bit timeslot 2 (clear: timeslot 1)
typedef struct {
	uint32_t rx_hz, tx_hz;
	uint8_t cc_ts;
	uint8_t reserved[3];		// 0
	char name[OTAR_CHAN_NAME];	// the channel's name, not terminated when it is 16 characters
} otar_chan_t;

static inline bool otar_on(const otar_keys_t *k) { return k->system != 0; }
static inline uint8_t otar_system(const otar_keys_t *k) { return (uint8_t)(k->system - 1u); }

// The key ID for CKR ckr (1..OTAR_CKRS) in keyset which (OTAR_*): false when that keyset doesn't hold it
bool otar_kid(const otar_keys_t *k, uint8_t which, uint8_t ckr, uint8_t *kid);
// A channel's CKR from its key reference (aes_ref): 1..OTAR_CKRS as it is, anything else CKR 1
uint8_t otar_ckr(uint16_t aes_ref);
// Manage system (0..254) with kid as CKR 1's active key: keyset 1, nothing next or previous
void otar_start(otar_keys_t *k, uint8_t system, uint8_t kid);
void otar_stop(otar_keys_t *k);
// Hold kid as CKR ckr's key in the next keyset (opened as the next number if none is held), changing over at UTC minute
// changeover (0: by hand), by this radio's clock when own_clock. False: OTAR off or a bad CKR
bool otar_set_next(otar_keys_t *k, uint8_t ckr, uint8_t kid, uint32_t changeover, bool own_clock);
// Drop the next keyset
void otar_clear_next(otar_keys_t *k);
// Whether the next keyset is due now by this radio's clock (clock_ok: now_min is a real UTC minute)
bool otar_due(const otar_keys_t *k, bool clock_ok, uint32_t now_min);
// The next keyset becomes the active one; the active one becomes the previous one (replacing an older previous).
// False when there is no next keyset
bool otar_change_over(otar_keys_t *k);
// The previous keyset dropped, held or owed. Its key IDs that neither the active nor the next keyset uses go into out
// (one per CKR, in CKR order): their count. Those keys can be erased
uint8_t otar_drop_prev(otar_keys_t *k, uint8_t out[OTAR_CKRS]);
// The previous keyset's overlap ends: it is no keyset any more, and its keys that no keyset uses stay named as owed
// an erase (OTAR_F_OWED). True when one is owed
bool otar_retire_prev(otar_keys_t *k);
// The key IDs owed an erase that no keyset uses now: their count. Nothing changes
uint8_t otar_owed(const otar_keys_t *k, uint8_t out[OTAR_CKRS]);
// UTC seconds since 1970 as OTAR minutes (0 before 2026, or when the clock isn't set)
uint32_t otar_minutes(int64_t unix_s);
// OTAR minutes as a UTC date and time (year 2026..), and back: 0 when the date isn't a real one from 2026 to 2099
void otar_civil(uint32_t min, uint16_t *year, uint8_t *month, uint8_t *day, uint8_t *hour, uint8_t *minute);
uint32_t otar_from_civil(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute);

#endif
