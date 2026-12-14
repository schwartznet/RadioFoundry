// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's UI service calls (key check, key fill, group key fill, OTAR, emergency wipe, key PIN, radio silence,
// Auto DMR ID). Included once by ui_svc.h, where its declarations stood, so upstream's ui_svc.h keeps only hooks:
// this include, UI_SET_FORK in ui_setting_t and UI_EV_FORK in ui_event_kind_t. Not for including on its own
#ifndef UI_SVC_FORK_H
#define UI_SVC_FORK_H

// The key check value of privacy key slot 1 (docs/spec/key-check.md), six hex digits; false when the slot has no key
bool ui_svc_privacy_kcv(char out[7]);
// The stored keys (codeplug/key_store.h: privacy slots, then traffic keys) for Settings > Privacy > Keys: how many, and
// entry i with its check value, never the key
struct key_entry_s;
uint16_t ui_svc_keys_count(void);
bool ui_svc_key(uint16_t i, struct key_entry_s *e);
// Erase traffic key record (key_entry_t.record) by a storage job (otar.md 39). False: the job slot is taken
bool ui_svc_key_erase(uint16_t record);
// Key names (ui_svc_keys.c, docs/spec/key-check.md 6). Stored keys reads a page of UI_SVC_KEYS_PAGE entries at a time;
// each page's names come with it from one walk of the names' records (ui_svc_keys_page_names, called by the page's fill)
#define UI_SVC_KEYS_PAGE	10u
#define UI_KEY_NAME_MAX		11u	// a name's 10 characters and its terminator
void ui_svc_keys_page_names(uint16_t first, const struct key_entry_s *e, uint16_t n);
// Stored key i's name (ui_svc_key's index; call it after ui_svc_key(i)) into out, "" when it has none
void ui_svc_key_name(uint16_t i, char out[UI_KEY_NAME_MAX]);
// Name traffic key slot (system, alg, key_id) by a storage job; "" removes the name. UI_KN_*
enum { UI_KN_OK, UI_KN_BAD, UI_KN_FULL, UI_KN_BUSY };
uint8_t ui_svc_key_name_set(uint8_t system, uint8_t alg, uint16_t key_id, const char *name);
// The systems of type `type` (codeplug_system), at most UI_SVC_SYSTEMS (CODEPLUG_SYSTEMS_RUN): their numbers into
// out, how many
#define UI_SVC_SYSTEMS		8u
uint8_t ui_svc_systems_of(uint8_t type, uint8_t *out);
// System n's name into out (CODEPLUG_NAME_LEN + 1), "" when there is no such system
void ui_svc_system_name(uint8_t n, char *out);
#if CONFIG_DMR_CHAN_PRIVACY
// The type 6 system Privacy > Generate a key makes when the radio has none (group-key-fill.md 8.2), on the storage task:
// no identity, transmit allowed, shared as a whole system, named "Privacy", no keys. A type 6 system already here is
// used instead. Its number, CODEPLUG_SYSTEM_NONE when every number a radio runs is taken or the write fails
uint8_t ui_svc_priv_system_make(void);
#endif
#if CONFIG_KEY_FILL
// Key fill between radios (ui_svc_keyfill.c, docs/spec/key-fill.md): one session while the Key fill screen is open.
// What the screen shows
typedef struct {
	uint8_t state;		// kf_state_t (keyfill/keyfill.h); KF_ST_IDLE while the randomness pool fills
	uint8_t role;		// 0 sender, 1 receiver
	uint8_t why;		// KF_WHY_*: why it failed
	uint8_t result;		// the DONE result (KF_STORED or a KF_RES_*)
	bool by_peer;		// the failure came as the other radio's ABORT
	bool kcv_ok;		// kcv holds the stored key's check value
	uint8_t kcv[3];
	uint8_t presses;	// random key presses the pool still wants (0: full)
	uint32_t own_id, peer_id;
	uint32_t code;		// the six-digit code, from Compare on
} ui_kf_view_t;
enum { UI_KF_OK, UI_KF_NO_ID, UI_KF_BAD_PEER, UI_KF_BUSY, UI_KF_NOT_NC };
// ui_svc_kf_start's key for joining a net (receiver) and adding a member to it (sender; dst its ID), otar.md 6
#define UI_KF_JOIN	(-2)
#define UI_KF_ADD	(-3)
// Start a session: receive (key < 0), or send stored key `key` (ui_svc_key's index) to dst. own: this radio's DMR ID
// on the air; low: every transmission at the lowest power until the session ends (a direct mode channel, key-fill.md
// 2.1). UI_KF_*
uint8_t ui_svc_kf_start(int32_t key, uint32_t own, uint32_t dst, bool low);
bool ui_svc_kf_view(ui_kf_view_t *out);		// false: no session
void ui_svc_kf_confirm(bool same);		// the user's answer in Compare
// The screen is left: ABORT to the other radio when there is one, then the session is wiped and freed
void ui_svc_kf_end(void);
// Every UI pass: runs the session (and the end of one left); true when what the screen shows may have changed
bool ui_svc_kf_tick(const radio_view_t *v, uint32_t now);
// While something waits for randomness: the receiver's noise asked for and stirred in (ui_svc_keyfill.c)
void ui_svc_noise_want(uint32_t now);
#endif
#if CONFIG_OTAR
#include "otar/otar_keys.h"
#include "otar/otar_net.h"	// OTAR_POL_*, the net policy (otar.md 58)
#include "otar/otar_msg.h"	// otar_status_t (Get status)
// Whether AES system `system` holds an AES-256 traffic key under key ID kid (Net keys, docs/spec/otar.md 8)
bool ui_svc_aes_key_there(uint8_t system, uint8_t kid);
// The Net screen (otar.md 5, 6): this radio's net, rank and key pair's fingerprint
typedef struct {
	bool in_net;
	uint16_t net_id;
	uint8_t rank;		// 0 member, 1-4 net control
	bool has_key;		// the radio has its key pair
	bool senior;		// a net control, the authority (the best-ranked left): Wipe the net is its (otar.md 40)
	uint8_t fp[3];		// its fingerprint
	uint8_t presses;	// Start a net: random key presses the pool still wants (0: not starting, or done)
	bool starting;
	// A take over waiting for this radio's OK (otar.md 10): net control pend_from says pend_lost is lost
	bool pend;
	uint8_t pend_from, pend_lost;
	bool remote_wipe;	// a net control may wipe this radio's keys (Remote wipe)
	bool share_location;	// a net control may ask where this radio is (Share location, LOCATE)
	bool remote_silence;	// a net control may turn radio silence on and off (Remote silence, SILENCE)
	bool remote_stun;	// a net control may stun this radio (Remote stun, otar.md 65.5)
	bool silenced_by_nc;	// radio silence is on because a net control turned it on
	bool removed;		// a net control revoked this radio: "Removed from the net"
	uint8_t sched_days;	// a net control's rekey schedule: every this many days (OTAR_SCHED_HOURS: hours), 0 by hand
	uint32_t sched_at;	// ... the next one, UTC minutes (0: none yet)
	bool sched_held;	// ... is due, and waits for a next keyset to change over or a run to end (otar.md 32)
	uint8_t run_wait;	// a net control after a restart: its open run can't be taken up yet (1), or its key is gone (2)
	uint8_t hello;		// a member's request for keys (HELLO, otar.md 9): UI_HELLO_*
	otar_chan_t chan;	// the net's channel (otar.md 7.8; rx_hz 0: none)
} ui_net_view_t;
// Asking (no answer yet), up to date (the net control's ACK), keys received (its REKEY)
enum { UI_HELLO_NONE, UI_HELLO_ASKING, UI_HELLO_CURRENT, UI_HELLO_GOT, UI_HELLO_REJOIN, UI_HELLO_HELD };
// REJOIN: too far behind (36); HELD: the net control holds it for approval (46)
void ui_svc_net_view(ui_net_view_t *v);
// What the UI looks at on every pass (ui_net_poll): cheap, no roster walk. A take over waiting, a start under way
typedef struct {
	bool in_net, starting, pend;
	uint8_t rank;
} ui_net_quick_t;
void ui_svc_net_quick(ui_net_quick_t *q);
// Whether v is on the net's channel (otar.md 7.8): its frequencies, color code and timeslot; true when there is none
bool ui_svc_net_on_chan(const radio_view_t *v);
// Key check-in (otar.md 44): the UI's answer to UI_EV_NET_HOP (ok: it went to the net's channel; false: it couldn't,
// not on Home or a key pressed just now: the engine goes again later); a key pressed during one (back at once); and
// whether one runs (*since: when its step began)
void ui_svc_net_hop_went(bool ok);
void ui_svc_net_hop_user(void);
bool ui_svc_net_hopping(uint32_t *since);
// A member: ask the net control for keys now (HELLO, otar.md 9), then again until it answers. Managing no keys, it starts
// key updates on the net's AES channel on view first. UI_NET_OK, NO_MEMBER (not a member, or removed), REJOIN (no key
// pair or no net control on the roster), NOT_AES (managing no keys, and not on the net's AES channel), BUSY (asked
// within the last 10 s)
uint8_t ui_svc_net_request_keys(const radio_view_t *v);
// Start a net with this radio as net control 1: the pool fills first (ui_svc_net_tick makes the key pair, the net ID
// and the roster's first record). own: this radio's DMR ID
void ui_svc_net_start(uint32_t own);
void ui_svc_net_cancel_start(void);
// Leave the net: no net, the roster cleared; the key pair stays
void ui_svc_net_leave(const radio_view_t *v);
// The roster as the Members screen shows it: its count, member i (a page read at a time)
uint16_t ui_svc_net_members(void);
struct otar_member_s;
bool ui_svc_net_member(uint16_t i, uint32_t *id, uint8_t *rank, uint8_t fp[3]);
// The UI task's tick: the start's steps, the roster's writes, and rekeying (otar.md 7, 9): messages in and out, the
// net control's rekey run. True: what the Net screens show changed
bool ui_svc_net_tick(const radio_view_t *v, uint32_t now);
// Net control: rekey the net now (otar.md 9): a new key from the pool, sent to every member. UI_NET_* or 0 (started)
enum { UI_NET_OK, UI_NET_NOT_NC, UI_NET_NOT_MANAGED, UI_NET_BUSY, UI_NET_NO_TG, UI_NET_NO_NEXT, UI_NET_NO_KID,
       UI_NET_NOT_FIRST, UI_NET_NO_MEMBER, UI_NET_HIGHER, UI_NET_NO_LOST, UI_NET_NO_CLOCK, UI_NET_NOT_DMR,
       UI_NET_TOO_LATE, UI_NET_NOT_AES, UI_NET_REJOIN, UI_NET_FULL, UI_NET_BAD_NAME, UI_NET_ASKING, UI_NET_NO_FIX, UI_NET_BAD_PIN };	// BAD_PIN: not 8 digits	// FULL: a 10th member given a key expiry (46)	// BAD_NAME: Edit name's text isn't one	// REJOIN: Ask for the key without a key pair or a net
								// control on the roster: only a join helps	// TOO_LATE: Cancel the change within minutes of a changeover by the clocks;
					// NOT_AES: Move the net to a channel not on the net's keys
uint8_t ui_svc_net_rekey(const radio_view_t *v, uint16_t mins);
// Net control: change the net over now: CHANGEOVER to the talkgroup, then this radio. UI_NET_*
uint8_t ui_svc_net_change_over(const radio_view_t *v);
// Zones over the air (otar.md 47, with zone sharing): zone `zone` to the net. id 0: every member (a net control: each
// under its pair's keys, one at a time, the run's end said by UI_EV_NET_ZONE_SENT; a member: the talkgroup the channel
// calls, under the group key), else that radio. UI_NET_OK, NO_MEMBER (not in a net), NOT_AES (no such zone, or empty),
// NOT_DMR, BUSY (a run or a send goes on), NO_TG, NOT_MANAGED (a member without the net's key). *total: the channels
// that go (a member's), or the zone's
uint8_t ui_svc_net_zone_send(const radio_view_t *v, uint16_t zone, uint32_t id, uint8_t *total);
// A net control's run (ui_svc_net_zone_send) goes on
bool ui_svc_net_zone_sending(void);
// ... what the Net screen shows of it: on (a run goes, a catch-up's isn't shown), the zone's name, the members it goes
// to, those done with (got: have it; owed: not reached, sent at their next key request)
typedef struct {
	bool on;
	char name[17];
	uint8_t total, done, got, owed;
} ui_nz_view_t;
void ui_svc_net_zone_view(ui_nz_view_t *r);
// Net control: the planned change (otar.md 7.9). Move: the rekey run's changeover set again (mins from now, 0 by hand),
// every member sent the REKEY again. Cancel: the next keyset withdrawn here and from every member (WITHDRAW). UI_NET_OK,
// NOT_NC, NO_NEXT (no rekey run with its key made), NO_CLOCK (move by the clocks without one); a cancel also NOT_FIRST
// (net control 1 only) and TOO_LATE (within 2 minutes of a changeover by the clocks)
uint8_t ui_svc_net_move(const radio_view_t *v, uint16_t mins);
uint8_t ui_svc_net_cancel_change(const radio_view_t *v);
// The rekey run as Net status shows it: the key it sends, how many have it, and member i's state
typedef struct {
	bool on;
	bool cancel;		// a cancel run: done counts the members that dropped it
	uint8_t kid;
	uint8_t members, done;
	uint8_t presses;	// random key presses the pool still wants before the key is made
	uint32_t changeover;	// UTC minutes, 0 by hand
} ui_rekey_view_t;
// SYNC: it said this radio's message numbers are behind its own, too far to skip (otar.md 7.6): not tried again
// FAIL: no answer (tried again). REFUSED: it answered without taking the key (refused, an older keyset, keys not
// managed, another key's check value), tried again as FAIL
// HELD: held for approval (key expiry, otar.md 46): not sent the key until its net control approves it
enum { UI_RK_WAIT, UI_RK_SENT, UI_RK_OK, UI_RK_FAIL, UI_RK_SYNC, UI_RK_REFUSED, UI_RK_HELD };
void ui_svc_net_rekey_view(ui_rekey_view_t *r);
bool ui_svc_net_rekey_member(uint16_t i, uint32_t *id, uint8_t *state, uint8_t *tries);
// Net control: send the roster (otar.md 7.5): only == 0 every entry to every member; else that member's entry to every
// member and every entry to it (after Add a member). UI_NET_OK, UI_NET_NOT_NC, UI_NET_BUSY (a rekey runs)
uint8_t ui_svc_net_roster_send(uint32_t only);
// The net control 1 (the authority): the channel on view becomes the net's (otar.md 7.8), sent to every member. UI_NET_OK,
// NOT_NC, NOT_FIRST (a backup net control), NOT_DMR, BUSY (a rekey or the roster is being sent)
uint8_t ui_svc_net_set_channel(const radio_view_t *v);
// Net control 1: move the net to channel num (otar.md 7.13): each member is told on this channel and goes there, then
// this radio. UI_NET_OK, NOT_NC, NOT_FIRST, NOT_MANAGED (this radio manages no keys), NOT_AES (num isn't an AES channel
// on the net's keys), BUSY
uint8_t ui_svc_net_move_net(const radio_view_t *v, uint16_t num);
typedef struct {
	bool on, done;		// running; finished (until the next run)
	bool chan_only;		// ... sending the net's channel alone (Net channel), not the roster
	bool pol_only;		// ... sending the net's policy alone (Policy, otar.md 58.4)
	bool move;		// ... as a move (Move the net): no_chan members took it but have no channel there
	uint16_t no_chan;
	uint16_t sent, failed;	// entries a member took; entries that got no answer after the tries
	uint16_t asked;		// entries a member is asking its user about (a take over)
	uint32_t age_s;		// done: seconds since it ended (shown an hour, then done goes false)
} ui_roster_view_t;
void ui_svc_net_roster_view(ui_roster_view_t *r);
// Phase 4 (otar.md 10, 7.5). Member i's flags (UI_NET_M_*, otar_net.h OTAR_M_*), 0 when there is none
#define UI_NET_M_REVOKED	0x01u
#define UI_NET_M_UNTOLD		0x02u	// a net control's revoke not told to the net yet
#define UI_NET_M_LEFT		0x04u	// ... the radio left by itself (its LEFT)
#define UI_NET_M_XP_MASK	0x70u	// ... its key expiry (otar.md 46): ui_svc_net_expiry_hours of (flags & mask) >> 4
#define UI_NET_M_XP_SHIFT	4u
#define UI_NET_M_HELD		0x80u	// ... a net control's: held for approval here (46)
uint8_t ui_svc_net_member_flags(uint16_t i);
// Key expiry (otar.md 46). Net control 1: member id's limit (0 off, else 1-7: ui_svc_net_expiry_hours), sent to the
// net in its entry. UI_NET_OK, NOT_NC, NOT_FIRST, NO_MEMBER (this radio, a net control, revoked, not on the roster),
// BUSY (the roster is being written or sent), FULL (9 members have one already)
uint8_t ui_svc_net_set_expiry(const radio_view_t *v, uint32_t id, uint8_t code);
// ... a net control: member id, held for approval after a silence past its limit, approved: its next HELLO and the
// rekey run's next try get the key. UI_NET_OK, NOT_NC, NO_MEMBER (not held)
uint8_t ui_svc_net_approve(const radio_view_t *v, uint32_t id);
// ... and the net's active key sent to it at once: sending (tries 1, 2, 4, 8 min apart), sent (stored or held already),
// refused, or no answer (it gets the key at its next HELLO all the same)
enum { UI_APV_NONE, UI_APV_SENDING, UI_APV_SENT, UI_APV_REFUSED, UI_APV_NO_ANSWER };
uint8_t ui_svc_net_approve_state(uint32_t id);
bool ui_svc_net_held(uint32_t id);
uint16_t ui_svc_net_held_count(void);	// ... members held here
uint16_t ui_svc_net_expiry_hours(uint8_t code);	// a limit's hours, 0 off
// Net control 1: member id's rank (0 member, 2-4 net control), sent to the net. UI_NET_OK, NOT_NC, NOT_FIRST,
// NO_MEMBER (not on the roster, this radio, revoked, or rank 1), BUSY
uint8_t ui_svc_net_set_rank(const radio_view_t *v, uint32_t id, uint8_t rank);
// Members' names (otar.md 45). The senior net control (the authority): member id's name (at most 10 letters, digits
// and spaces, no space first or last; "" back to its DMR ID) stored and sent to every member. UI_NET_OK, NOT_NC,
// NOT_FIRST, BAD_NAME, NO_MEMBER (not on the roster), BUSY. Any radio: member id as the lists show it, its name or
// else its DMR ID in digits; and member id's place in the roster (ui_svc_net_member's i), -1 when it isn't on it
#define UI_NET_NAME_MAX		11u	// a name's 10 characters and its terminator; a DMR ID's 8 digits fit
uint8_t ui_svc_net_set_name(const radio_view_t *v, uint32_t id, const char *name);
void ui_svc_net_name(uint32_t id, char out[UI_NET_NAME_MAX]);
// Net log (otar.md 50): an entry's kind; arg: REKEY the minutes to its changeover (0 by hand), CHANGEOVER the new key
// ID, WIPE / WIPE_NET 1 the whole radio, WIPED bit 0 whole, bit 8 refused, SILENCE / SILENCED bit 0 on (bit 8 refused),
// RANK the rank, ALERT UI_NET_IW_*, EXPIRED the hours, STARTED / JOINED / LEFT the net ID
enum { UI_NL_NONE, UI_NL_STARTED, UI_NL_JOINED, UI_NL_LEFT, UI_NL_REKEY, UI_NL_CHANGEOVER, UI_NL_REVOKE, UI_NL_SREVOKE,
       UI_NL_WIPE, UI_NL_WIPE_NET, UI_NL_WIPED, UI_NL_SILENCE, UI_NL_SILENCED, UI_NL_RANK, UI_NL_TAKE_OVER,
       UI_NL_APPROVE, UI_NL_EXPIRED, UI_NL_ALERT, UI_NL_TP_ASK, UI_NL_TP_YES, UI_NL_TP_NO, UI_NL_TP_NONE,
       UI_NL_TP_ASKED, UI_NL_TP_AGREE, UI_NL_TP_REFUSE, UI_NL_STUN, UI_NL_STUNNED, UI_NL_REVIVED,
       UI_NL_TRACK, UI_NL_FENCE, UI_NL_OUTSIDE, UI_NL_INSIDE, UI_NL_EMERG, UI_NL_LISTEN,
       UI_NL_KEYPAIR, UI_NL_KINDS };
typedef struct {
	uint32_t utc;		// UTC seconds, 0: no clock then
	uint32_t id;		// the other radio, 0 none
	uint16_t arg;
	uint8_t kind;		// UI_NL_*
} ui_nl_entry_t;
// The Net log screen: the entries loaded (newest first), their count; one by index; freed on leaving the screen
uint8_t ui_svc_net_log_open(void);
bool ui_svc_net_log_item(uint8_t i, ui_nl_entry_t *e);
void ui_svc_net_log_close(void);
// Two-person rule (otar.md 51): the asker's state, and the question this radio is asked
enum { UI_TP_NONE, UI_TP_ASKING, UI_TP_AGREED, UI_TP_REFUSED, UI_TP_NO_ANSWER };
enum { UI_TPA_SANITIZE = 1, UI_TPA_SANITIZE_NET = 2, UI_TPA_ZEROIZE_NET = 3, UI_TPA_KILL = 4 };	// the actions (OTAR_TP_*)
typedef struct {
	uint32_t from;		// the asker's question: the net control asked; this radio's: the net control asking
	uint32_t target;	// the radio the action is for, 0 the net
	uint8_t action;		// OTAR_TP_*
	uint8_t state;		// UI_TP_* (the asker's)
} ui_tp_view_t;
void ui_svc_net_tp_view(ui_tp_view_t *s);
bool ui_svc_net_tp_question(ui_tp_view_t *q);
uint8_t ui_svc_net_tp_answer(const radio_view_t *v, bool yes);
// Stun and revive (otar.md 52): a net control stuns member id (on) or revives it; its state as a silence's
// (UI_SIL_*, ON: stunned, OFF: revived). This radio stunned: silent, muted, dark, its keys dead
uint8_t ui_svc_net_stun(const radio_view_t *v, uint32_t id, bool on);
uint8_t ui_svc_net_stun_state(uint32_t id, bool *on);
bool ui_svc_net_stunned(void);
// Position tracking (otar.md 53): the net control's tracking minutes (0 off), set and told to every member; the
// members' last positions, i-th (false past the last)
typedef struct {
	uint32_t id;
	uint8_t state;		// UI_LOC_GOT, NO_FIX, REFUSED
	int32_t lat, lon;	// GOT: 1e-7 degree
	uint32_t age_s;		// the member's fix's age now
	bool range;		// this radio knows where it is: dist_m, bearing (from here to the member)
	uint32_t dist_m;
	uint16_t bearing;
} ui_trk_view_t;
uint8_t ui_svc_net_track_mins(void);
uint8_t ui_svc_net_track_set(uint8_t mins);
bool ui_svc_net_track_item(uint8_t i, ui_trk_view_t *t);
// The area (otar.md 53.1): around this radio's position now, km (0: none), outside it a member's net keys erased
// (zero) or only said; UI_NET_NO_FIX without a position
uint8_t ui_svc_net_fence_set(uint16_t km, bool zero);
void ui_svc_net_fence_view(uint16_t *km, bool *zero);
// Secure emergency (otar.md 54): the emergency key's on (or cancel) told to the net control too, encrypted; false
// out of a net. The duress PIN typed: a silent emergency, and zero erases the net's keys quietly
bool ui_svc_net_emergency(bool on);
void ui_svc_net_duress(bool zero);
// The duress PIN (otar.md 54): a second PIN, typed at the key PIN's prompt, that opens as the PIN does and sends the
// silent emergency. set: 0 done, 1 not stored, 2 the key PIN's own, 3 not 4 to 8 digits
bool ui_svc_duress_is_set(void);
uint8_t ui_svc_duress_set(const char *pin, uint8_t len);
void ui_svc_duress_clear(void);
bool ui_svc_duress_zero(void);
void ui_svc_duress_set_zero(bool zero);
// Remote listen (otar.md 55): a net control asks member id to transmit its microphone for secs (1-60); its state
enum { UI_LS_NONE, UI_LS_ASKING, UI_LS_ON, UI_LS_REFUSED, UI_LS_NO_ANSWER };
uint8_t ui_svc_net_listen(const radio_view_t *v, uint32_t id, uint8_t secs);
uint8_t ui_svc_net_listen_state(uint32_t id);
// Key pair rotation (otar.md 56): a member's new key pair now (it rotates every 24 h by itself); UI_NET_OK started,
// NOT_MANAGED not a member in a net, BUSY one going, NO_KID the randomness pool not full yet
uint8_t ui_svc_net_keypair_new(void);
// Intruder alert (otar.md 49): why a call on the net was said
enum { UI_NET_IW_NONE, UI_NET_IW_UNKNOWN, UI_NET_IW_REVOKED, UI_NET_IW_CLEAR };
int ui_svc_net_member_index(uint32_t id);
// A net control: member id revoked on the roster and the net told; the next rekey leaves it out. HIGHER: a net control
// of this radio's rank or higher (Take over is for that)
uint8_t ui_svc_net_revoke(const radio_view_t *v, uint32_t id);
// Net control 2-4: the highest-ranked net control above this one taken as lost: revoked and the net told, each member
// asked to accept it. *lost its rank. NOT_NC, NO_LOST, BUSY
uint8_t ui_svc_net_take_over(const radio_view_t *v, uint8_t *lost);
// ... the rank of the net control it would revoke, for the question before it (0: none, or this radio isn't NC 2-4)
uint8_t ui_svc_net_take_over_who(void);
// A net control: ZEROIZE to member id (it wipes its keys when its Remote wipe is on), tried up to 3 times until it
// answers; whole: WIPE instead, the whole radio (keys and codeplug, otar.md 7.10). BUSY: one is still being tried
uint8_t ui_svc_net_wipe(const radio_view_t *v, uint32_t id, bool whole);
uint8_t ui_svc_net_kill(const radio_view_t *v, uint32_t id);	// otar.md 65.3
bool ui_svc_net_wipe_kill(uint32_t id);	// the wipe shown for id is a kill
// ... whether the wipe asked of member id was of the whole radio
bool ui_svc_net_wipe_whole(uint32_t id);
// ... and what member id answered, as its member screen shows it: wiped, refused (Remote wipe off, or it ranks the
// same or above), or no answer after the tries (off, out of range, or wiped with its answer lost)
enum { UI_ZZ_NONE, UI_ZZ_SENDING, UI_ZZ_WIPED, UI_ZZ_REFUSED, UI_ZZ_NO_ANSWER };
uint8_t ui_svc_net_wipe_state(uint32_t id);
// The authority: Wipe the net (otar.md 40): every other radio on the member list, removed ones too, sent the keys-only
// wipe in turn, each with the wipe's tries. When every one answered "wiped", this radio wipes its own keys (the net
// ends with it); else that waits for ui_svc_net_wipe_net_self. UI_NET_OK, NOT_NC, NOT_FIRST (not the authority), BUSY
// (a wipe or a new key going out)
uint8_t ui_svc_net_wipe_net(const radio_view_t *v, bool whole);	// whole: WIPE, keys + codeplug + settings
#define UI_WN_SHOW	3u
typedef struct {
	bool on, tried;		// running; every member asked once
	bool whole;		// the whole radios (else their keys)
	uint8_t total, wiped, failed;	// members to wipe; answered "wiped"; no answer or refused
	uint32_t no_ans[UI_WN_SHOW];	// the first of those
} ui_wn_view_t;
void ui_svc_net_wipe_net_view(ui_wn_view_t *r);
// ... this radio's own keys-only wipe, once every member was asked (UI_NET_OK), else UI_NET_BUSY
uint8_t ui_svc_net_wipe_net_self(void);
// A net control: member id said this radio's message numbers are behind the last it took, further than this radio
// skips (otar.md 7.6): it is heard again only once it joins again (a new key pair)
bool ui_svc_net_out_of_sync(uint32_t id);
// A take over waiting (ui_net_view_t.pend): accepted (the lost net control revoked here) or refused. UI_NET_OK,
// NO_LOST (none waits), BUSY (accepted while a roster write is under way: nothing done, it still waits)
uint8_t ui_svc_net_accept(bool yes);
// In a net, not removed, the three permissions below are the net's: turning one off is refused (otar.md 40), and so
// is ending radio silence a net control turned on
bool ui_svc_net_decides(void);
bool ui_svc_net_silence_held(void);	// ... radio silence on, and the net control's: only it ends it
void ui_svc_net_set_remote_wipe(bool on);
void ui_svc_net_set_share_location(bool on);
void ui_svc_net_set_remote_silence(bool on);
// A net control: SILENCE to member id (otar.md 7.11), radio silence on or off, tried up to 3 times until it answers.
// UI_NET_OK, NOT_NC, NO_MEMBER (this radio, not on the roster, revoked, or a net control of this rank or above), BUSY
uint8_t ui_svc_net_silence(const radio_view_t *v, uint32_t id, bool on);
// ... and what member id answered: silence on, off, refused (its Remote silence off), or no answer (off, out of range,
// or already silent: a silent radio answers nothing). *on what was asked
enum { UI_SIL_NONE, UI_SIL_SENDING, UI_SIL_ON, UI_SIL_OFF, UI_SIL_REFUSED, UI_SIL_NO_ANSWER };
uint8_t ui_svc_net_silence_state(uint32_t id, bool *on);
// A net control: a silent revoke of member id (otar.md 7.12): a throwaway key flagged now and drop sent to it alone,
// then it is revoked on the roster without being told. UI_NET_OK, NOT_NC, NOT_MANAGED, NO_MEMBER, HIGHER, BUSY
uint8_t ui_svc_net_silent_revoke(const radio_view_t *v, uint32_t id);
// ... and how it went: sending, done (it took the throwaway key), refused or no answer (revoked all the same: rekey
// the net if its key may have been copied)
enum { UI_SR_NONE, UI_SR_SENDING, UI_SR_DONE, UI_SR_REFUSED, UI_SR_NO_ANSWER };
uint8_t ui_svc_net_silent_revoke_state(uint32_t id);
// A net control: member id added (again) by key fill: the answers shown on its member screen from before are cleared
void ui_svc_net_member_added(uint32_t id);
// A net control: LOCATE to member id (otar.md 7.7), tried up to 3 times 20 s apart until its POSITION comes. One at a
// time. UI_NET_OK, NOT_NC, NO_MEMBER (this radio, not on the roster, or revoked), BUSY (one is still asking)
uint8_t ui_svc_net_locate(const radio_view_t *v, uint32_t id);
// ... and what member id answered, as its member screen shows it: where it is, no fix, refused (its Share location
// off), or no answer after the tries (off, out of range, under radio silence, or a radio from before LOCATE)
enum { UI_LOC_NONE, UI_LOC_ASKING, UI_LOC_GOT, UI_LOC_NO_FIX, UI_LOC_REFUSED, UI_LOC_NO_ANSWER,
       UI_LOC_OUTSIDE };	// OUTSIDE: tracking's, a member outside its area (otar.md 53.1)
typedef struct {
	uint8_t state;		// UI_LOC_*
	int32_t lat, lon;	// GOT: 1e-7 degree
	int16_t alt_m;		// INT16_MIN unknown
	uint32_t age_s;		// the member's fix's age now
	bool range;		// this radio knows where it is: dist_m and bearing (from here to the member) hold
	uint32_t dist_m;
	uint16_t bearing;	// degrees from north
} ui_loc_view_t;
void ui_svc_net_locate_view(uint32_t id, ui_loc_view_t *r);
// A net control: STATUS_Q to member id (otar.md 57), tried up to 3 times 20 s apart until its STATUS comes. One at a
// time. UI_NET_OK, NOT_NC, NO_MEMBER (this radio, not on the roster, or revoked), BUSY (one is still asking)
uint8_t ui_svc_net_status(const radio_view_t *v, uint32_t id);
// ... and what member id answered: its status, or no answer after the tries (off, out of range, under radio silence,
// or a radio from before STATUS_Q). age_s: how long ago the answer (or the giving up) was
enum { UI_GS_NONE, UI_GS_ASKING, UI_GS_GOT, UI_GS_NO_ANSWER };
typedef struct {
	uint8_t state;		// UI_GS_*
	uint32_t age_s;
	otar_status_t s;	// GOT
} ui_gs_view_t;
void ui_svc_net_status_view(uint32_t id, ui_gs_view_t *r);
// A net control: TIME to the talkgroup (otar.md 7.4), from a clock that isn't the net's. UI_NET_OK, NOT_NC, NO_TG,
// NO_CLOCK, BUSY
uint8_t ui_svc_net_send_time(const radio_view_t *v);
// Send the time's results, for the Net screen: shown after a Send the time there (not after the automatic ones at a
// rekey), until the radio leaves the net. sent: TIMEs a member's radio link-ACKed; failed: TIMEs that got no ACK
typedef struct {
	bool shown, on;
	uint16_t sent, failed;
	uint32_t age_s;		// not on: seconds since it ended (shown an hour)
} ui_time_view_t;
void ui_svc_net_time_view(ui_time_view_t *r);
// A net control: rekey every `days` days (0 by hand; otar.md 9), the first that many days from now by the clock.
// UI_NET_OK, NOT_NC, NO_CLOCK
uint8_t ui_svc_net_set_schedule(const radio_view_t *v, uint8_t days);
// The net's policy (otar.md 58): its rules (otar_net.h OTAR_POL_*), the changeover delay (OTAR_POL_CO_*, and in minutes,
// 0 by hand), whether a net PIN is set and the wait before the next try of it
typedef struct {
	uint8_t flags;
	uint8_t co;
	uint16_t co_min;
	bool pin_set;
	uint32_t pin_wait_ms;
	uint8_t sched;		// the net's rekey schedule (otar_sched's coding): a net control's own, a member's copy (44)
	uint8_t lw;		// lone worker: 0 each radio's own, else otar_policy_lw_min's index (58.6)
	uint8_t sv;		// survival mode: 0 each radio's own, 1 on, 2 at low battery
	bool dslot;		// the net's data on a repeater's other slot (otar.md 60)
} ui_pol_view_t;
void ui_svc_net_policy_view(ui_pol_view_t *p);
// The senior net control: the rules and the changeover delay stored and sent to every radio of the net; the PIN (8
// digits) set, its salted hash sent to the backup net controls. UI_NET_OK, NOT_NC, NOT_FIRST, BAD_PIN
uint8_t ui_svc_net_set_policy(const radio_view_t *v, uint8_t flags, uint8_t co);
// ... lone worker (lw: OTAR_POL_LW_N choices) and survival mode (sv: OTAR_POL_SV_N) for every radio of the net (58.6)
uint8_t ui_svc_net_set_opts(const radio_view_t *v, uint8_t lw, uint8_t sv);
// The net's data on a repeater's other slot (otar.md 60): the members on the roster (not revoked, not this radio)
// whose build hasn't said it can, on a net control; the policy can't be turned on while any
uint16_t ui_svc_net_dslot_missing(uint32_t own);
// ... on for this radio: in the net, not removed, the policy on
bool ui_svc_net_dslot(void);
uint8_t ui_svc_net_pin_set(const radio_view_t *v, const char *pin, uint8_t len);
// A try of the net PIN: RIGHT, WRONG (counted; *wait_ms the wait now before the next), WAIT (not tried: *wait_ms
// left), NONE (no PIN set)
enum { UI_NP_RIGHT, UI_NP_WRONG, UI_NP_WAIT, UI_NP_NONE };
uint8_t ui_svc_net_pin_try(const char *pin, uint8_t len, uint32_t *wait_ms);
uint32_t ui_svc_net_pin_wait_ms(void);
// A net control: INVENTORY to member id (otar.md 9): what it holds, never a key. UI_NET_OK, NOT_NC, NO_MEMBER, BUSY
uint8_t ui_svc_net_inventory(const radio_view_t *v, uint32_t id);
// Its answer as the member screen shows it: the keysets the member holds (up to 2), each matching this radio's key of
// that keyset or not
enum { UI_INV_NONE, UI_INV_ASKING, UI_INV_GOT, UI_INV_NO_ANSWER };
typedef struct {
	uint8_t state;		// UI_INV_*
	uint8_t n;		// keysets answered
	uint16_t keyset[2];
	bool same[2];		// the member's key of that keyset is this radio's
} ui_inv_view_t;
void ui_svc_net_inventory_view(uint32_t id, ui_inv_view_t *r);
// A net control: Check all members (otar.md 30): INVENTORY to every member but this radio and the revoked, one at a
// time, each asked up to 3 times. UI_NET_OK, NOT_NC, NO_MEMBER (none to ask), BUSY (one is running: its progress shows;
// a finished one starts again). Ask its keys is BUSY meanwhile
uint8_t ui_svc_net_rollcall(const radio_view_t *v);
// Each member's result: waiting, asking, OK (this radio's active keyset, the same key), behind (an older keyset), another
// key (the same number with another key, or ahead), no keys (it manages none), no answer after the tries
enum { UI_RC_WAIT, UI_RC_ASKING, UI_RC_OK, UI_RC_BEHIND, UI_RC_OTHER, UI_RC_NO_KEYS, UI_RC_NO_ANSWER, UI_RC_REJOIN };
typedef struct {
	bool on, done;		// running; finished (its answers kept until the next check)
	uint8_t members, ok;	// members asked; members OK
} ui_rc_view_t;
typedef struct {
	uint32_t id;
	uint8_t state;		// UI_RC_*
	uint16_t keyset;	// OK, BEHIND, OTHER: its active keyset
	uint16_t next;		// OK: its next keyset when it is this radio's next too, else 0
} ui_rc_member_t;
void ui_svc_net_rollcall_view(ui_rc_view_t *r);
bool ui_svc_net_rollcall_member(uint16_t i, ui_rc_member_t *m);
// Fleet status (otar.md 59): a net control asks every member but itself and the revoked for its status (Get status,
// 57), one at a time, and keeps a line per member. UI_NET_OK, BUSY (running: its progress shows), NOT_NC, NO_MEMBER
enum { UI_FL_WAIT, UI_FL_ASKING, UI_FL_GOT, UI_FL_NO_ANSWER };
typedef struct {
	bool on;		// running
	uint8_t members, got;	// on the run; answered
	uint8_t other;		// answered from a build other than this radio's
} ui_fl_view_t;
typedef struct {
	uint32_t id;
	uint8_t state;		// UI_FL_*
	uint8_t pct;		// GOT: battery percent, OTAR_STS_PCT_NONE not known
	uint16_t mv;		// GOT: battery mV, 0 not known
	uint32_t build;		// GOT: its commit's first 8 hex digits, 0 not known
	uint16_t keyset;	// GOT: its active keyset, 0 none
	uint8_t kid;
	uint32_t rx_s;		// GOT: seconds since it last received as it answered, OTAR_STS_NONE
	uint32_t age_s;		// GOT or NO_ANSWER: how long ago
} ui_fl_member_t;
uint8_t ui_svc_net_fleet(const radio_view_t *v);
void ui_svc_net_fleet_view(ui_fl_view_t *r);
bool ui_svc_net_fleet_member(uint16_t i, ui_fl_member_t *m);
// A join just stored (key fill): a radio not managing keys starts managing the AES channel's it is on, so its HELLO
// gets the net's active key (otar.md 6, 9)
void ui_svc_net_joined(void);
// The net controls' message number counters cleared (otar.md 7.6): a new key pair, so nothing recorded checks again
void ui_svc_net_seen_clear(uint32_t now);
#endif
// Lone worker's minutes and survival mode (1 on, 2 at low battery) the net sets on this radio; -1 its own setting.
// Outside CONFIG_OTAR: the settings ask it in every build (ui_svc_stub.c answers -1 without OTAR)
int32_t ui_svc_net_lone(void);
int32_t ui_svc_net_surv(void);
#if CONFIG_GROUP_KEY_FILL
// Group key fill (ui_svc_groupkey.c, docs/spec/group-key-fill.md): one session while the Group key screen is open.
// What the screen shows
typedef struct {
	uint8_t state;		// UI_GK_*
	uint8_t why;		// UI_GK_WHY_*: why it failed
	bool send;		// the sender's session
	bool gen;		// Generate a key: a new key from the pool, saved like a received one
	bool new_chan;		// Generate on a plain DMR channel: saving makes it an AES channel (group-key-fill.md 8.1)
	bool replaces;		// the key ID to save as holds a key already: saving replaces it
	uint8_t copies;		// sender: copies on air so far
	uint8_t presses;	// sender: random key presses the pool still wants
	uint32_t left_s;	// receiver: seconds the window stays open
	uint32_t sender;	// receiver: who sent the key shown
	uint32_t tg;		// sender: the talkgroup
	uint8_t key_id;		// the key ID sent
	uint8_t save_id;	// receiver: the key ID it will be saved as
	bool kcv_ok;
	uint8_t kcv[3];
	uint8_t kind;		// Generate from Privacy: its UI_KG_* type (UI_KG_CHANNEL: not)
	uint16_t record;	// ... saved: the key's record (key_entry_t.record)
} ui_gk_view_t;
enum { UI_GK_RANDOM, UI_GK_SENDING, UI_GK_SENT, UI_GK_LISTEN, UI_GK_GOT, UI_GK_SAVING, UI_GK_SAVED, UI_GK_FAILED };
enum { UI_GK_WHY_NONE, UI_GK_WHY_CHANNEL, UI_GK_WHY_TARGET, UI_GK_WHY_NO_ID, UI_GK_WHY_KEY, UI_GK_WHY_BUSY,
       UI_GK_WHY_SEND, UI_GK_WHY_TIMEOUT, UI_GK_WHY_STORE, UI_GK_WHY_GEN_CHANNEL, UI_GK_WHY_NO_ROOM,
       UI_GK_WHY_NO_SYSTEM };	// NO_SYSTEM: Generate from Privacy found no system number free for the one it makes
// Start a session on the channel in v: receive (key -1), generate a new key into the channel's AES system
// (UI_GK_GENERATE), or send stored key `key` (ui_svc_key's index, an AES-256 traffic key) to the channel's talkgroup.
// UI_GK_WHY_NONE, or why not
#define UI_GK_GENERATE	(-2)
uint8_t ui_svc_gk_start(int32_t key, const radio_view_t *v);
bool ui_svc_gk_view(ui_gk_view_t *out);		// false: no session
void ui_svc_gk_save_id(uint8_t id);		// the key ID the user typed for the key shown
void ui_svc_gk_save(void);			// OK on the key shown: stored by a storage job
void ui_svc_gk_drop(void);			// Back on the key shown: dropped, the window listens on
void ui_svc_gk_end(void);			// the screen is left: wiped and freed by the next tick
bool ui_svc_gk_tick(const radio_view_t *v, uint32_t now);
void ui_svc_gk_zeroize(void);			// the emergency wipe's RAM step (zeroize_ram_hook)
// Settings > Privacy > Generate a key (group-key-fill.md 8.2): a key of a type picked, not tied to a channel. The types,
// UI_KG_CHANNEL being the channel's (Tools > Net > Key fill > Generate a key)
enum { UI_KG_CHANNEL, UI_KG_AES256, UI_KG_AES128, UI_KG_ARC4, UI_KG_MOTO_BP, UI_KG_ANY_BP, UI_KG_KW_SCR, UI_KG_P25_AES,
       UI_KG_P25_ADP, UI_KG_COUNT };
// Whether this build stores keys of type kind; the system type its keys go in
bool ui_svc_kg_built(uint8_t kind);
uint8_t ui_svc_kg_systype(uint8_t kind);
// Start one: a key of type kind into system number `system`, or with CODEPLUG_SYSTEM_NONE into a system the save makes
// (a DMR AES or a type 6 one: ui_svc_aes_system_make, ui_svc_priv_system_make). The key from the pool as Generate's,
// with the first free key ID of the system offered. UI_GK_WHY_NONE, or why not (UI_GK_WHY_KEY: not in this build, or
// a system of another type)
uint8_t ui_svc_gk_gen(uint8_t kind, uint8_t system);
#endif

// The channel editor's AES key row (channel-modes.md 4): ch steps to the next choice after its own. The choices: the
// system/PI key ID pairs the codeplug holds, each DMR AES-256 system without a key at key ID UI_AES_NEW_ID, and None
// (CODEPLUG_KIND_NONE)
#define UI_AES_NEW_ID		1u	// the key ID a channel on a system without keys starts on
#define UI_AES_NEW_NETWORK	1u	// a new system's network identity, the Codeplug Editor's default
void ui_svc_next_aes_key(channel_t *ch);
#if CONFIG_DMR_CHAN_PRIVACY
void ui_svc_next_priv_key(channel_t *ch);
#endif
#if CONFIG_DMR_AES
// The DMR AES-256 system Generate a key makes on a plain DMR channel (group-key-fill.md 8.1), on the storage task: one
// with network identity UI_AES_NEW_NETWORK, transmit allowed, shared as a whole system (a zone share carries it to a
// radio without one; its keys only when the sender turns keys on), named "AES", no keys. A system of that identity
// already here is used instead. Its number, CODEPLUG_SYSTEM_NONE when all the numbers a radio runs are taken or the
// write fails
uint8_t ui_svc_aes_system_make(void);
#endif

// --- The emergency wipe (CONFIG_ZEROIZE; ui_svc_zeroize.c, docs/spec/zeroize.md). Weak stubs: not in this build ---
// Store a new wipe code (four digits, '0'..'9'), as a salted hash; false when not stored
bool ui_svc_wipe_code_set(const char code[4]);
// The digits typed are the wipe code (false with none set)
bool ui_svc_wipe_code_check(const char code[4]);
// Start the wipe (a storage job; posted as soon as the job slot is free, so a save going on delays it, never stops
// it). False: not in this build
bool ui_svc_wipe_start(void);
// Start a wipe of the keys only, whatever Wipe what says (Settings > Privacy > Clear all keys, zeroize.md 3.2): the
// same steps and restart as the emergency wipe's keys only scope. False: not in this build
bool ui_svc_clear_keys_start(void);
// Start a wipe of the keys and the codeplug, whatever Wipe what says (a net control's WIPE, otar.md 7.10): the
// emergency wipe's Keys + codeplug scope. False: not in this build
bool ui_svc_wipe_all_start(void);
// Where it is, UI_WIPE_*; *failed the zeroize.h ZEROIZE_FAIL_* bits of a wipe that didn't finish
enum { UI_WIPE_IDLE, UI_WIPE_RUNNING, UI_WIPE_DONE, UI_WIPE_FAILED };
uint8_t ui_svc_wipe_state(uint8_t *failed);
// Every UI tick: posts a wipe that is waiting for the job slot. True once when a wipe ended with a step failed, or
// the start left a wipe owed unfinished (zeroize.md 4.6): the UI says so, unless the wipe's own screen is showing it
bool ui_svc_wipe_poll(void);
// Why the keys were last wiped without the user at the keypad, once (zeroize.md 4.7): SETTINGS_WHY_*, 0 nothing to say
uint8_t ui_svc_wipe_why(void);
// The UI_SET_WIPE_* settings, for ui_svc_setting_get / _set in the firmware (ui_svc_zeroize.c)
int32_t ui_svc_wipe_get(uint8_t id);
bool ui_svc_wipe_set(uint8_t id, int32_t value);
#define UI_WIPE_FAIL_KEYS	0x01u	// the zeroize.h bits, for the screen's text
#define UI_WIPE_FAIL_SETTINGS	0x02u
#define UI_WIPE_FAIL_CODEPLUG	0x04u
#define UI_WIPE_FAIL_NATIVE	0x08u
#define UI_WIPE_FAIL_PURGE	0x10u
#define UI_WIPE_FAIL_RADIO	0x20u

// --- The key PIN (CONFIG_KEY_PIN; ui_svc_keypin.c over core/keypin, docs/spec/key-pin.md). Weak stubs: not in this
// build (no PIN, never asked) ---
bool ui_svc_keypin_is_set(void);
// The settings were lost while keys were still stored (key-pin.md 5.1): ui_svc_keypin_is_set says true, no PIN
// opens the key screens, and the PIN screen offers the keys-only wipe (OK held), which ends it. The wipe claims a
// settings area that takes no write first; it restarts the radio when done, as ui_svc_clear_keys_start
bool ui_svc_keypin_lost(void);
bool ui_svc_keypin_lost_wipe(void);
// Store a new PIN (4 to 8 digits, '0'..'9') as a salted hash, the wrong count 0; false when not stored
bool ui_svc_keypin_set(const char *pin, uint8_t len);
void ui_svc_keypin_clear(void);
// A PIN typed: UI_KP_RIGHT; UI_KP_WRONG, counted; UI_KP_WAIT, not tried (the back-off's wait isn't over);
// UI_KP_UNSAVED, not tried and not counted (a try is stored before it is compared, key-pin.md 4, and the save
// failed). *wait_ms: the wait before the next try may be made, 0 none
// UI_KP_WIPE: wrong, and the last of "wipe after N wrong PINs" (UI_SET_KP_WIPE, key-pin.md 4.1): the caller starts
// the keys-only wipe (ui_svc_clear_keys_start)
enum { UI_KP_RIGHT, UI_KP_WRONG, UI_KP_WAIT, UI_KP_UNSAVED, UI_KP_WIPE };
// UI_SET_KP_WIPE for ui_svc_setting_get / _set in the firmware (ui_svc_keypin.c): 0 off, 5 or 10 wrong PINs
int32_t ui_svc_keypin_wipe_get(void);
bool ui_svc_keypin_wipe_set(int32_t n);
// UI_SET_LONE for ui_svc_setting_get / _set in the firmware (ui_svc_lone.c): minutes, 0 off
int32_t ui_svc_lone_get(void);
bool ui_svc_lone_set(int32_t min);
// UI_SET_SURVIVAL for ui_svc_setting_get / _set in the firmware (ui_svc_opts.c): 0 off, 1 on, 2 auto
int32_t ui_svc_surv_get(void);
bool ui_svc_surv_set(int32_t v);
// Survival mode on the UI task (ui_menus_survival.c, docs/spec/survival-mode.md): on now; the backlight's percent
// pct after idle_ms without use, as survival mode allows it (ui.c); every UI pass (app_tick), UI_SURV_DRAW: the
// status strip changed
bool ui_surv_active(void);
uint8_t ui_surv_backlight(uint8_t pct, uint32_t idle_ms);
#define UI_SURV_DRAW	0x01u
uint8_t ui_surv_tick(void);
// The net needs this radio's own position (otar.md 53): its net control tracks it, or it keeps an area. Survival
// mode leaves the GPS on then
bool ui_svc_net_needs_gps(void);
uint8_t ui_svc_keypin_try(const char *pin, uint8_t len, uint32_t *wait_ms);
uint32_t ui_svc_keypin_wait_ms(void);	// the back-off's wait left now, 0 none
uint8_t ui_svc_keypin_wrong(void);	// consecutive wrong PINs (kept over a restart)

// ui_svc_zone_offer_import: the key PIN's guard counts as it is at that call (zone-share.md 5.6): unlocked there,
// the import is whole though Home locks again
// Whether the import would leave channels out or keep channels back because the key PIN is locked (the offer has
// channels of a kind, or the zone it updates has tagged ones): Import asks for the PIN first. False when no PIN is
// set, unlocked, or nothing of the offer needs it
bool ui_svc_zone_offer_needs_pin(uint32_t serial);
// UI_EV_ZONE_IMPORTED's id: an update of an earlier import; the channels the locked key PIN left out or kept
#define UI_ZONE_IMPORT_UPDATED		0x01u
#define UI_ZONE_IMPORT_PIN_SHIFT	8

// ui_setting_t's fork members, before UI_SET_COUNT (ui_svc.h):
// The emergency wipe (Settings > Privacy, CONFIG_ZEROIZE; docs/spec/zeroize.md 3.1, settings_t.zz_*): a wipe code
// is set (1; 0 clears it; ui_svc_wipe_code_set sets one), keys only (1) or keys and codeplug (0), the confirmation
// press (1 on), the wrong codes typed while locked before a wipe (0 off, else 3, 5 or 10)
// UI_SET_SILENCE: radio silence (radio_settings_t.silence, docs/spec/radio-silence.md): 0 off, 1 on
// UI_SET_KP_WIPE: the key PIN: wipe the keys after this many wrong PINs in a row (key-pin.md 4.1): 0 off, 5, 10
// UI_SET_TX_EXT: TX past bands (Settings > Advanced, settings_t.tx_ext, docs/spec/tx-ext.md): 0 off, 1 on
// UI_SET_LONE: lone worker (Settings > Talk, CONFIG_LONE_WORKER, docs/spec/lone-worker.md): minutes without a key, 0 off
// UI_SET_SURVIVAL: survival mode (Settings > Power, CONFIG_SURVIVAL, docs/spec/survival-mode.md): 0 off, 1 on, 2 auto
// UI_SET_SCAN_DWELL, UI_SET_SCAN_DELAY: the scan's speed (radio_keys_fork.h): ms on a quiet channel, ms after a signal ends
#define UI_SET_FORK \
	UI_SET_WIPE_CODE, UI_SET_WIPE_SCOPE, UI_SET_WIPE_CONFIRM, UI_SET_WIPE_TRIES, UI_SET_SILENCE, UI_SET_KP_WIPE, \
	UI_SET_TX_EXT, UI_SET_LONE, UI_SET_SURVIVAL, \
	UI_SET_SCAN_DWELL, UI_SET_SCAN_DELAY,

// ui_event_kind_t's fork members, after UI_EV_APRS_MESSAGE (ui_svc.h):
// UI_EV_NET_MOVED: the net control moved the net (otar.md 7.13): name = the channel's name there; ok: go to
//	channel index (an AES channel on the net's keys), else this radio has none and stays
// UI_EV_NET_CHAN_MADE: a member joined with nowhere to keep the net's key: ok = an AES channel for it saved at index
//	(go there), else none could be; id 1: go there again, not said again
// UI_EV_NET_HOP: key check-in (otar.md 44): go to the net's channel, index (name), and answer ui_svc_net_hop_went
// UI_EV_NET_HOP_BACK: ... done: back to zone (id bits 0-15), position index, the VFO (id bit 16), the scan (id bits
//	24-31, scan_kind_t) it was on; ok: the net control answered
// UI_EV_NET_HOP_FAIL: ... the changeover passed without the key: name = the net channel's name
// UI_EV_NET_EXPIRED: key expiry (otar.md 46): out of touch with the net past its limit (index: hours), the net's keys
//	erased
// UI_EV_NET_ZONE: the net control's zone imported (otar.md 47.5): ok with name (the zone here), index (channels), id 1
//	for an update; else id the import's status (zone_import_status_t)
// UI_EV_NET_ZONE_SENT: a net control's zone run ended (47.4): name the zone, index the members that have it, id the
//	members sent to, ms those owed it
// UI_EV_NET_EMERG: secure emergency (otar.md 54): on a net control index 0 a member's emergency, 1 its silent alarm
//	(the duress PIN), 2 its cancel; name the member; ok: ms - 1 meters away at bearing text[0..1] (big-endian degrees)
//	from here. On the member index 3:
//	its net control has the emergency
// UI_EV_NET_KEYPAIR: key pair rotation (otar.md 56) the user asked for: index 1 the new key pair in use, 2 no answer
// UI_EV_NET_FENCE: the area (otar.md 53.1): index 1 outside it, 2 back inside. On a net control name is the member;
//	on the member name is empty and ok says its net keys were erased
// UI_EV_NET_INTRUDER: intruder alert (otar.md 49), on a net control: a call to the net's talkgroup on its channel from
//	id, not on the roster, revoked or in the clear (index, UI_NET_IW_*); name = its name or DMR ID
// UI_EV_NET_TP: two-person rule (otar.md 51), the asker: index UI_TP_* (AGREED: ok); id, name the other net control
// UI_EV_NET_TP_ASK: ... a net control (id) asks this one to agree to action index (OTAR_TP_*) on name (or the net)
#define UI_EV_FORK \
	UI_EV_NET_MOVED, UI_EV_NET_CHAN_MADE, UI_EV_NET_HOP, UI_EV_NET_HOP_BACK, UI_EV_NET_HOP_FAIL, \
	UI_EV_NET_EXPIRED, UI_EV_NET_ZONE, UI_EV_NET_ZONE_SENT, UI_EV_NET_INTRUDER, UI_EV_NET_TP, UI_EV_NET_TP_ASK, UI_EV_NET_FENCE, UI_EV_NET_EMERG, UI_EV_NET_KEYPAIR,

#endif
