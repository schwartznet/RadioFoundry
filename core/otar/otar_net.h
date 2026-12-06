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

// The join payload (class 3), and back: false for a payload that isn't one
int otar_join_build(uint16_t net_id, uint8_t rank, uint8_t *out, int cap);
bool otar_join_parse(const uint8_t *p, int len, uint16_t *net_id, uint8_t *rank);

#endif
