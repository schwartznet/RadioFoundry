<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# The fork's settings record

The fork's settings (the emergency wipe, OTAR keysets and net membership, the key PIN and the rest of
`core/settings/settings_fork_fields.h`) are part of `settings_t` in RAM, but stored as a record of their own in the
settings ring ([settings-store.md](settings-store.md) 2). Upstream's fields can then grow by appending without moving
them on the flash.

## 1. In RAM

`settings_t` ends with an anonymous struct holding the fork's fields, so code reads `s->otar` as before.
`SETTINGS_UP_BYTES` is the offset of the first fork field (412 today): the bytes before it are upstream's part,
`SETTINGS_FORK_BYTES` (232 today) the fork's. New fork fields are appended to `settings_fork_fields.h` only; new
upstream fields go above the anonymous struct.

## 2. On the flash

A save writes, each with the next sequence number:

| Order | Page field | Payload |
|---|---|---|
| 1 | 8 + j, the last fork page first | the set's page 0 sequence number (u32, little-endian), then up to 232 bytes of the fork's fields |
| 2 | upstream's last page down to 1 | upstream's part, 236 bytes a page, as upstream stores it |
| 3 | 0 | upstream's first 236 bytes: its commit puts the whole set in force |

A fork page is read only when its payload names the page 0 in force, so a save cut before page 0 leaves the older set
in force, fork fields included. Upstream's pages stay below page 8 (a build check), and the fork's fit in pages 8-15
(1,856 bytes).

## 3. The migration from the layout before the record

Builds before this record stored `settings_t` whole, the fork's fields at bytes 412..635: page 1 from its byte 176
(60 bytes), page 2 from its start (164 bytes). A tagged set (owner tag 0x52) with no fork page is read from there,
whole, and saved in the form of section 2 at the next poll. `settings_fork_migrated()` says what was found: 0 the
fork's record, 2 the old layout whole, 1 its page 1 only (the rest the defaults), 3 none of them (a set from a firmware
without the fork's fields: the defaults).

An untagged set (upstream's, or the fork's from before the owner tag) is read the same way while upstream's part is
412 bytes: a page 1 longer than 176 bytes can't be upstream's then. Once upstream's fields grow past 412 bytes an
untagged set gets the fork's defaults.

Going back to a build from before the record after the migration: that build reads upstream's pages of the new set
and finds no page 2, so the fork's fields come up as the defaults (out of the net, no key PIN, no wipe code). The keys
in the codeplug are kept.

## 4. The fields

Offsets are in `settings_t` (RAM). In the record, a field at offset o is in page 8 + (o - 412) / 232, at byte
4 + (o - 412) % 232 of its payload (after the sequence number). The fields are 232 bytes today, so all of them are in page 8 (it is full). "A record from before" is a set saved before the field
existed: the field reads its default. Every field below was appended in order; the rules of
[settings-store.md](settings-store.md) 3 hold for them too.

| Group | Fields |
|---|---|
| emergency wipe | Offsets 412-435, appended after `aes_mi_res` (a record from before reads no code and the defaults): `zz_flags` (bit 0 a wipe code is set, bit 1 keys only, bit 2 no confirmation press, bits 4-7 the wrong codes typed while locked before a wipe, 0 off), `zz_reserved[3]` (0), `zz_salt` and `zz_hash[16]`, the first 16 octets of SHA-256 over a label, the MCU's UID, the salt and the code: never the code ([zeroize.md](zeroize.md) 2, 5). Here and not in the codeplug, which is shared with other radios. Cleared by a factory reset |
| OTAR keysets | Offsets 436-459, appended after the emergency wipe (a record from before reads OTAR off): `otar` (`otar_keys_t`, `core/otar/otar_keys.h`): the next keyset's changeover in UTC minutes since 2026-01-01 (u32, 0 = by hand), the active and next keyset numbers (u16 each), the managed system + 1 (0 = off), flags (next held, previous held, change over by own clock), the CKR masks of the active and next (one octet) and previous (one octet) keysets, and the key IDs of the active, next and previous keysets, 4 each. Key IDs only: the keys stay traffic key records ([otar.md](otar.md) 8). Cleared by a factory reset |
| OTAR net | Offset 460 `otar_rtc`: 1 once RadioFoundry set the board's real-time clock to UTC, so its time is trusted after a restart ([otar.md](otar.md) 20; 0 in a record from before, and a clock another firmware set is never read). Offset 461 `otar_wipe`: 1 when a net control may wipe this radio's keys over the air (Net > Remote wipe, [otar.md](otar.md) 7.5, 21): the default, and set again whenever the radio joins or starts a net; 0 when the user turned it off (a record from before reads 0 until the next join). Offset 462 `otar_sched`: a net control's rekey schedule in days (0 by hand), offsets 463-465 `otar_sched_at`: when the next scheduled rekey is due, UTC minutes since 2026-01-01, big-endian ([otar.md](otar.md) 22; 0 none, also in a record from before). Offset 466 `otar_loc_off`: 0 when a net control may ask where this radio is (Net > Share location, [otar.md](otar.md) 7.7): the default, also in a record from before (so a radio already in a net shares after the update, as the user's rule wants), and set again whenever the radio joins or starts a net; 1 when the user turned it off. Offsets 467-468 `otar_cut`: a net control's last withdrawn next keyset (Net > Cancel the change, [otar.md](otar.md) 7.9), big-endian, 0 none (also in a record from before), and offset 469 `otar_cut_kid` its key ID: a member still holding it is told at its HELLO, and the next rekey numbers its keyset above it; cleared when the radio joins, starts or leaves a net. Offsets 470-471 `otar_erase`: a withdrawn next keyset's key still to erase from the codeplug ([otar.md](otar.md) 7.9), or a key the keysets forgot before its erase ran (38): offset 470 is not 0 while it is pending (the key's system + 2; 1 from a build before 2026-11-29: the managed system's), 471 its key ID; set by the radio when it drops the keyset, cleared once the key is erased, and erased again after a restart (0: none, also in a record from before). Offset 472: `otar_net` (`otar_net_t`): the net ID (u16), this radio's rank (0 member, 1-4 net control), flags (bit 0 in a net, bit 1 removed from it by a net control) and its X25519 private key (32 octets, all zeros: none yet) ([otar.md](otar.md) 18). A record from before reads no net and no key. Cleared by a factory reset; the emergency wipe of the keys clears it too |
| OTAR message numbers | Offsets 508-515: `otar_msgnum`, this radio's last OTAR message number, and `otar_seen`, the last taken from net control 1 ([otar.md](otar.md) 19). A record from before reads 0 |
| OTAR message numbers of net controls 2-4 | Offsets 516-527: `otar_seen_nc[3]`, the last message number taken from net control 2, 3 and 4, so each net control's numbers are checked on their own ([otar.md](otar.md) 20). A record from before reads 0 |
| OTAR message number owners | Offsets 528-543: `otar_seen_id[4]`, the DMR ID each of the four counters above belongs to (0 free): a counter is a sender's, not a rank's ([otar.md](otar.md) 7.6). A record from before reads 0, and the counters start again |
| Randomness seed | Offsets 544-575: `entropy_seed`, a one-way hash of the randomness pool saved when a noise digest is stirred in, stirred back at the next start and credited nothing ([key-fill.md](key-fill.md) 6.1). Wiped with the keys. A record from before reads 0 |
| OTAR net channel | Offsets 576-603: `otar_chan`, the OTAR net's channel ([otar.md](otar.md) 7.8): receive and transmit frequencies (4 + 4), color code and timeslot (1), 3 reserved, the name (16). Set when the radio starts or joins a net and by its net control's NETCHAN, cleared by Leave. A record from before reads none |
| OTAR remote silence | Offset 604 `otar_sil` ([otar.md](otar.md) 7.11): bit 0 the user turned Net > Remote silence off (0: a net control may turn radio silence on and off, the default, also in a record from before; cleared again whenever the radio joins or starts a net), bit 1 radio silence is on because a net control turned it on (its SILENCE off may end it; cleared once silence is off). Offsets 605-606 `otar_run` ([otar.md](otar.md) 9, 31; they were reserved, so a record from before reads none): 605 is 1 while this net control holds a next keyset it made itself and its rekey run is open, 606 that keyset's key ID; set when the radio takes the key as its next keyset, cleared at the changeover, by Cancel the change, by leaving, starting or joining a net and by a wipe. A net control that restarts with it set takes the run up again. Offset 607 `otar_wipe_pend` ([otar.md](otar.md) 7.5, 32; it was reserved, so a record from before reads none): the mark of a wipe owed ([zeroize.md](zeroize.md) 4.6), in every build with the wipe: a net control's ZEROIZE or WIPE taken and not yet done, the Nth wrong key PIN's, any wipe under way. Bits 0-1: 1 the keys, 2 the whole radio, 3 the clean-up alone (the keys went, old copies may be left); bits 2-3 zero, anything else there is no mark; bits 4-7 the runs that ended with a flash step failed (was always 0: a mark of 1 or 2 from before reads the same). Saved before the answer goes out; a radio that starts with it set runs what it names, at up to 3 starts whose run fails; cleared by the wipe when every flash step went |
| key PIN | Offsets 608-631, appended after `otar_sil` (a record from before reads no PIN): `kp_flags` (bit 0 a key PIN is set, bit 1 the settings were lost with keys still stored ([key-pin.md](key-pin.md) 5.1; was reserved: an older record reads 0), bits 2-3 reserved (0), bits 4-7 the consecutive wrong PINs, saturating at 15, kept so a restart doesn't reset the back-off), `kp_wipe` (wipe the keys after this many wrong PINs, 0 off), `kp_reserved[2]` (0), `kp_salt` and `kp_hash[16]`, the first 16 octets of SHA-256 over a label, the MCU's UID, the salt, the PIN's length and the PIN: never the PIN ([key-pin.md](key-pin.md) 2, 5). Cleared by a factory reset and the emergency wipe of keys and codeplug; the keys-only wipe keeps it |
| OTAR member schedule | Offsets 632-635, appended after the key PIN (a record from before reads none): `otar_msched` and `otar_msched_at[3]`, a member's copy of its net's rekey schedule from the authority's NETCHAN ([otar.md](otar.md) 44), coded as `otar_sched` and `otar_sched_at`. The key check-in goes by it |
| TX past bands | Offset 636: `tx_ext`, 1 while Settings > Advanced > TX past bands is on ([tx-ext.md](tx-ext.md)). Offsets 637-639 were `tx_ext_reserved` (0 in every record before): key expiry's now. A record from before reads off. Cleared by a factory reset |
| OTAR key expiry | Offsets 637-643 ([otar.md](otar.md) 46): `otar_xp_bits` (637-640, big-endian u32; 637-639 were tx_ext's reserved bytes, 640 appended) and `otar_xp_touch` (641-643, appended). A record from before reads none. Bits: 31 (`SETTINGS_XP_EXPIRED`) a member's net keys erased for the silence, cleared by the next contact; a net control's, per member with a limit at its rank by DMR ID (0-8): bits 0-8 held (`SETTINGS_XP_HELD(r)`), bits 9-26 two each, the quarters of its limit gone silent when saved (rounded down), bits 27-30 a check of those members' IDs (0 with none). `otar_xp_touch`: the UTC minute since 2026-01-01 (big-endian) by a trusted clock of a member's last contact (saved once it moved 10 minutes) or of a net control's last save of the bits (on a change, and at most every 10 minutes after a member was heard); 0 none. Cleared when the radio joins, starts or leaves a net. The fork's record stays one page (232 bytes) |

## 5. Testing

`tests/host/settingsTest_fork_record.h`: a save's records, the old layout migrated whole and once, a radio that never
had the fork's fields, an old set missing its page 2, a fork record whose save was cut, and a power cut at every
point of the migration's save (every field comes back, from the old layout or the new, never a mix).
