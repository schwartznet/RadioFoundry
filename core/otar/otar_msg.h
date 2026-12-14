// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR key management messages (docs/spec/otar.md 7): REKEY, ACK, HELLO, CHANGEOVER, INVENTORY, ROSTER, TIME,
// ZEROIZE, LOCATE and POSITION, built and checked.
// Pure: no RTOS, no allocation. Every message: a 10-octet header in the clear, a body encrypted with AES-256-CTR under
// a key from the MAC key, and the first 8 octets of an AES-256-CMAC over the sender's and receiver's DMR IDs (3 + 3)
// and every octet before it (encrypt then MAC, otar.md 7). REKEY, ACK and HELLO go between two radios under their
// pair's MAC key, TIME too; CHANGEOVER goes to the talkgroup under a key from a TEK (7.3). The messages protect
// themselves: they go in the clear at the data layer (dmr-data.md 13.5)
#ifndef RFOUNDRY_OTAR_MSG_H
#define RFOUNDRY_OTAR_MSG_H

#include <stdbool.h>
#include <stdint.h>
#include "otar/otar_crypto.h"
#include "otar/otar_keys.h"
#include "otar/otar_net.h"	// OTAR_NAME_LEN

#define OTAR_PORT		4103u	// UDP source and destination port
// 4: ACK echoes its request's number; 3: HELLO keysets, TIME per member; 2: body encrypted. ACK results 8-10 came
// later without a new version: a version 4 radio ignores an ACK it doesn't wait for, and counts one it waits for with
// CKR 0 and another result as a roster entry not stored, so a net part-way through an update keeps working (otar.md 7.2).
// LOCATE and POSITION (types 10, 11) came the same way: a version 4 radio from before drops a type it doesn't know
// (otar_peek), so a net control asking one sees "no answer" (otar.md 7.7). NETCHAN (12) the same (7.8), and WITHDRAW
// (13, 7.9)
#define OTAR_VERSION		4u
#define OTAR_ENC_LABEL		"RFOTAR2 enc"	// HKDF info of the body's key
#define OTAR_HDR		10u
#define OTAR_MAC		8u
#define OTAR_MSG_MAX		72u

enum { OTAR_REKEY = 1, OTAR_ACK = 2, OTAR_CHANGEOVER = 3, OTAR_HELLO = 4, OTAR_INVENTORY = 5, OTAR_ROSTER = 6,
       OTAR_TIME = 7, OTAR_ZEROIZE = 8, OTAR_LOCATE = 10, OTAR_POSITION = 11, OTAR_NETCHAN = 12,
       OTAR_WITHDRAW = 13, OTAR_SILENCE = 14, OTAR_WIPE = 15, OTAR_MOVE = 16, OTAR_SAYHELLO = 17,
       OTAR_LEFT = 18, OTAR_ZSEG = 19, OTAR_ZONE = 20, OTAR_CONSENT = 21, OTAR_TRACK = 22, OTAR_FENCE = 23, OTAR_EMERGENCY = 24, OTAR_LISTEN = 25, OTAR_KEYPAIR = 26,
       OTAR_STATUS_Q = 27, OTAR_STATUS = 28, OTAR_POLICY = 29, OTAR_KILL = 31 };	// 30: CARRY's (61, design)
// STATUS_Q, STATUS (otar.md 57): a net control asks one member for its status (battery, last transmit and receive,
// uptime, build, key, clock, GPS); the member answers under the pair's keys, its body encrypted. As LOCATE and
// POSITION: a build before them drops both types unread (otar_peek), so the net control sees "no answer"
// POLICY (otar.md 58.4): the senior net control's standing rules (otar_net.h OTAR_POL_*) to one radio, and to a net
// control the net PIN's salt and hash. A build before it drops the type unread
// LEFT (43.4): a member to its net control as it leaves the net, under the pair's MAC key, sealed before its key pair
// goes: it left. The net control takes it as a revoke. A build before it drops the type unread
// SAYHELLO (43.3): a net control to one member, under the pair's MAC key: send your HELLO now. A net control that
// restarted without a clock, its key switch by the clock, asks for the HELLO that proves the net changed over (38). A
// build before it drops the type unread (any type it doesn't know), so the net control just waits as before	// 9: TAKEOVER, reserved (otar.md 22)
// WIPE (otar.md 7.10): ZEROIZE's body, the whole radio wiped (keys and codeplug). A type of its own so a radio of an
// older build, which drops a type it doesn't know, never takes it for a wipe of its keys only. SILENCE (7.11): on (1)
// or off (0). MOVE (7.13): NETCHAN's body, the net moved there: the member stores it and goes there itself. A type of
// its own so a radio of an older build drops it (no answer) rather than storing a channel it won't go to

// POSITION results (7.7)
enum { OTAR_POS_OK = 0, OTAR_POS_NO_FIX = 1, OTAR_POS_REFUSED = 2, OTAR_POS_OUTSIDE = 3 };	// OUTSIDE: its fence (53.1)
#define OTAR_ALT_NONE	INT16_MIN	// POSITION: altitude not known (0x8000)

// STATUS (otar.md 57): the body after the echo, OTAR_STAT_BODY octets, as otar_status_pack lays it out. Flags: a bit a
// build doesn't know is ignored, so a later one may add some
#define OTAR_STAT_BODY		30u
#define OTAR_STS_NEXT		0x01u	// a next keyset is held
#define OTAR_STS_LOC		0x02u	// Allow locating on
#define OTAR_STS_WIPE		0x04u	// Allow wiping on
#define OTAR_STS_FIX		0x08u	// a position now: pos_src and fix_age_s hold
#define OTAR_STS_CLOCK		0x10u	// the clock is set: clock_src holds
#define OTAR_STS_TREND		0x20u	// trend_10mv holds (the radio has watched its battery for 5 minutes)
#define OTAR_STS_DIRTY		0x40u	// the build had local changes
#define OTAR_STS_NONE		0xFFFFFFFFu	// ptt_s, rx_s: none since the radio was switched on
#define OTAR_STS_PCT_NONE	0xFFu	// bat_pct: not known
typedef struct {
	uint8_t flags;		// OTAR_STS_*
	uint16_t bat_mv;	// the battery's average voltage, 0 not known
	uint8_t bat_pct;	// 0-100, OTAR_STS_PCT_NONE
	int8_t trend_10mv;	// the battery's change over the last 5 minutes, 10 mV steps (a charger's sign, 57.2)
	uint32_t ptt_s;		// seconds since the user last transmitted (PTT; not the radio's own data), OTAR_STS_NONE
	uint32_t rx_s;		// ... since the last reception ended, OTAR_STS_NONE
	int8_t rssi_dbm;	// the request as heard, dBm; 0 not known
	uint32_t up_s;		// seconds since the radio was switched on
	uint32_t build;		// the commit's first 8 hex digits as a number (0 not known)
	uint32_t keyset;	// the active keyset, 0 none
	uint8_t kid;		// ... its key ID
	uint8_t clock_src;	// UTC_SRC_* (support/utc_clock.h)
	uint8_t pos_src;	// POSITION_SRC_* (position/position.h)
	uint16_t fix_age_s;	// the position's age, at most 65535
} otar_status_t;
void otar_status_pack(const otar_status_t *s, uint8_t out[OTAR_STAT_BODY]);
// False for a body out of range (a percent over 100, a source past 15)
bool otar_status_unpack(const uint8_t in[OTAR_STAT_BODY], otar_status_t *s);
// The build this radio runs, as otar_status_t.build (*dirty: it had local changes); 0 on the host
uint32_t otar_build_id(bool *dirty);

// HELLO flags. A radio from before a flag reads only the bits it knows, and sends the others 0
#define OTAR_HELLO_NEXT		0x01u	// a next keyset is held (its number is in the message)
#define OTAR_HELLO_NO_CLOCK	0x02u	// the sender has no clock: its net control sends TIME with the answer (7.4)
// No next keyset is held, and the next keyset's field carries the check value of the active keyset's key in its
// three low octets (otar_msg_t.kcv; otar.md 38): a HELLO then names a key, not only a number. Never with NEXT. A
// radio from before reads that field only with NEXT set, so the length and the version stay
#define OTAR_HELLO_KCV		0x04u
#define OTAR_HELLO_CLOCK	0x08u	// the sender's clock is from GPS or a net control's TIME, not set by hand (38)
#define OTAR_HELLO_GPS		0x10u	// ... from its own GPS: it takes no TIME, so a rekey sends it none (48.1)
#define OTAR_HELLO_DSLOT	0x40u	// the sender's build takes the net's data on a repeater's other slot (60)
#define OTAR_HELLO_TIME		0x20u	// the sender asks for the time: a REKEY said OTAR_RK_NO_TIME, its clock isn't GPS
// TIME flags (7.4). An older net control's 22-octet TIME carries none (48)
#define OTAR_TIME_GPS	0x01u	// the net control's clock is from GPS
// REKEY flags (7.1)
#define OTAR_RK_CLOCK	0x01u	// change over at the changeover time by the member's clock
#define OTAR_RK_NOW	0x02u	// the net's active key: change over to it once stored (a member that missed it, 9)
#define OTAR_RK_DROP	0x04u	// with NOW: the keyset changed over from dropped and its key erased at once, no
				// overlap (a silent revoke, 7.12)
#define OTAR_RK_RESET	0x08u	// with NOW, from the authority: the net's active keyset, taken whatever its number by a
				// radio that joined in the last OTAR_RESET_MS; its keysets start again from it (7.12)
#define OTAR_RK_NO_TIME	0x10u	// with CLOCK: no TIME went with this rekey, the net control holding the member's clock
				// GPS (its HELLO said so). A member whose clock isn't GPS asks for the time (48.1)

// ACK results (7.2). WIPED: a ZEROIZE taken, the keys wiped once this ACK has gone (7.5). CURRENT: a net control's
// answer to a HELLO when it has nothing to send the member, keyset its own active one (9; NOT_MANAGED when it manages
// no keys). MSGNUM: a message whose MAC checked but whose number isn't above the last one taken from its sender, which
// keyset carries (7.6); sent at most once per few minutes per sender. All three with CKR 0
enum { OTAR_ACK_STORED = 0, OTAR_ACK_HELD = 1, OTAR_ACK_OLD = 2, OTAR_ACK_STORE_FAILED = 3, OTAR_ACK_WRAP = 4,
       OTAR_ACK_NOT_MANAGED = 5, OTAR_ACK_REFUSED = 6, OTAR_ACK_ASKED = 7, OTAR_ACK_WIPED = 8, OTAR_ACK_CURRENT = 9,
       OTAR_ACK_MSGNUM = 10, OTAR_ACK_DROPPED = 11, OTAR_ACK_SILENT = 12, OTAR_ACK_SPEAKING = 13,
       OTAR_ACK_MOVING = 14, OTAR_ACK_NO_CHANNEL = 15, OTAR_ACK_ROSTER = 16, OTAR_ACK_STUNNED = 17,
       OTAR_ACK_APPROVAL = 18, OTAR_ACK_KILLED = 19 };	// KILLED: the kill follows this ACK (otar.md 65.3)
// ROSTER: a REKEY's, refused because its sender isn't the net's authority on this radio's roster (10), though it is a
// net control there: send the roster first (35's open point, 2026-11-30). A build before it answers REFUSED, and a net
// control before it takes ROSTER as REFUSED (any result but STORED or HELD), so the two still work together
// DROPPED: a WITHDRAW's, the keyset not held (any more, 7.9). SILENT, SPEAKING: a SILENCE's, radio silence on or off
// (7.11); a SILENCE refused is REFUSED. MOVING, NO_CHANNEL: a MOVE's (7.13), the net's channel stored and the radio going
// there; stored, but the radio has no AES channel there on the net's keys and stays

#define OTAR_REKEY_LEN		(OTAR_HDR + 4u + 1u + 1u + 4u + 1u + 40u + OTAR_MAC)	// 69
#define OTAR_ACK_LEN		(OTAR_HDR + 4u + 1u + 1u + 3u + 4u + OTAR_MAC)		// 31
#define OTAR_HELLO_LEN		(OTAR_HDR + 4u + 4u + 1u + OTAR_MAC)			// 27
#define OTAR_CHANGEOVER_LEN	(OTAR_HDR + 4u + 1u + OTAR_MAC)				// 23
#define OTAR_ROSTER_REC		37u	// a roster record (otar_net.h OTAR_REC_LEN): DMR ID, rank, flags, public key
#define OTAR_ROSTER_LEN		(OTAR_HDR + OTAR_ROSTER_REC + OTAR_MAC)			// 55
// ROSTER with the entry's name (otar.md 45): the record, then the name zero-padded to OTAR_NAME_LEN. The 55-octet
// form stays: it is sent for a member never named, so a net with no name works with builds from before, and taken
// from them, the name this radio holds kept
#define OTAR_ROSTER_N_LEN	(OTAR_ROSTER_LEN + OTAR_NAME_LEN)			// 65
#define OTAR_ZEROIZE_LEN	(OTAR_HDR + 3u + OTAR_MAC)				// 21
#define OTAR_INVENTORY_LEN	(OTAR_HDR + OTAR_MAC)					// 18
#define OTAR_TIME_LEN		(OTAR_HDR + 4u + 1u + OTAR_MAC)				// 23
#define OTAR_TIME_V1_LEN	(OTAR_TIME_LEN - 1u)	// 22: an older net control's, without the flags (48)
#define OTAR_LOCATE_LEN		(OTAR_HDR + OTAR_MAC)					// 18
#define OTAR_SAYHELLO_LEN	(OTAR_HDR + OTAR_MAC)					// 18
#define OTAR_LEFT_LEN		(OTAR_HDR + OTAR_MAC)					// 18
#define OTAR_POSITION_LEN	(OTAR_HDR + 4u + 1u + 4u + 4u + 2u + 2u + OTAR_MAC)	// 35
#define OTAR_STATUS_Q_LEN	(OTAR_HDR + OTAR_MAC)					// 18
#define OTAR_STATUS_LEN		(OTAR_HDR + 4u + OTAR_STAT_BODY + OTAR_MAC)		// 52
#define OTAR_NETCHAN_LEN	(OTAR_HDR + 4u + 4u + 1u + OTAR_CHAN_NAME + 4u + OTAR_MAC)	// 47
#define OTAR_NETCHAN_V1_LEN	(OTAR_NETCHAN_LEN - 4u)	// 43: an older net control's, without the schedule (44)
#define OTAR_WITHDRAW_LEN	(OTAR_HDR + 4u + 1u + OTAR_MAC)				// 23
#define OTAR_SILENCE_LEN	(OTAR_HDR + 1u + OTAR_MAC)				// 19
#define OTAR_CONSENT_LEN	(OTAR_HDR + 1u + 3u + OTAR_MAC)				// 22
#define OTAR_TRACK_LEN		(OTAR_HDR + 1u + OTAR_MAC)				// 19
#define OTAR_FENCE_LEN		(OTAR_HDR + 4u + 4u + 2u + 1u + OTAR_MAC)		// 29
#define OTAR_EMERGENCY_LEN	(OTAR_HDR + 1u + 4u + 4u + OTAR_MAC)			// 27
#define OTAR_LISTEN_LEN		(OTAR_HDR + 1u + OTAR_MAC)				// 19
#define OTAR_KEYPAIR_LEN	(OTAR_HDR + 32u + OTAR_MAC)				// 50
#define OTAR_WIPE_LEN		OTAR_ZEROIZE_LEN
#define OTAR_KILL_LEN		OTAR_ZEROIZE_LEN	// KILL (otar.md 65.3): WIPE's body under a type of its own
#define OTAR_MOVE_LEN		OTAR_NETCHAN_LEN
#define OTAR_POLICY_LEN		(OTAR_HDR + 1u + 2u + 1u + OTAR_MAC)			// 22
#define OTAR_POLICY_PIN_LEN	(OTAR_POLICY_LEN + OTAR_PIN_SALT_LEN + OTAR_PIN_HASH_LEN)	// 42: to a net control

typedef struct {
	uint8_t type;
	uint16_t net_id;
	uint32_t msgnum;
	uint8_t rank;		// the sender's: 0 member, 1-4 net control
	// REKEY, ACK, CHANGEOVER
	uint32_t keyset;
	uint8_t ckr;
	uint8_t kid;		// REKEY, CHANGEOVER, WITHDRAW
	uint32_t changeover;	// REKEY: UTC minutes since 2026-01-01, 0 by hand
	uint8_t flags;		// REKEY: OTAR_RK_*; HELLO: OTAR_HELLO_*; TIME: OTAR_TIME_*; POLICY: OTAR_POL_*
	union {
		uint8_t tek[OTAR_KEY_LEN];	// REKEY: unwrapped (wipe it)
		uint8_t rec[OTAR_ROSTER_REC];	// ROSTER: the entry, as the roster stores it
		otar_chan_t chan;		// NETCHAN: the net's channel (rx_hz 0: none)
		// POLICY (otar.md 58.4; its flags in flags): the changeover delay in minutes (0 by hand), key expiry's
		// default, and with has_pin the net PIN's salt and hash
		struct {
			uint16_t co_min;
			uint8_t xp;
			uint8_t salt[OTAR_PIN_SALT_LEN];
			uint8_t hash[OTAR_PIN_HASH_LEN];
		} pol;
		uint8_t stat[OTAR_STAT_BODY];	// STATUS: the body after the echo (otar_status_unpack)
	};
	bool has_pin;		// POLICY: the 42-octet form
	// NETCHAN, MOVE: the net's rekey schedule (otar.md 44): settings_t.otar_sched's coding (0 none) and the next rekey
	// due, UTC minutes (24 bits). has_sched false: an older net control's 43 octets, which carry none
	bool has_sched;
	uint8_t sched;
	uint32_t sched_at;
	// ROSTER: has_name, the 65-octet form: the entry's name ("" its DMR ID); else the 55-octet form, no name said
	bool has_name;
	char name[OTAR_NAME_LEN + 1];
	// ACK (of a ROSTER: CKR 0, keyset 0, the check value the entry's fingerprint)
	uint8_t result;
	uint8_t kcv[3];
	uint32_t echo;		// the message number of the message it answers (7.2)
	// HELLO: the active keyset's number in keyset, the next one's here (0 none); with OTAR_HELLO_KCV the active
	// key's check value in kcv
	uint32_t next_keyset;
	// ZEROIZE, WIPE: the DMR ID of the radio told to wipe its keys (the whole radio)
	uint32_t target;
	// SILENCE: radio silence on (1) or off (0)
	uint8_t on;
	// TIME: UTC seconds since 2026-01-01
	uint32_t time_s;
	// POSITION (result OTAR_POS_* in result, the LOCATE's number in echo): 1e-7 degree, meters (OTAR_ALT_NONE), and
	// the fix's age in seconds (at most 65535)
	int32_t lat, lon;
	int16_t alt_m;
	uint16_t age_s;
} otar_msg_t;

// The addresses a MAC covers: the sender's DMR ID and the receiver's (a radio's, or the talkgroup's)
typedef struct {
	uint32_t src, dst;
} otar_addr_t;

int otar_rekey_build(uint8_t *out, const otar_addr_t *a, const uint8_t ukek[OTAR_KEY_LEN],
		     const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_ack_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_hello_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_changeover_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// ROSTER (otar.md 7.5): a net control to a member, one roster entry under the pair's MAC key
int otar_roster_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// ZEROIZE (otar.md 7.5): a net control tells one member to wipe its keys, under the pair's MAC key. WIPE (7.10): the
// whole radio; the same body
int otar_wipe_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_kill_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// SILENCE (7.11): a net control turns one member's radio silence on or off, under the pair's MAC key; on 2 stuns it
// (otar.md 52: silent, muted, dark, keys dead), 0 also revives it
#define OTAR_SIL_STUN	2u
int otar_silence_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// CONSENT (otar.md 51): net control 1 asks a backup net control to agree to an action (on: OTAR_TP_*) on target,
// under the pair's MAC key. The answer is an ACK: OTAR_ACK_STORED agreed, OTAR_ACK_REFUSED not
int otar_consent_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// TRACK (otar.md 53): a net control asks a member for its POSITION now and every on minutes (0: stop), under the
// pair's MAC key; the member's POSITIONs come with echo 0 after the first
int otar_track_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// FENCE (otar.md 53.1): a net control gives a member its area: the center (lat, lon), radius km in keyset (0: none),
// on 1 to erase the net's keys outside it (0: only say so); under the pair's MAC key, answered by a POSITION
int otar_fence_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// EMERGENCY (otar.md 54): a member to its net control, under the pair's MAC key: on OTAR_EM_* flags, its fix in lat,
// lon (OTAR_EM_FIX). Answered by an ACK (STORED)
int otar_emergency_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// LISTEN (otar.md 55): a net control asks a member to transmit what its microphone hears for on seconds (1-60), a
// private call to that net control on the net's channel (encrypted as the channel is). Answered by an ACK
int otar_listen_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// KEYPAIR (otar.md 56): a member's new X25519 public key (in rec) to the authority, under the pair's MAC key from
// the old key pair. Answered by an ACK (STORED: the roster holds it, the member may change over)
int otar_keypair_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
#define OTAR_EM_SILENT	0x01u	// the duress PIN's: nothing shown on the radio
#define OTAR_EM_CANCEL	0x02u	// the emergency is over
#define OTAR_EM_FIX	0x04u	// lat, lon hold its position
enum { OTAR_TP_NONE, OTAR_TP_SANITIZE = 1, OTAR_TP_SANITIZE_NET = 2, OTAR_TP_ZEROIZE_NET = 3, OTAR_TP_KILL = 4, OTAR_TP_ACTIONS };
int otar_zeroize_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// INVENTORY (otar.md 7, 9): a net control asks a member what it holds; no body. The member answers an ACK per keyset
int otar_inventory_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// TIME (otar.md 7.4): a net control's UTC to one member, under the pair's MAC key (a group key would let any radio
// holding the traffic key forge it)
int otar_time_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// LOCATE (otar.md 7.7): a net control asks one member where it is, under the pair's MAC key; no body
int otar_locate_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_sayhello_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_left_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// POSITION (otar.md 7.7): the member's answer to that net control, under the pair's keys, its body encrypted
int otar_position_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// STATUS_Q (otar.md 57): a net control asks one member for its status, under the pair's MAC key; no body. STATUS: the
// member's answer, m->echo and m->stat, under the pair's keys, its body encrypted
int otar_status_q_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
int otar_status_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// NETCHAN (otar.md 7.8): a net control tells a member the net's channel, under the pair's keys, its body encrypted;
// and the net's rekey schedule (m->sched, m->sched_at; 44)
int otar_netchan_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// MOVE (7.13): NETCHAN's body under type 16; m->chan is where the net goes (never none)
int otar_move_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// POLICY (otar.md 58.4): the net's policy to one radio, under the pair's keys, its body encrypted; with m->has_pin
// (to a net control) the PIN's salt and hash too
int otar_policy_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
// WITHDRAW (otar.md 7.9): a net control tells one member to drop the next keyset it sent (keyset, kid) before the
// changeover, under the pair's keys, its body encrypted
int otar_withdraw_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);

// AES-256-CTR over n octets of body in place, the counter block from the addresses and the header hdr (7.6): the
// same either way. For a message longer than OTAR_MSG_MAX (ZONE, otar_zone.h)
void otar_body_crypt(const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const uint8_t *hdr, uint8_t *body,
		     int n);

// The header of a message (no MAC checked yet): its type, net, message number and rank. False for one that isn't an
// OTAR message of this version, or has another length for its type
bool otar_peek(const uint8_t *msg, int len, otar_msg_t *m);
// Check the MAC under k_mac and parse the body into *m; a REKEY's TEK is unwrapped under ukek (NULL for other
// types). False for a bad MAC, a failed unwrap or a malformed body (then *m holds nothing secret)
bool otar_open(const uint8_t *msg, int len, const otar_addr_t *a, const uint8_t *ukek,
	       const uint8_t k_mac[OTAR_KEY_LEN], otar_msg_t *m);

// A group message's MAC key from a TEK (otar.md 7.3): label OTAR_GK_CO for CHANGEOVER (the TEK it makes active)
#define OTAR_GK_CO	"co"
void otar_group_mac_key(const uint8_t tek[OTAR_KEY_LEN], const char *label, uint8_t k_mac[OTAR_KEY_LEN]);

#endif
