// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The settings store (settings.h, docs/spec/settings-store.md 2). The settings area is a ring of sectors, each split
// into SLOT_SIZE slots:
//   0   u32 magic "OSET"     4  u32 sequence number     8  u16 layout     10  u16 payload length n
//   12  n bytes payload      12+n  u32 CRC-32 of bytes 0 .. 11+n
//   SLOT_SIZE-4  u32 commit word: programmed to 0 last; an erased (0xFFFFFFFF) commit word means "not finished"
// The layout field holds the page in bits 12-15: settings_t is stored as SETTINGS_PAGES records of up to
// SETTINGS_PAGE_BYTES. A save writes every page, the last pages first and page 0 last, each with the next sequence
// number. The set in force is the newest valid page 0 record and, for each other page, the newest valid record of that
// page older than it (the one its save wrote just before). A save goes to the next free slot after the newest record;
// when its sector is full, the next sector of the ring is erased and used (it only holds older records).
// Bits 4-11 of the layout field say whose record it is (SETTINGS_OWNER, settings-store.md 2.2): every record written
// here has the tag, and one without it is another firmware's, or RadioFoundry's from before the tag. Those are read
// only while the ring holds no tagged record, and never mixed with tagged ones.
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "settings/settings.h"
#include "storage/storage.h"

#define SLOT_SIZE	STORAGE_SLOT_SIZE	// the record format is storage.h's (the foreign region guard knows it)
#define SLOTS		(STORAGE_SECTOR / SLOT_SIZE)
#define HDR		STORAGE_SLOT_HDR
#define COMMIT		STORAGE_SLOT_COMMIT
#define PAYLOAD_MAX	STORAGE_SLOT_PAYLOAD_MAX
#define MAGIC		STORAGE_SLOT_MAGIC
#define RETRIES		4		// slots tried when a write doesn't read back

_Static_assert(SETTINGS_PAGE_BYTES == PAYLOAD_MAX, "a page is a slot's payload");
_Static_assert(SETTINGS_PAGES <= SETTINGS_PAGES_MAX, "settings_t outgrew its pages");
_Static_assert(sizeof(settings_t) % 4 == 0, "settings_t has tail padding");
_Static_assert(offsetof(settings_t, dual_b) == SETTINGS_PAGE_BYTES, "page 1 starts at its first field");
_Static_assert(offsetof(settings_t, ref_trim_ppb) % 2 == 0, "ref_trim_ppb is aligned");
_Static_assert(SETTINGS_UP_BYTES == 412, "settings_t changed size: update docs/spec/settings-store.md 3 and this");

static settings_t live;			// under the quick lock
static settings_t saved;		// what the newest record holds (or the defaults)
static uint32_t before;			// live's sum at settings_begin (live_sum)
static bool have_flash;
static bool dirty;
static uint32_t changed_ms;
static settings_stats_t stats;
static bool inited;			// live holds the defaults or a loaded record
static uint16_t sectors;		// ring length
static bool retag;			// the set in force has no owner tag (loaded while the ring held none): saved again at the next poll
static bool at_start;			// the next record goes to slot 0 of stats.sector, which is erased (settings_scrub)
// The copy of live a save writes, under the storage lock: static, off the saver's stack (632 bytes on the UI task's,
// when a key PIN try is flushed, overran it on one board). Lock order: the storage lock, then the quick lock for the
// copy alone. That nests only this way round: the quick lock is never held across anything that takes the storage
// lock (storage.h; every settings_begin .. settings_end section in the core was read for it, they only touch RAM),
// and settings_scrub has always taken them in this order. Cold RAM (config.h): only task code doing a save or a
// scrub touches it, under the storage lock; no interrupt, no audio or modem path; no initial value. It is filled and
// used up within one save, and save() checks it didn't change meanwhile
static settings_t save_copy RFOUNDRY_COLD_RAM;
static uint8_t poll_fails;		// settings_poll's saves that failed in a row (5 at most), and when it tries again
static uint32_t poll_retry_ms;
#if CONFIG_RADIO_DETOUR
static bool held;			// settings_hold: nothing is saved until settings_release
#else
#define held	false
#endif

void settings_defaults(settings_t *s)
{
	memset(s, 0, sizeof(*s));
	s->squelch = SETTINGS_UNSET8;
	s->vfo_power = SETTINGS_UNSET8;
	s->vfo_ts = 1;
	s->vfo_cc = 1;
	s->brightness = 100;
	s->backlight_s = SETTINGS_UNSET8;
	s->beeps = 1;
	s->hotspot_allowed = 1;
	s->master_power = SETTINGS_UNSET8;
	s->rs_reply_s = SETTINGS_UNSET8;
	s->mic_gain = 5;
	s->ui_flags = SETTINGS_UI_HINTS | SETTINGS_UI_MESSAGE_TONE | SETTINGS_UI_ALIAS | SETTINGS_UI_PTT_LOCKED;
	s->low_batt_pct = 15;
	s->roam_beacon_s = 60;		// ROAM_BEACON_DEFAULT_S
	s->roam_beacon_len_s = 4;	// ROAM_BEACON_LEN_DEFAULT
	s->roam_survey = 1;		// ROAM_SURVEY_SYNC
	s->gps = 1;			// powered only on radios where a module was heard (board_t.gps)
	s->vfo2_power = SETTINGS_UNSET8;
	s->vfo2_cc = 1;
	s->vfo2_ts = 1;
	s->satellite_index = SETTINGS_UNSET8;
	s->power_levels = board.power_count;
	s->otar_wipe = 1;		// a net control may wipe this radio's keys (otar.md 7.5): on in a net, Off by choice
	s->otar_loc_off = 0;		// ... and ask where it is (otar.md 7.7): the same
}

// Power levels stored against another level count (an older record, or a board whose levels changed) may name a
// higher power now than the one chosen: back to the defaults, which the radio shows, instead of a guess
static void power_levels_check(settings_t *s)
{
	if (s->power_levels == board.power_count) {
		return;
	}
	s->vfo_power = SETTINGS_UNSET8;
	s->vfo2_power = SETTINGS_UNSET8;
	s->master_power = SETTINGS_UNSET8;
	s->aprs_power = 0u;	// the radio's current level
	s->power_levels = board.power_count;
}

// Page k of a settings_t: its offset and length
static uint16_t page_len(unsigned k)
{
	size_t off = k * SETTINGS_PAGE_BYTES;
	size_t n = SETTINGS_UP_BYTES - off;	// (the fork's fields are a record of their own: settings_fork.c)
	return (uint16_t)(n < SETTINGS_PAGE_BYTES ? n : SETTINGS_PAGE_BYTES);
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t slot_addr(uint16_t sector, uint16_t slot)
{
	return storage_map()->settings_addr + (uint32_t)sector * STORAGE_SECTOR + (uint32_t)slot * SLOT_SIZE;
}

typedef enum { SLOT_FREE, SLOT_VALID, SLOT_BAD } slot_state_t;

// Read a slot; for a valid one, its sequence number and payload (r holds the whole slot)
static slot_state_t read_slot(uint16_t sector, uint16_t slot, uint8_t *r)
{
	if (!board.flash->read(slot_addr(sector, slot), r, SLOT_SIZE)) {
		return SLOT_BAD;
	}
	switch (storage_slot_check(r)) {
	case STORAGE_SLOT_FREE:
		return SLOT_FREE;
	case STORAGE_SLOT_VALID:
		return SLOT_VALID;
	default:
		return SLOT_BAD;
	}
}

static bool have_newest;		// stats.sector / stats.slot point at the newest valid record (or a slot past it that failed)
// Sectors no save may erase, a bit each: those holding a page of the set in force (valid_mask), and those this save
// wrote a page to so far (save_mask)
static uint32_t valid_mask, save_mask;
#define SECTORS_MAX	32u
static uint32_t next_seq;		// the next record's sequence number: past every record in the ring
// The slot buffer, used only under the storage lock (kept off the small housekeeping and start-up task stacks). One is
// enough: next_slot's scan is over before put_record reads its record back, and settings_init calls neither. The
// record put_record builds has its own
static uint8_t slot_buf[SLOT_SIZE];

static uint16_t rec_page(const uint8_t *r) { return (uint16_t)((r[8] | (r[9] << 8)) >> SETTINGS_PAGE_SHIFT); }
static uint16_t rec_layout(const uint8_t *r) { return (uint16_t)((r[8] | (r[9] << 8)) & ((1u << SETTINGS_OWNER_SHIFT) - 1u)); }
// The owner tag: SETTINGS_OWNER in a record of ours, 0 in one from before the tag or from a firmware that never had it
static uint16_t rec_owner(const uint8_t *r) { return (uint16_t)(((r[8] | (r[9] << 8)) & 0x0FFFu) >> SETTINGS_OWNER_SHIFT); }
// The ownership mark (storage.c mark): layout 0, no payload, no tag. Nobody's settings
static bool rec_is_mark(const uint8_t *r) { return (r[8] | (r[9] << 8) | r[10] | (r[11] << 8)) == 0; }

#if CONFIG_OTAR
// A stale set (settings_stats_t.stale) is not trusted for its OTAR net: while the other firmware ran, the radio may
// have joined again under a new key pair, missed rekeys, or sent under message numbers this set knows nothing of.
// The net's state goes, as a keys-only wipe clears it from the settings (zeroize.c): the key pair and the net, the
// keysets, the net's channel, the net controls' IDs and counters, an open run. The radio is out of the net and
// joins again. Kept: this radio's own message number (it only ever goes up) and the keys in the codeplug. Saved at
// the first poll when it changed anything
static void stale_net_drop(void)
{
	// A key pair held (or a scrub already owed): its copies in the ring's older records are owed the scrub Leave
	// owes (otar.md 36, OTAR_NET_SCRUB), which the engine runs. A set with no key pair owes nothing and isn't changed
	uint8_t owed = live.otar_net.flags & OTAR_NET_SCRUB;
	for (unsigned i = 0; i < sizeof(live.otar_net.priv); i++) {
		if (live.otar_net.priv[i] != 0) {
			owed = OTAR_NET_SCRUB;
		}
	}
	memset(&live.otar_net, 0, sizeof(live.otar_net));
	live.otar_net.flags = owed;
	memset(&live.otar, 0, sizeof(live.otar));
	memset(&live.otar_chan, 0, sizeof(live.otar_chan));
	live.otar_seen = 0;
	memset(live.otar_seen_nc, 0, sizeof(live.otar_seen_nc));
	memset(live.otar_seen_id, 0, sizeof(live.otar_seen_id));
	memset(live.otar_cut, 0, sizeof(live.otar_cut));
	live.otar_cut_kid = 0;
	memset(live.otar_run, 0, sizeof(live.otar_run));
	dirty = memcmp(&live, &saved, sizeof(live)) != 0;
	changed_ms = 0;
}
#endif

#define SETTINGS_PART	// the fork's code below is in parts of this file
#include "settings_fork.c"

settings_load_t settings_init(void)
{
	const hal_flash_map_t *m = storage_map();
	uint8_t *r = slot_buf;

	memset(&stats, 0, sizeof(stats));
	settings_defaults(&live);
	inited = true;
	have_newest = false;
	valid_mask = 0;
	retag = false;
	at_start = false;
	poll_fails = 0;
	have_flash = storage_ready() && m != NULL && m->settings_size >= 2u * STORAGE_SECTOR;
	if (!have_flash) {
		saved = live;
		stats.load = storage_region() == STORAGE_REGION_FOREIGN ? SETTINGS_FOREIGN : SETTINGS_RAM;
		stats.lost = stats.load == SETTINGS_FOREIGN;	// not a blank area: ours damaged past reading looks the same
		return (settings_load_t)stats.load;
	}
	sectors = (uint16_t)(m->settings_size / STORAGE_SECTOR);
	if (sectors > SECTORS_MAX) {
		sectors = SECTORS_MAX;	// the masks' width; a larger area leaves the rest unused
	}
	// First pass: the newest record of any page (where the next save follows) and the newest page 0 (the set): the
	// newest with our owner tag when the ring holds one, else the newest without a tag. Once a tagged record exists
	// every save here was tagged, so an untagged record beside it is another firmware's (one that kept the record
	// format: its fields mean something else) however new it is, and it is never read
	bool have0 = false, own0 = false;
	bool held_any = false;		// the ring isn't blank: a record (but the ownership mark) or a torn slot
	bool have_u = false;		// a record that isn't ours (the mark aside), and the newest such
	uint32_t seq_u = 0;
	uint32_t seq0 = 0, seq_any = 0;
	uint16_t sec0 = 0, sl0 = 0;
	storage_lock();
	for (uint16_t sec = 0; sec < sectors; sec++) {
		for (uint16_t sl = 0; sl < SLOTS; sl++) {
			slot_state_t st = read_slot(sec, sl, r);
			if (st == SLOT_BAD) {
				stats.skipped++;
				held_any = true;
				continue;
			}
			if (st != SLOT_VALID) {
				continue;
			}
			held_any = held_any || !rec_is_mark(r);
			uint32_t q = get32(&r[4]);
			if (!have_newest || (int32_t)(q - seq_any) > 0) {
				have_newest = true;
				seq_any = q;
				stats.sector = sec;
				stats.slot = sl;
			}
			bool own = rec_owner(r) == SETTINGS_OWNER;
			if (!own && !rec_is_mark(r) && stats.untagged != UINT16_MAX) {
				stats.untagged++;
			}
			if (!own && !rec_is_mark(r) && (!have_u || (int32_t)(q - seq_u) > 0)) {
				have_u = true;
				seq_u = q;
			}
			if (rec_page(r) != 0 || (!own && (own0 || rec_owner(r) != 0))) {
				continue;	// not a page 0; or one without our tag beside a tagged one, or with someone else's tag
			}
			if (!have0 || (own && !own0) || (int32_t)(q - seq0) > 0) {
				have0 = true;
				own0 = own;
				seq0 = q;
				sec0 = sec;
				sl0 = sl;
			}
		}
	}
	stats.load = SETTINGS_DEFAULTS;
	stats.seq = seq0;
	next_seq = seq_any + 1u;
	if (have0) {
		valid_mask = 1u << sec0;
	}
	if (have0 && (own0 || SETTINGS_UNTAGGED_READ) && read_slot(sec0, sl0, r) == SLOT_VALID &&
	    rec_layout(r) == SETTINGS_LAYOUT) {
		uint16_t n = (uint16_t)(r[10] | (r[11] << 8));
		memcpy(&live, &r[HDR], n < page_len(0) ? n : page_len(0));
		bool whole = n == page_len(0);
		// Second pass: each other page, of the same owner as page 0. Untagged: the newest of it older than page 0 (an
		// older firmware's save wrote page 0 alone: the page from before it, else the defaults). Tagged: the one this
		// page 0's save wrote (its sequence number minus the page), never another save's: every tagged save writes
		// every page, so a page of an older set under a newer page 0 could only be what another firmware's erases
		// left of two sets
		for (unsigned k = 1; k < SETTINGS_UP_PAGES; k++) {
			bool found = false;
			uint32_t qk = 0;
			uint16_t sk = 0, lk = 0;
			for (uint16_t sec = 0; sec < sectors; sec++) {
				for (uint16_t sl = 0; sl < SLOTS; sl++) {
					if (read_slot(sec, sl, r) != SLOT_VALID || rec_page(r) != k ||
					    rec_layout(r) != SETTINGS_LAYOUT || rec_owner(r) != (own0 ? SETTINGS_OWNER : 0u)) {
						continue;
					}
					uint32_t q = get32(&r[4]);
					if (own0 && q != seq0 - k) {
						continue;
					}
					if ((int32_t)(seq0 - q) > 0 && (!found || (int32_t)(q - qk) > 0)) {
						found = true;
						qk = q;
						sk = sec;
						lk = sl;
					}
				}
			}
			if (found && read_slot(sk, lk, r) == SLOT_VALID) {
				uint16_t nk = (uint16_t)(r[10] | (r[11] << 8));
				memcpy((uint8_t *)&live + k * SETTINGS_PAGE_BYTES, &r[HDR], nk < page_len(k) ? nk : page_len(k));
				whole = whole && nk == page_len(k) && qk == seq0 - k;
				valid_mask |= 1u << sk;	// part of the set in force: saves must not erase it either
			} else {
				whole = false;
			}
		}
		stats.load = whole ? SETTINGS_LOADED : SETTINGS_UPGRADED;
		// Read without a tag (RadioFoundry's own from before the tag, as far as anything can tell): the next poll
		// saves the set with the tag, and from then on an untagged record is someone else's
		retag = !own0;
		stats.untagged_read = !own0;
		// Our set is older than records that aren't ours: another firmware (an older RadioFoundry too) ran and saved
		// after it, and this is the state from before that (settings-store.md 2.2 "Going back"). True until our
		// next save, which numbers past them
		stats.stale = own0 && have_u && (int32_t)(seq_u - seq0) > 0;
		stats.load = fork_load(seq0, own0, n == page_len(0), stats.load);	// the fork's fields (settings_fork.c)
	}
	// The defaults over a ring that held something: settings may have been lost, a key PIN with them (key-pin.md 5.1)
	stats.lost = stats.load == SETTINGS_DEFAULTS && held_any;
	uint8_t levels = live.power_levels;	// as loaded (settings_power_levels_loaded reads it from saved)
	power_levels_check(&live);	// the defaults hold the board's count: nothing to do
	storage_unlock();
	saved = live;
	// The board's count goes into the next save: until then each start would read the record as of the old count
	saved.power_levels = levels;
	dirty = levels != live.power_levels;
#if CONFIG_OTAR
	if (stats.stale) {
		stale_net_drop();
	}
#endif
	return (settings_load_t)stats.load;
}

uint8_t settings_power_levels_loaded(void)
{
	storage_quick_lock();
	uint8_t n = saved.power_levels;	// the stored record's until a save writes the board's
	storage_quick_unlock();
	return n;
}

void settings_power_levels_keep_loaded(void)
{
	storage_quick_lock();
	live.power_levels = saved.power_levels;	// saves keep the old count, so the next start migrates again
	dirty = memcmp(&live, &saved, sizeof(live)) != 0;
	storage_quick_unlock();
}

// Before settings_init: the defaults
static void ensure(void)
{
	if (!inited) {
		settings_defaults(&live);
		saved = live;
		inited = true;
	}
}

void settings_read(settings_t *out)
{
	storage_quick_lock();
	ensure();
	*out = live;
	storage_quick_unlock();
}

const settings_t *settings_peek(void)
{
	storage_quick_lock();
	ensure();
	return &live;
}

void settings_peek_end(void)
{
	storage_quick_unlock();
}

uint32_t settings_read_field(size_t offset, size_t size)
{
	uint32_t v = 0;
	if ((size != 1 && size != 2 && size != 4) || offset > sizeof(live) || size > sizeof(live) - offset) {
		return 0;
	}
	storage_quick_lock();
	ensure();
	const uint8_t *p = (const uint8_t *)&live + offset;
	if (size == 1) {
		v = *p;
	} else if (size == 2) {
		uint16_t h;
		memcpy(&h, p, sizeof h);
		v = h;
	} else {
		memcpy(&v, p, sizeof v);
	}
	storage_quick_unlock();
	return v;
}

bool settings_u32_is_saved(size_t offset, uint32_t value)
{
	if (offset > sizeof(live) - sizeof(value)) {
		return false;
	}
	storage_quick_lock();
	ensure();
	bool match = have_flash &&
		memcmp((const uint8_t *)&live + offset, &value, sizeof(value)) == 0 &&
		memcmp((const uint8_t *)&saved + offset, &value, sizeof(value)) == 0;
	storage_quick_unlock();
	return match;
}

// "Did this section change anything", for settings_end's timestamp: a sum of live in place of the copy of it that
// settings_begin kept until 2026-11-29 (a settings_t of main RAM, which is short on some radios). Taken and compared
// under the quick lock settings_begin holds until settings_end, so live is the caller's alone in between. Each step
// is one-to-one in its word, so a change inside one aligned word always changes the sum; one across several words can
// be missed (about 1 in 2^32). Only changed_ms depends on it: a missed change is saved when an earlier one's wait ends
// or at the next poll, never later than its own would. What is saved never depends on it (dirty is live against
// saved, in full), and settings_end_soon doesn't use it
static uint32_t live_sum(void)
{
	const uint8_t *p = (const uint8_t *)&live;
	uint32_t h = 2166136261u;

	for (size_t i = 0; i < sizeof(live); i += sizeof(uint32_t)) {	// (sizeof(settings_t) % 4 == 0, above)
		uint32_t w;
		memcpy(&w, p + i, sizeof(w));
		h = (h ^ w) * 16777619u;
	}
	return h;
}

settings_t *settings_begin(void)
{
	storage_quick_lock();
	ensure();
	before = live_sum();
	return &live;
}

// The end of a section, under settings_begin's lock (left held)
static void section_end(uint32_t now_ms)
{
	if (live_sum() != before) {
		changed_ms = now_ms;	// the save waits until changes rest
	}
	dirty = memcmp(&live, &saved, sizeof(live)) != 0;	// false when changed back to what is stored
}

void settings_end(uint32_t now_ms)
{
	section_end(now_ms);
	storage_quick_unlock();
}

// Whatever is unsaved when the section ends is saved at the next poll: asked of dirty, which is exact, not of the sum
// (a message number's reservation must never wait on a 1 in 2^32). So a change from an earlier section that was
// still resting goes with it
void settings_end_soon(uint32_t now_ms)
{
	section_end(now_ms);
	if (dirty) {
		changed_ms = now_ms - SETTINGS_SAVE_DELAY_MS;	// the next settings_poll saves, not after changes rest
	}
	storage_quick_unlock();
}

// Where the next record goes: the first free slot after the newest one in its sector, else slot 0 of the next sector
// that holds no page of the set in force or of this save (erased first). False when every sector does
static bool next_slot(uint16_t *sector, uint16_t *slot, bool *erase)
{
	uint8_t *r = slot_buf;
	uint16_t sec = have_newest ? stats.sector : 0;
	uint16_t sl = have_newest && !at_start ? (uint16_t)(stats.slot + 1u) : 0;

	for (; sl < SLOTS; sl++) {
		if (read_slot(sec, sl, r) == SLOT_FREE) {
			*sector = sec;
			*slot = sl;
			*erase = false;
			return true;
		}
	}
	*slot = 0;
	*erase = true;
	for (uint16_t i = 0; i < sectors; i++) {
		*sector = have_newest ? (uint16_t)((sec + 1u + i) % sectors) : i;
		if (((valid_mask | save_mask) & (1u << *sector)) == 0) {
			return true;
		}
	}
	return false;
}

// One record (page `page`, n bytes of payload) to the next free slot, retried past slots that don't read back
static uint8_t put_buf[SLOT_SIZE];	// put_record's record, under the storage lock

static bool put_record(uint16_t page, const uint8_t *payload, uint16_t n)
{
	uint8_t *r = put_buf;
	uint32_t seq = next_seq;
	uint16_t layout = (uint16_t)(SETTINGS_LAYOUT_TAGGED | (page << SETTINGS_PAGE_SHIFT));	// ours: the owner tag

	memset(r, 0xFF, SLOT_SIZE);
	put32(&r[0], MAGIC);
	put32(&r[4], seq);
	r[8] = (uint8_t)layout;
	r[9] = (uint8_t)(layout >> 8);
	r[10] = (uint8_t)n;
	r[11] = (uint8_t)(n >> 8);
	memcpy(&r[HDR], payload, n);
	put32(&r[HDR + n], storage_crc32(0, r, HDR + n));

	for (int attempt = 0; attempt < RETRIES; attempt++) {
		uint16_t sec, sl;
		bool erase;
		if (!next_slot(&sec, &sl, &erase)) {
			return false;
		}
		uint32_t a = slot_addr(sec, sl);
		if (erase) {
			if (!board.flash->erase(slot_addr(sec, 0))) {
				return false;
			}
			stats.erases++;
		}
		// The record, then the commit word: a cut in between leaves an unfinished slot, which load skips
		static const uint8_t commit[4] = { 0, 0, 0, 0 };
		uint8_t *back = slot_buf;
		bool written = board.flash->write(a, r, HDR + n + 4u) && board.flash->write(a + COMMIT, commit, 4) &&
			       read_slot(sec, sl, back) == SLOT_VALID && get32(&back[4]) == seq;
		// Whatever happened, this slot is used now: the next attempt (or record) goes past it
		stats.sector = sec;
		stats.slot = sl;
		have_newest = true;
		at_start = false;
		if (written) {
			next_seq = seq + 1u;
			save_mask |= 1u << sec;
			return true;
		}
	}
	return false;
}

// Every page, the last first and page 0 last: page 0's commit makes the set the one in force
static bool save(const settings_t *s)
{
	bool ok = true;

	storage_lock();
	// The copy as taken. On a board whose cold RAM is the SRAM shared with the modem (save_copy), nothing in this
	// firmware touches that part or switches it off in any mode, but that the modem never does is shown on a radio
	// only for DMR voice (hardware-dm32.md 17.1). So the copy is checked before page 0 puts the set in force and once
	// more after: a copy that changed under the save fails it, nothing of it comes into force, and the next save
	// takes a fresh copy (settings.failures counts it)
	uint32_t sum = storage_crc32(0, (const uint8_t *)s, sizeof(*s));
	save_mask = 0;
	ok = fork_save(s);	// the fork's record first (settings_fork.c)
	for (unsigned k = SETTINGS_UP_PAGES; ok && k-- > 0;) {
		ok = (k != 0 || storage_crc32(0, (const uint8_t *)s, sizeof(*s)) == sum) &&
		     put_record((uint16_t)k, (const uint8_t *)s + k * SETTINGS_PAGE_BYTES, page_len(k));
	}
	if (ok) {
		valid_mask = save_mask;	// (in force, whatever the last check says: its sectors are the ones to keep)
		stats.seq = next_seq - 1u;
		retag = false;		// the set in force has the owner tag now
		poll_fails = 0;
	}
	ok = ok && storage_crc32(0, (const uint8_t *)s, sizeof(*s)) == sum;
	save_mask = 0;
	storage_unlock();
	if (ok) {
		stats.saves++;
	} else {
		stats.failures++;
	}
	return ok;
}

static bool save_now(void)
{
	storage_quick_lock();
	bool need = dirty || (retag && have_flash);	// an untagged set is saved again as it is, with the tag
	storage_quick_unlock();
	if (!need) {
		return true;	// (the storage lock is not taken: a poll with nothing to save never waits for a flash write)
	}
	if (!have_flash) {
		return false;
	}
	storage_lock();		// save_copy; then the quick lock inside it, for the copy alone (the order: see save_copy)
	storage_quick_lock();
	// Asked again now that the storage lock is held: another task may have saved this very set while this one waited
	// for the lock (both had read "dirty" before either took it), and the set was then written twice
	need = dirty || retag;
	if (need) {
		save_copy = live;
	}
	storage_quick_unlock();
	bool ok = !need || save(&save_copy);
	if (ok && need) {
		storage_quick_lock();
		saved = save_copy;
		dirty = memcmp(&live, &saved, sizeof(live)) != 0;	// changed again meanwhile: saved later
		storage_quick_unlock();
	}
	storage_unlock();
	return ok;
}

// After a claim (storage.h): the settings area is ours and blank now; what the radio runs with is saved there
static void attach(uint32_t now_ms)
{
	const hal_flash_map_t *m = storage_map();
	if (!storage_ready() || m == NULL || m->settings_size < 2u * STORAGE_SECTOR) {
		return;
	}
	storage_quick_lock();
	ensure();
	sectors = (uint16_t)(m->settings_size / STORAGE_SECTOR);
	if (sectors > SECTORS_MAX) {
		sectors = SECTORS_MAX;
	}
	have_newest = false;
	at_start = false;
	retag = false;
	valid_mask = 0;
	next_seq = 1;
	stats.seq = 0;
	stats.sector = 0;
	stats.slot = 0;
	stats.skipped = 0;
	stats.untagged = 0;
	stats.untagged_read = false;
	stats.load = SETTINGS_DEFAULTS;
	// Nothing stored: unlike anything live holds, so the first poll saves. Under a hold, saved is the state the
	// release goes back to: kept, and the release leaves the blank area to be saved (settings_release)
	if (!held) {
		memset(&saved, 0xFF, sizeof(saved));
	}
	dirty = true;
	changed_ms = now_ms - SETTINGS_SAVE_DELAY_MS;
	have_flash = true;
	storage_quick_unlock();
}

void settings_poll(uint32_t now_ms)
{
	if (storage_claim_pending()) {
		bool region = storage_region() == STORAGE_REGION_FOREIGN;	// not a range claim: the settings area is new
		if (storage_claim() && region) {
			attach(now_ms);
		}
	}
	// A save that failed is not tried again at every poll: a flash whose programs fail (worn, write-protected) took
	// up to four slots and a sector erase per record ten times a second, on the housekeeping task, for as long as a
	// change waited. The wait doubles from 4 s to 64 s; a save that works (settings_flush too) ends it
	if (poll_fails != 0 && (int32_t)(now_ms - poll_retry_ms) < 0) {
		return;
	}
	// (an untagged set is saved again at once: until then nothing in the ring says the settings are ours)
	if (have_flash && !held && (retag || (dirty && (now_ms - changed_ms) >= SETTINGS_SAVE_DELAY_MS))) {
		if (!save_now()) {
			retag = false;	// the next save of a change has the tag
			poll_fails = (uint8_t)(poll_fails < 5u ? poll_fails + 1u : 5u);
			poll_retry_ms = now_ms + ((uint32_t)SETTINGS_SAVE_DELAY_MS << poll_fails);
		}
	}
}

#include "settings_keypin.c"

bool settings_flush(void)
{
	if (held) {
#if CONFIG_RADIO_DETOUR
		kp_through();
#endif
		// Nothing else is saved: what is stored is the state before the hold, the one the radio returns to
		return false;
	}
	return save_now() && !dirty;
}

#include "settings_zeroize.c"

#if CONFIG_RADIO_DETOUR
bool settings_hold(void)
{
	storage_quick_lock();
	ensure();
	// Unsaved changes would be dropped with the hold's: the caller waits for the save. Without a flash nothing is
	// ever saved: the hold's start is the state a release goes back to
	bool ok = !dirty || !have_flash;
	if (ok) {
		if (!have_flash) {
			saved = live;
			dirty = false;
		}
		held = true;
	}
	storage_quick_unlock();
	return ok;
}

void settings_release(bool discard)
{
	storage_quick_lock();
	if (held && discard) {
		uint8_t kp[KP_LEN];	// the key PIN's fields stay as they are now (kp_through): a hold never undoes a count

		memcpy(kp, (const uint8_t *)&live + KP_AT, KP_LEN);
		live = saved;
		memcpy((uint8_t *)&live + KP_AT, kp, KP_LEN);
		// An area claimed during the hold holds no record yet; a PIN set or cleared during it waits for its save
		dirty = (have_flash && !have_newest) || memcmp(&live, &saved, sizeof(live)) != 0;
	}
	held = false;
	storage_quick_unlock();
}

bool settings_held(void)
{
	return held;
}
#endif

void settings_get_stats(settings_stats_t *s)
{
	storage_quick_lock();
	*s = stats;
	s->dirty = dirty;
	storage_quick_unlock();
}
