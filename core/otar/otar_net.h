// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// An OTAR net's roster and joining (docs/spec/otar.md 5, 6; phase 2). The roster is the codeplug's (public keys only:
// CODEPLUG_KEY_OTAR_ROSTER + n); this radio's key pair and net are its settings (settings_t.otar_net). Joining is a
// key fill session where both radios use their X25519 key pairs instead of fresh ones and the sender's payload is
// class 3: the net ID and the sender's rank. The roster writes are the housekeeping task's (storage jobs)
#ifndef RFOUNDRY_OTAR_NET_H
#define RFOUNDRY_OTAR_NET_H

#include <stdbool.h>
#include <stdint.h>
#include "support/x25519.h"

#define OTAR_ROSTER_MAX		64u
#define OTAR_REC_LEN		37u	// DMR ID (3), rank (1), flags (1), public key (32)
#define OTAR_RANK_MAX		4u
#define OTAR_M_REVOKED		0x01u	// member flags
// A net control's own: a revoke it made that the net isn't told of yet. Kept in its roster record, so a restart
// doesn't lose it; never sent (a ROSTER carries OTAR_M_REVOKED alone)
#define OTAR_M_UNTOLD		0x02u
#define OTAR_M_LEFT		0x04u	// a net control's own too: the revoke was the member's own LEFT (43.4); never sent
// ... a named entry this member didn't take (off the net's channel at a rename): its named entries go to it at its
// next HELLO (otar.md 45). Never sent
#define OTAR_M_OWED		0x08u
// Bits 4-6: a member's key expiry limit (otar.md 46), sent in its entry with OTAR_M_REVOKED: 0 off, else
// the hours of otar_xp_hours (ui_svc_otar_xp.h) by index. Bit 3 is OTAR_M_OWED
#define OTAR_M_XP_SHIFT		4u
#define OTAR_M_XP_MASK		0x70u
// Bit 7, a net control's own: this member's HELLO said its build takes the net's data on a repeater's other slot
// (OTAR_HELLO_DSLOT, otar.md 60). Never sent; kept over a ROSTER from another net control
#define OTAR_M_DSLOT		0x80u
#define OTAR_XP_CODES		8u

#define KF_CLASS_NET		3u	// key fill payload class 3 (key-fill.md 4.3): joining a net
#define OTAR_JOIN_LEN		5u	// class, net ID (2), the sender's rank, flags (0)

typedef struct {
	uint32_t id;
	uint8_t rank;		// 0 member, 1-4 net control
	uint8_t flags;		// OTAR_M_*
	uint8_t pub[X25519_LEN];
} otar_member_t;

// The record of m, and back (false for a record of another length or an ID or rank out of range)
void otar_member_pack(const otar_member_t *m, uint8_t rec[OTAR_REC_LEN]);
bool otar_member_unpack(const uint8_t *rec, int len, otar_member_t *m);

// The roster, in record order: members first .. first + max - 1 into out (max may be 0) and the count into *total,
// from one walk of the codeplug area. Its count
uint16_t otar_roster_window(uint16_t first, otar_member_t *out, uint16_t max, uint16_t *total);
// Every member in record order, from one walk of the codeplug area, until fn returns false. The count walked. A loop of
// otar_roster_window(i, .., 1) walks the whole area once per member: found on the bench, the Net screen's many such
// loops kept the UI task in flash reads past the watchdog's 3 s
uint16_t otar_roster_each(bool (*fn)(const otar_member_t *m, void *ctx), void *ctx);
// The member with this DMR ID: true and *m
bool otar_roster_find(uint32_t id, otar_member_t *m);
// Store m: over the record of its DMR ID, else in the first free one. False when the roster is full or the write
// fails. Housekeeping task (a storage job)
bool otar_roster_put(const otar_member_t *m);
// Every member removed (leaving a net). Housekeeping task
bool otar_roster_clear(void);
// Joining a net (otar.md 6): the roster becomes that net's alone: every entry of an earlier net removed, then the net
// control joined at stored. An earlier net's net controls left listed could command this radio in the new net. False
// when an entry couldn't be removed (nc is then not stored) or the write fails. Housekeeping task
bool otar_roster_join(const otar_member_t *nc);

// Members' names (otar.md 45): a name the senior net control gave a member, shown in place of its DMR ID. A record of
// its own per named member, in the fork's codeplug keys (0x7E00-0x7EFF): DMR ID (3), then the name (0 to OTAR_NAME_LEN
// letters, digits and spaces, no terminator). No record: the member is shown by its DMR ID, as before names. A record with
// no name: named back to its DMR ID, which a net control still sends (so members that hold a name drop it). Apart
// from the roster record so the roster's 37 octets stay what the web editor, the CPS tools and older builds read
#define OTAR_NAME_LEN		10u
#define CODEPLUG_KEY_OTAR_NAME	0x7E00u		// 0x7E00 + n, n < OTAR_ROSTER_MAX (0x7E00-0x7E3F)
#define OTAR_NAME_REC_MAX	(3u + OTAR_NAME_LEN)
// Whether name (NUL-terminated) is one a member may have: at most OTAR_NAME_LEN letters (A-Z, a-z), digits and spaces,
// neither starting nor ending with a space. "" is one (no name)
bool otar_name_ok(const char *name);
// Records in the names' keys that aren't name records removed (otar.md 56.1): how many. Housekeeping task
unsigned otar_names_clean(void);
// The roster's records moved from its keys before 2026-12-13 (0x1E00-0x1E3F, now upstream's Bluetooth paired list):
// how many. Housekeeping task
unsigned otar_roster_migrate(void);
// A character a name may have
static inline bool otar_name_char(uint8_t c)
{
	return c == ' ' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
// Member id's name into out (OTAR_NAME_LEN + 1): its length, "" and 0 for a record without one, -1 when there is no
// record
int otar_name_get(uint32_t id, char out[OTAR_NAME_LEN + 1]);
// Store member id's name ("" for none: its DMR ID): over its record, else in the first free one. False when the
// name isn't one (otar_name_ok), the names are full or the write fails. Housekeeping task (a storage job)
bool otar_name_put(uint32_t id, const char *name);
#if CONFIG_DMR
// The net's names in the contact list (otar.md 62): each named member but this radio (own) as a private contact of its
// DMR ID and its name. A private contact of that ID already there takes the name (the net's name wins, as a global
// address list's); none, one is added in the lowest free slot. A contact already right is not written. How many were
// written; housekeeping task (a storage job)
unsigned otar_names_contacts(uint32_t own);
// Member id's private contact removed when it still has the name the net gave it (named back to its DMR ID, or the
// net left): one the user renamed since is theirs and kept. Before the name record changes; housekeeping task
bool otar_name_contact_drop(uint32_t id);
// ... every named member's (Leave, Start a net, Join a net: before otar_roster_clear)
void otar_names_contacts_drop(void);
#endif

// The net's policy and its PIN (otar.md 58): the senior net control's standing rules for every radio of the net, and
// the salted hash of the 8-digit PIN that guards them. One codeplug record on every radio (CODEPLUG_KEY_OTAR_POLICY):
// format (1), flags (1), changeover delay index (1), key expiry's default (1), PIN flags (1: OTAR_PIN_SET, bits 4-7
// the wrong tries), salt (4), hash (16). No record: the default policy (all allowed, 5 min, GPS time sent), no PIN
#define CODEPLUG_KEY_OTAR_POLICY	0x7E66u	// past the fork records of the other branches (0x7E60-0x7E65)
#define OTAR_POLICY_REC		25u
#define OTAR_POLICY_FORMAT	1u
#define OTAR_POL_NO_ZEROIZE	0x01u	// a net control may not zeroize or sanitize one radio (ZEROIZE, WIPE)
#define OTAR_POL_NO_SILENCE	0x02u	// ... may not turn one radio's radio silence on or off (SILENCE)
#define OTAR_POL_NO_LOCATE	0x04u	// ... may not ask where one radio is (LOCATE)
#define OTAR_POL_NO_GPS_TIME	0x08u	// the net control sends no GPS time by itself (Send the time still does)
#define OTAR_POL_DSLOT		0x10u	// the net's data on a repeater's other slot (otar.md 60)
#define OTAR_POL_NO_STUN	0x20u	// a net control may not stun one radio (otar.md 65.5; before 65 Remote silence said)
#define OTAR_POL_FLAGS		0x3Fu	// the flags a policy has; the others are sent 0 and not read
// Octet 3 of the policy, in the record and in POLICY (otar.md 58.6): bits 0-2 key expiry's default (46), bits 3-5 lone
// worker (0 each radio's own setting, else the minutes of otar_policy_lw_min by index), bits 6-7 survival mode (0 each
// radio's own, 1 on, 2 at low battery, as the setting's values). A build before it keeps the octet and sends it on
// as it got it
#define OTAR_POL_LW_SHIFT	3u
#define OTAR_POL_LW_MASK	0x38u
#define OTAR_POL_LW_N		6u	// the radio's own, 5, 10, 15, 30, 60 min
#define OTAR_POL_SV_SHIFT	6u
#define OTAR_POL_SV_MASK	0xC0u
#define OTAR_POL_SV_N		3u	// the radio's own, on, at low battery
static inline uint8_t otar_policy_lw(uint8_t xp)
{
	uint8_t i = (uint8_t)((xp & OTAR_POL_LW_MASK) >> OTAR_POL_LW_SHIFT);
	return i < OTAR_POL_LW_N ? i : 0u;
}
static inline uint8_t otar_policy_lw_min(uint8_t i)
{
	static const uint8_t mins[OTAR_POL_LW_N] = { 0, 5, 10, 15, 30, 60 };
	return mins[i < OTAR_POL_LW_N ? i : 0u];
}
static inline uint8_t otar_policy_sv(uint8_t xp)
{
	uint8_t s = (uint8_t)(xp >> OTAR_POL_SV_SHIFT);
	return s < OTAR_POL_SV_N ? s : 0u;
}
static inline uint8_t otar_policy_xp_with(uint8_t xp, uint8_t lw, uint8_t sv)
{
	return (uint8_t)((xp & ~(OTAR_POL_LW_MASK | OTAR_POL_SV_MASK)) |
			 ((lw < OTAR_POL_LW_N ? lw : 0u) << OTAR_POL_LW_SHIFT) |
			 ((sv < OTAR_POL_SV_N ? sv : 0u) << OTAR_POL_SV_SHIFT));
}
// The changeover delay's choices (an index, 0 the default): 5 min, 1 h, 6 h, 24 h, by hand
enum { OTAR_POL_CO_5MIN, OTAR_POL_CO_1H, OTAR_POL_CO_6H, OTAR_POL_CO_24H, OTAR_POL_CO_HAND, OTAR_POL_CO_N };
#define OTAR_PIN_LEN		8u
#define OTAR_PIN_SALT_LEN	4u
#define OTAR_PIN_HASH_LEN	16u
#define OTAR_PIN_SET		0x01u	// PIN flags: a PIN is set
#define OTAR_PIN_WRONG_SHIFT	4
#define OTAR_PIN_WRONG_MAX	15u
#define OTAR_PIN_FREE_TRIES	5u	// wrong tries before the wait starts
#define OTAR_PIN_WAIT_FIRST_MS	30000u	// the first wait, doubled at each wrong try after it
#define OTAR_PIN_WAIT_MAX_MS	(15u * 60u * 1000u)

typedef struct {
	uint8_t flags;		// OTAR_POL_*
	uint8_t co;		// the changeover delay, OTAR_POL_CO_*
	uint8_t xp;		// bits 0-2 key expiry's default (46; kept, not used yet), lone worker and survival mode
				// (OTAR_POL_LW_*, OTAR_POL_SV_*)
	bool pin_set;
	uint8_t wrong;		// consecutive wrong PINs, saturating at OTAR_PIN_WRONG_MAX
	uint8_t salt[OTAR_PIN_SALT_LEN];
	uint8_t hash[OTAR_PIN_HASH_LEN];
} otar_policy_t;

// The default: everything allowed, 5 minutes, GPS time sent, no PIN
void otar_policy_default(otar_policy_t *p);
// The changeover delay's minutes (0 by hand); and the index of a delay in minutes, -1 for one that isn't a choice.
// Header only: the UI's host simulator shows them too
static inline uint16_t otar_policy_co_min(uint8_t co)
{
	static const uint16_t mins[OTAR_POL_CO_N] = { 5, 60, 360, 1440, 0 };
	return mins[co < OTAR_POL_CO_N ? co : 0u];
}
static inline int otar_policy_co_of(uint16_t min)
{
	for (uint8_t i = 0; i < OTAR_POL_CO_N; i++)
		if (otar_policy_co_min(i) == min)
			return (int)i;
	return -1;
}
// The record, and back (false: not one; *p then holds the default)
void otar_policy_pack(const otar_policy_t *p, uint8_t rec[OTAR_POLICY_REC]);
bool otar_policy_unpack(const uint8_t *rec, int len, otar_policy_t *p);
// The policy this radio holds (false: no record, the default), and store it. Housekeeping task for the store
bool otar_policy_get(otar_policy_t *p);
bool otar_policy_put(const otar_policy_t *p);
// 8 digits
static inline bool otar_pin_valid(const char *pin, uint8_t len)
{
	if (pin == 0 || len != OTAR_PIN_LEN)
		return false;
	for (uint8_t i = 0; i < len; i++)
		if (pin[i] < '0' || pin[i] > '9')
			return false;
	return true;
}
// The first OTAR_PIN_HASH_LEN octets of SHA-256("RFNP1" | salt | the 8 digits): no chip ID, so a backup checks it too
void otar_pin_hash(const uint8_t salt[OTAR_PIN_SALT_LEN], const char *pin, uint8_t out[OTAR_PIN_HASH_LEN]);
// Whether pin is p's PIN (constant time); false without one
bool otar_pin_check(const otar_policy_t *p, const char *pin, uint8_t len);
// The wait before the next try after `wrong` wrong tries in a row: none for the first OTAR_PIN_FREE_TRIES, then 30 s,
// doubled at each one after, at most 15 minutes
static inline uint32_t otar_pin_delay_ms(uint8_t wrong)
{
	if (wrong < OTAR_PIN_FREE_TRIES)
		return 0;
	uint32_t ms = OTAR_PIN_WAIT_FIRST_MS;
	for (uint8_t n = OTAR_PIN_FREE_TRIES; n < wrong && ms < OTAR_PIN_WAIT_MAX_MS; n++)
		ms *= 2u;
	return ms < OTAR_PIN_WAIT_MAX_MS ? ms : OTAR_PIN_WAIT_MAX_MS;
}

// The join payload (class 3), and back: false for a payload that isn't one
int otar_join_build(uint16_t net_id, uint8_t rank, uint8_t *out, int cap);
bool otar_join_parse(const uint8_t *p, int len, uint16_t *net_id, uint8_t *rank);

#endif
