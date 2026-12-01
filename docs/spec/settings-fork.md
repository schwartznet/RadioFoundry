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
`SETTINGS_FORK_BYTES` (224 today) the fork's. New fork fields are appended to `settings_fork_fields.h` only; new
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

## 4. Testing

`tests/host/settingsTest_fork_record.h`: a save's records, the old layout migrated whole and once, a radio that never
had the fork's fields, an old set missing its page 2, a fork record whose save was cut, and a power cut at every
point of the migration's save (every field comes back, from the old layout or the new, never a mix).
