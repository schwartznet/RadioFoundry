// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's fields of settings_t: included once, inside the anonymous struct at its end (settings.h). In RAM they are
// settings_t's like any other; on the flash they are a record of their own (settings_fork.c), so upstream's fields
// grow without moving them. Appended only, as the rest. Not a header of its own

// The emergency wipe (docs/spec/zeroize.md 5), appended: an older record reads no code and the defaults.
// zz_flags: SETTINGS_ZZ_*, bits 4-7 the wrong codes typed while locked before a wipe (0 off). The code itself is
// never stored: zz_hash is the first 16 octets of SHA-256("RFZZ1" | UID | zz_salt | code)
uint8_t zz_flags;
uint8_t zz_why;			// why the keys were wiped, said once at the next start (zeroize.md 4.7): SETTINGS_WHY_*;
				// 0 nothing to say (was zz_reserved[0]: an older record reads 0)
uint8_t zz_reserved[2];		// 0
uint32_t zz_salt;
uint8_t zz_hash[16];
// OTAR keysets (docs/spec/otar.md 8), appended: an older record reads OTAR off. The radio's own progress through
// a net's keysets (which key IDs are active, next, previous), not the keys, which stay in the codeplug
otar_keys_t otar;
uint8_t otar_rtc;		// 1: the board's real-time clock holds RadioFoundry's UTC (otar.md 7.4); 0 not trusted
uint8_t otar_wipe;		// 1: a net control may wipe this radio's keys (ZEROIZE, otar.md 7.5; the default, and set again at each join or start); 0 off
uint8_t otar_sched;		// a net control's rekey schedule (otar.md 9): every this many days, 0 by hand;
				// with OTAR_SCHED_HOURS, every this many hours
uint8_t otar_sched_at[3];	// ... the next one due, UTC minutes since 2026-01-01 (big-endian, 24 bits); 0 none
uint8_t otar_loc_off;		// 0: a net control may ask where this radio is (LOCATE, otar.md 7.7; the default, a record from before too, and set again at each join or start); 1: the user turned Share location off
uint8_t otar_cut[2];		// a net control: the last next keyset it withdrew (otar.md 7.9; big-endian), 0 none: a member
				// still holding it is told at its HELLO, and the next rekey takes a number above it
uint8_t otar_cut_kid;		// ... its key ID
uint8_t otar_erase[2];		// a key still to erase from the codeplug (withdrawn, otar.md 7.9; or forgotten by the keysets
				// before its erase ran, 38): [0] its system + 2 (1: the managed system's, a mark from before),
				// [1] its key ID; 0 none (also in a record from before). Erased again after a restart
				// (radio_aes_start, erase_mark)
// OTAR net membership (otar.md 5, 6), appended: an older record reads no key pair and no net
otar_net_t otar_net;
// OTAR message numbers (otar.md 7), appended: this radio's last sent, and the last taken from net control 1
uint32_t otar_msgnum;
uint32_t otar_seen;
// ... and from net controls 2-4, appended: an older record reads 0
uint32_t otar_seen_nc[3];
// The DMR IDs the four counters above belong to (otar.md 7.6), appended: a counter is a sender's, not a rank's, so
// a change of ranks can't open a replay window. 0: free. An older record reads 0 (the counters start again)
uint32_t otar_seen_id[4];
// The randomness pool's seed (key-fill.md 6.1), appended: a one-way hash of the pool, saved when a noise digest is
// stirred in and stirred back (credited nothing) at the next start. Wiped with the keys. An older record reads 0
uint8_t entropy_seed[32];
// The OTAR net's channel (otar.md 7.8), appended: the one its net control set, else the one this radio started or
// joined the net on. An older record reads none
otar_chan_t otar_chan;
// OTAR remote silence (otar.md 7.11), appended: SETTINGS_OSIL_* bits. An older record reads 0: a net control may
// turn radio silence on, as the user's rule for remote controls wants
uint8_t otar_sil;
// A net control's open rekey run (otar.md 9; was otar_sil_reserved[0..1]: an older record reads none): [0] 1 while
// the next keyset is one this radio made and is still sending, [1] its key ID. A restart takes the run up again
uint8_t otar_run[2];
// A net control's ZEROIZE or WIPE taken and not yet done (otar.md 7.5; was otar_sil_reserved[0]: an older record
// reads none): 0 none, 1 the keys, 2 the whole radio. Saved before the answer goes out; a radio that starts with
// it set wipes then. Cleared by the wipe itself. The mark of every wipe owed since (zeroize.md 4.6): bits 0-1 also
// 3, the clean-up alone; bits 4-7 the runs that ended with a flash step failed (bits 2-3 zero, else no mark)
uint8_t otar_wipe_pend;
// The key PIN (docs/spec/key-pin.md 5), appended: an older record reads no PIN. kp_flags: bit 0 a PIN is set
// (SETTINGS_KP_SET), bits 4-7 the consecutive wrong tries (saturating at 15; kept so a restart doesn't reset the
// back-off). The PIN itself is never stored: kp_hash is the first 16 octets of
// SHA-256("RFKP1" | UID | kp_salt | length | PIN). Cleared by a factory reset and a full wipe, kept by a keys-only one.
// Bit 1 (SETTINGS_KP_LOST; was reserved: an older record reads 0): the settings, and a PIN with them, were lost
// while the codeplug still held keys (key-pin.md 5.1); cleared by a wipe of the keys
uint8_t kp_flags;
uint8_t kp_wipe;		// wipe the keys after this many wrong PINs in a row (key-pin.md 4.1): 0 off, 5 or 10. Was
				// kp_reserved[0]: an older record reads off
uint8_t kp_reserved[2];		// 0
uint32_t kp_salt;
uint8_t kp_hash[16];
// A member's copy of its net's rekey schedule (otar.md 44), appended: the authority's, from its NETCHAN, coded as
// otar_sched and otar_sched_at are. An older record reads none: no key check-in until the next NETCHAN
uint8_t otar_msched;
uint8_t otar_msched_at[3];
// TX past bands (docs/spec/tx-ext.md), appended: 1 while Settings > Advanced > TX past bands is on. An older record
// reads off. Cleared by a factory reset
uint8_t tx_ext;
uint8_t tx_ext_reserved[3];	// 0
// Key expiry (otar.md 45), appended: an older record reads none. A member: otar_xp_touch, the UTC minute (since
// 2026-01-01, big-endian) it was last in touch with its net by a trusted clock, 0 none; otar_xp_mflags bit 0
// (SETTINGS_XP_EXPIRED): its net's keys were erased for the silence, cleared by the next contact. A net control:
// otar_xp_nc, the members with a limit it tracks, each its DMR ID (3, big-endian, 0 a free entry), when it last heard
// it (3, as otar_xp_touch) and flags (bit 0 SETTINGS_XP_HELD: held for approval)
#define SETTINGS_XP_N	9u	// otar_xp_nc's entries: the members with a limit a net control tracks
uint8_t otar_xp_touch[3];
uint8_t otar_xp_mflags;
uint8_t otar_xp_nc[SETTINGS_XP_N][7];
uint8_t otar_xp_reserved;	// 0: settings_t ends on a word without padding
