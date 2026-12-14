// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's part of the settings store (docs/spec/settings-fork.md): its fields' bits, and where its record goes.
// Included by settings.h after settings_t
#ifndef RFOUNDRY_SETTINGS_FORK_H
#define RFOUNDRY_SETTINGS_FORK_H

#include <stddef.h>

// The fork's fields start here (settings_fork_fields.h): settings_t's bytes before them are upstream's, stored as its
// pages 0.. as upstream stores them; the rest is the fork's record
#define SETTINGS_FORK_FIRST	zz_flags
#define SETTINGS_UP_BYTES	offsetof(settings_t, SETTINGS_FORK_FIRST)
#define SETTINGS_UP_PAGES	((SETTINGS_UP_BYTES + SETTINGS_PAGE_BYTES - 1u) / SETTINGS_PAGE_BYTES)
#define SETTINGS_FORK_BYTES	(sizeof(settings_t) - SETTINGS_UP_BYTES)
// The fork's record: pages SETTINGS_FORK_PAGE0 + j of a set, each payload its set's page 0 sequence number (u32) and
// then SETTINGS_FORK_CHUNK bytes of the fork's fields. Upstream's pages stay below it
#define SETTINGS_FORK_PAGE0	8u
#define SETTINGS_FORK_CHUNK	(SETTINGS_PAGE_BYTES - 4u)
#define SETTINGS_FORK_PAGES	((SETTINGS_FORK_BYTES + SETTINGS_FORK_CHUNK - 1u) / SETTINGS_FORK_CHUNK)
// The records one save writes: the fork's pages, then upstream's (settings_t in one piece took SETTINGS_PAGES)
#define SETTINGS_SAVE_RECS	(SETTINGS_FORK_PAGES + SETTINGS_UP_PAGES)
// Where the fork's fields were before their record (settings-fork.md 3): bytes 412..635 of one settings_t stored
// whole, as pages 0-2 of 236 bytes. Fixed: a set saved by such a firmware is read through them once (the migration)
#define SETTINGS_FORK_OLD_AT	412u
#define SETTINGS_FORK_OLD_BYTES	224u
// How settings_init found the fork's fields: 0 in their record (or an untagged set: the defaults); from the older
// layout, read through then and saved in the new one at the next poll: 2 whole, 1 the first page only, 3 none there
// (a set from a firmware without them: the defaults)
uint8_t settings_fork_migrated(void);

#define SETTINGS_ZZ_SET			0x01u	// zz_flags: a wipe code is set
#define SETTINGS_ZZ_KEYS_ONLY		0x02u	// ... a wipe erases the keys only (clear: keys and codeplug)
#define SETTINGS_ZZ_NO_CONFIRM		0x04u	// ... no confirmation press (clear: OK confirms)
#define SETTINGS_ZZ_TRIES_SHIFT		4	// ... bits 4-7: wrong codes while locked before a wipe, 0 = off
#define SETTINGS_WHY_WIPE		1u	// zz_why: the emergency wipe (its code, wrong codes, the wipe screen)
#define SETTINGS_WHY_PIN		2u	// ... wrong PINs (key-pin.md 4.1)
#define SETTINGS_WHY_NET		3u	// ... a net control's ZEROIZE or WIPE (otar.md 7.5)
#define SETTINGS_KP_SET			0x01u	// kp_flags: a key PIN is set
#define SETTINGS_KP_LOST		0x02u	// ... the settings were lost with keys still stored: locked until they are wiped
#define SETTINGS_KP_WRONG_SHIFT		4	// ... bits 4-7: consecutive wrong PINs (the back-off, key-pin.md 4)
#define SETTINGS_RS_SILENCE		0x40u	// radio silence (docs/spec/radio-silence.md; 0 = off, as before)
#define SETTINGS_OSIL_OFF	0x01u	// settings_t.otar_sil: the user turned Net > Remote silence off (otar.md 7.11)
#define SETTINGS_OSIL_STUN	0x04u	// ... a net control stunned this radio (otar.md 52): no transmission, no sound, a dark
				// screen, the keys dead, until it revives it; kept over a restart
#define SETTINGS_OSIL_BY_NC	0x02u	// ... radio silence is on because a net control turned it on: its SILENCE off
#define SETTINGS_OSIL_KILLED	0x08u	// ... a net control killed this radio (otar.md 65.3): wiped, then dark and deaf with
				// the keys dead for good. Kept through the kill's own wipe; only a codeplug written from a PC
				// (codeplug_written) clears it
// settings_t.otar_xp_bits (otar.md 46)
#define SETTINGS_XP_N		9u		// a net control's slots: its members with a limit, in DMR ID order
#define SETTINGS_XP_EXPIRED	0x80000000u	// a member: the net's keys erased for the silence, until the next contact
#define SETTINGS_XP_HELD(i)	(1u << (i))	// a net control: slot i's member held for approval
#define SETTINGS_XP_Q_SHIFT	9u		// ... bits 9 + 2i: quarters of slot i's limit gone silent when saved
#define SETTINGS_XP_CHK_SHIFT	27u		// ... bits 27-30: the slots' order check (0 with none)
#define SETTINGS_XP_CHK_MASK	0x78000000u
#define OTAR_SCHED_HOURS	0x80u	// settings_t.otar_sched: the count is hours, not days
					// may end it, never a silence the user turned on

#endif
