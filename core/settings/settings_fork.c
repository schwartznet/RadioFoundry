// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's record in the settings ring (docs/spec/settings-fork.md). Part of settings.c, which #includes this file
// before settings_init, so it shares that file's statics; compiled on its own (the build compiles every .c here) it is
// empty.
//
// settings_t's fork fields (settings_fork_fields.h) are not stored as part of upstream's pages: upstream's part, the
// bytes before them, goes out as pages 0 .. SETTINGS_UP_PAGES - 1 exactly as upstream stores it, and the fork's part
// as pages SETTINGS_FORK_PAGE0 + j. Each fork page's payload starts with the sequence number its set's page 0 has,
// so it is read only with that page 0, whatever upstream's page count was or becomes. A save writes the fork's pages
// first, then upstream's last first, page 0 last: page 0's commit still puts the whole set in force at once.
//
// A tagged set saved before the fork's record (no fork pages) kept the fork's fields inside settings_t's pages, at
// bytes SETTINGS_FORK_OLD_AT .. + SETTINGS_FORK_OLD_BYTES of the struct as it was then (pages 1 and 2). It is read
// from there once and saved again in this form at the next poll (the migration)
#ifdef SETTINGS_PART

_Static_assert(SETTINGS_UP_PAGES <= SETTINGS_FORK_PAGE0, "upstream's settings reached the fork's pages");
_Static_assert(SETTINGS_FORK_PAGE0 + SETTINGS_FORK_PAGES <= SETTINGS_PAGES_MAX, "the fork's fields outgrew their pages");
_Static_assert(SETTINGS_FORK_BYTES >= SETTINGS_FORK_OLD_BYTES, "the fork's fields are appended only");
_Static_assert(SETTINGS_UP_BYTES % 4u == 0, "the fork's fields start on a word");
_Static_assert(SETTINGS_FORK_BYTES == 232, "the fork's fields changed size: update docs/spec/settings-fork.md 4 and this");

static bool put_record(uint16_t page, const uint8_t *payload, uint16_t n);

static uint8_t fork_migrated;			// settings_fork_migrated

uint8_t settings_fork_migrated(void)
{
	return fork_migrated;
}

// Fork page j: its length of the fork's fields
static uint16_t fork_len(unsigned j)
{
	size_t off = j * SETTINGS_FORK_CHUNK;
	size_t n = SETTINGS_FORK_BYTES - off;
	return (uint16_t)(n < SETTINGS_FORK_CHUNK ? n : SETTINGS_FORK_CHUNK);
}

// save(): the fork's pages, before upstream's. Every record that follows takes the next sequence number and the save
// stops at the first that fails, so the page 0 that puts this set in force can only have seq0. The payload is built in
// the slot buffer (storage lock held): put_record copies it into its record before it reads any slot
static bool fork_save(const settings_t *s)
{
	uint32_t seq0 = next_seq + SETTINGS_FORK_PAGES + SETTINGS_UP_PAGES - 1u;
	bool ok = true;

	for (unsigned j = SETTINGS_FORK_PAGES; ok && j-- > 0;) {
		put32(slot_buf, seq0);
		memcpy(&slot_buf[4], (const uint8_t *)s + SETTINGS_UP_BYTES + j * SETTINGS_FORK_CHUNK, fork_len(j));
		ok = put_record((uint16_t)(SETTINGS_FORK_PAGE0 + j), slot_buf, (uint16_t)(4u + fork_len(j)));
	}
	memset(slot_buf, 0, sizeof slot_buf);	// (the fork's fields hold key material: the OTAR key pair)
	return ok;
}

// The record of page `page` older than seq0, of the set's owner (own0: tagged, else untagged): FIND_FORK the one whose
// payload names seq0; FIND_SEQ the one with sequence number want; FIND_NEWEST the newest (an untagged set's page, as
// settings_init reads them). Under the storage lock; r (the slot buffer) holds it after a find, *sec its sector
enum { FIND_FORK, FIND_SEQ, FIND_NEWEST };
static bool fork_find(uint16_t page, uint32_t seq0, bool own0, uint8_t how, uint32_t want, uint16_t *sec_out,
		      uint8_t *r)
{
	bool found = false;
	uint32_t best = 0;
	uint16_t bsec = 0, bsl = 0;

	for (uint16_t sec = 0; sec < sectors; sec++) {
		for (uint16_t sl = 0; sl < SLOTS; sl++) {
			if (read_slot(sec, sl, r) != SLOT_VALID || rec_page(r) != page || rec_layout(r) != SETTINGS_LAYOUT ||
			    rec_owner(r) != (own0 ? SETTINGS_OWNER : 0u)) {
				continue;
			}
			uint32_t q = get32(&r[4]);
			uint16_t n = (uint16_t)(r[10] | (r[11] << 8));
			if ((int32_t)(seq0 - q) <= 0 || (how == FIND_FORK && (n < 4u || get32(&r[HDR]) != seq0)) ||
			    (how == FIND_SEQ && q != want)) {
				continue;
			}
			if (!found || (int32_t)(q - best) > 0) {
				found = true;
				best = q;
				bsec = sec;
				bsl = sl;
			}
		}
	}
	*sec_out = bsec;
	return found && read_slot(bsec, bsl, r) == SLOT_VALID;
}

// The old layout's bytes of page k (offsets from .. from + len in the page) into the fork's fields at dst: true when
// the page held them all
static bool fork_old_page(unsigned k, uint32_t seq0, bool own0, size_t from, size_t len, size_t dst)
{
	uint8_t *r = slot_buf;
	uint16_t sec;

	// Tagged: the page this page 0's save wrote (every tagged save writes every page); untagged: the newest older one
	if (!fork_find((uint16_t)k, seq0, own0, own0 ? FIND_SEQ : FIND_NEWEST, seq0 - k, &sec, r)) {
		return false;
	}
	uint16_t n = (uint16_t)(r[10] | (r[11] << 8));
	if (n <= from) {
		return false;	// a page of a set that never had the fork's fields
	}
	size_t take = n - from < len ? n - from : len;
	memcpy((uint8_t *)&live + SETTINGS_UP_BYTES + dst, &r[HDR + from], take);
	valid_mask |= 1u << sec;	// part of the set in force until it is saved again
	return take == len;
}

// settings_init, after upstream's pages of the set in force (page 0's sequence number seq0, its owner tag, whether it
// was whole) and their load status: the fork's fields, and the status with them. UPGRADED when the fork's fields
// aren't whole; a set of the older layout read whole is LOADED (upstream's rule sees its page 1 as too long)
static uint8_t fork_load(uint32_t seq0, bool own0, bool page0_whole, uint8_t load)
{
	uint8_t *r = slot_buf;
	bool whole = true, any = false;

	fork_migrated = 0;
	// An untagged set: the fork's own from before the tag, or upstream's. Its fork fields are read where the fork kept
	// them only while upstream's part is the 412 bytes it was then: a longer page 1 can't be upstream's. Once upstream's
	// fields grow, an untagged set gets the fork's defaults
	if (!own0 && SETTINGS_UP_BYTES != SETTINGS_FORK_OLD_AT) {
		return load;
	}
	for (unsigned j = 0; own0 && j < SETTINGS_FORK_PAGES; j++) {
		uint16_t sec;
		if (!fork_find((uint16_t)(SETTINGS_FORK_PAGE0 + j), seq0, true, FIND_FORK, 0, &sec, r)) {
			whole = false;
			continue;
		}
		uint16_t n = (uint16_t)(r[10] | (r[11] << 8));
		uint16_t take = (uint16_t)(n - 4u < fork_len(j) ? n - 4u : fork_len(j));
		memcpy((uint8_t *)&live + SETTINGS_UP_BYTES + j * SETTINGS_FORK_CHUNK, &r[HDR + 4u], take);
		whole = whole && take == fork_len(j);
		any = true;
		valid_mask |= 1u << sec;	// part of the set in force: saves must not erase it
	}
	if (any) {
		return whole ? load : SETTINGS_UPGRADED;
	}
	// No fork record: a set from before it. Its fork fields where that firmware kept them, settings_t bytes 412..635:
	// page 1 from its byte 176 (60 bytes), then page 2 from its start (164). Saved in this form at the next poll (an
	// untagged set is anyway: retag)
	const size_t at1 = SETTINGS_FORK_OLD_AT - SETTINGS_PAGE_BYTES;
	const size_t len1 = SETTINGS_PAGE_BYTES - at1;
	bool p1 = fork_old_page(1, seq0, own0, at1, len1, 0);
	bool p2 = p1 && fork_old_page(2, seq0, own0, 0, SETTINGS_FORK_OLD_BYTES - len1, len1);
	fork_migrated = p1 ? (p2 ? 2u : 1u) : 3u;
	if (!own0 && !p1) {
		return load;	// an untagged set without them (upstream's): as upstream reads it, the fork's defaults
	}
	retag = true;		// saved again in this form at the next poll
	return page0_whole && p2 ? SETTINGS_LOADED : SETTINGS_UPGRADED;
}

#endif
