// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe's scrub of the settings ring (zeroize.md 4). Part of settings.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef SETTINGS_PART

#if CONFIG_ZEROIZE
// The ring's sectors as a mask
static uint32_t ring_mask(void)
{
	return sectors >= SECTORS_MAX ? 0xFFFFFFFFu : (1u << sectors) - 1u;
}

// Erase every ring sector of `which` (a mask) that isn't blank; every one is tried
static bool ring_erase(uint32_t which)
{
	bool ok = true;
	for (uint16_t s = 0; s < sectors; s++) {
		if (which & (1u << s)) {
			ok = storage_ring_erase(s) && ok;
		}
	}
	return ok;
}

// The power-safe scrub: at every instant the ring holds a whole, valid set (the one in force before, or the live
// settings), so a power cut never brings the radio up on the defaults (key PIN off, wipe code off). False when it
// can't be done that way (a flash error, or no sector free of the set in force after two tries): nothing is lost,
// and the caller falls back on the erase of the whole ring. True with *clean false: the live settings are in force
// in a sector of their own, but an old sector didn't erase (tried twice)
static bool scrub_in_place(const settings_t *copy, bool *clean)
{
	for (int pass = 0; pass < 3; pass++) {
		uint32_t old = valid_mask, free_mask = ring_mask() & ~old;
		if (free_mask == 0) {
			// Every sector holds a page of the set (a ring of two with the set across both): an ordinary save puts
			// the next set after it, in the newest sector alone when it has the room
			if (!save(copy)) {
				return false;
			}
			continue;
		}
		// 1. One erased sector: the first after the newest record that holds no page of the set in force
		uint16_t f = 0;
		for (uint16_t i = 0; i < sectors; i++) {
			f = (uint16_t)(((have_newest ? stats.sector : 0u) + 1u + i) % sectors);
			if (free_mask & (1u << f)) {
				break;
			}
		}
		if (!storage_ring_erase(f)) {
			return false;
		}
		// 2. The live settings into it from slot 0: page 0's commit word puts them in force. Until then the old set
		// is; save() erases no sector that holds a page of either, and one it moves on to (slots that don't read
		// back) is erased before it is used. So every record in the new set's sectors is the new set's
		stats.sector = f;
		have_newest = true;
		at_start = true;
		bool ok = save(copy);
		at_start = false;
		if (!ok) {
			return false;
		}
		// 3. Everything else: the old set's sectors first (the newest copy of what is scrubbed), then the others
		bool erased = ring_erase(old & ~valid_mask);
		erased = ring_erase(ring_mask() & ~valid_mask & ~old) && erased;
		*clean = erased || ring_erase(ring_mask() & ~valid_mask);
		return true;
	}
	return false;
}

bool settings_scrub(void)
{
	storage_lock();		// one sequence: nothing else writes the ring from the first erase to the last (and save_copy)
	storage_quick_lock();
	ensure();
	save_copy = live;
	storage_quick_unlock();
	// The journal (J1 holds a copy of the last sector rewritten), the staging area and the shared buffers
	bool ok = storage_scrub_rest(), clean = false;
	bool stored = have_flash && storage_ready() && scrub_in_place(&save_copy, &clean);
	if (stored) {
		ok = clean && ok;
	} else {
		// As before the scrub was power-safe: the whole ring erased (the wipe's promise comes first: no old copy
		// is left when this returns, whatever failed), then the live settings saved as its first record
		ok = storage_scrub() && ok;
		storage_quick_lock();
		memset(&saved, 0, sizeof(saved));
		storage_quick_unlock();
		attach(0);
		stored = have_flash && storage_ready() && save(&save_copy);
		ok = stored && ok;
	}
	storage_quick_lock();
	before = 0;
	if (stored) {
		saved = save_copy;
		dirty = memcmp(&live, &saved, sizeof(live)) != 0;	// changed meanwhile: saved later
	}
	storage_quick_unlock();
	memset(slot_buf, 0, sizeof(slot_buf));	// the slot read last held a record, keys in it
	memset(put_buf, 0, sizeof(put_buf));
	memset(&save_copy, 0, sizeof(save_copy));	// ... and the last save's copy of live, from before the caller's change
	storage_unlock();
	return ok;
}

settings_scrub_t settings_scrub_ring(void)
{
	bool clean = false;

	if (!have_flash || !storage_ready()) {
		return SETTINGS_SCRUB_FAILED;
	}
	storage_lock();
	// Not now: under a hold the live settings are the detour's, and saving them would lose the state the release
	// goes back to; a codeplug being written (a CPS sector pending, an image staged with its commit record) is not
	// kept waiting a second for the ring's erases. Nothing was touched: the caller tries again later
	if (held || storage_write_pending()) {
		storage_unlock();
		return SETTINGS_SCRUB_BUSY;
	}
	storage_quick_lock();
	ensure();
	save_copy = live;
	storage_quick_unlock();
	// Only the power-safe way and only the ring: when a step fails the old set (or the new one) stays in force and
	// nothing else is erased. No fallback on the whole ring's erase: that is the wipe's (settings_scrub)
	bool stored = scrub_in_place(&save_copy, &clean);
	storage_quick_lock();
	if (stored) {
		saved = save_copy;
		dirty = memcmp(&live, &saved, sizeof(live)) != 0;
		before = 0;	// the sum of live at the last settings_begin: of what was scrubbed
	}
	storage_quick_unlock();
	memset(slot_buf, 0, sizeof(slot_buf));
	memset(put_buf, 0, sizeof(put_buf));
	memset(&save_copy, 0, sizeof(save_copy));
	storage_unlock();
	return stored && clean ? SETTINGS_SCRUB_DONE : SETTINGS_SCRUB_FAILED;
}
#endif

#endif
