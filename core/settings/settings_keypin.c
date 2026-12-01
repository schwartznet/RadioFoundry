// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN's fields saved through a hold (key-pin.md 4). Part of settings.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef SETTINGS_PART

#if CONFIG_RADIO_DETOUR
// The key PIN's fields (kp_flags to kp_hash, key-pin.md 5) are no part of a hold: a wrong PIN counted during one is
// stored during it and stays counted after it, or a detour would be a way to try PINs for free (key-pin.md 4). The
// mark of a wipe owed (otar_wipe_pend, the octet before them) goes with them: the Nth wrong PIN sets it with the
// count, and a hold must not drop a wipe that is owed (key-pin.md 4.1)
#define KP_AT	offsetof(settings_t, otar_wipe_pend)
#define KP_LEN	(offsetof(settings_t, kp_hash) + sizeof(((settings_t *)0)->kp_hash) - KP_AT)
_Static_assert(offsetof(settings_t, kp_flags) == offsetof(settings_t, otar_wipe_pend) + 1u, "the mark, then the PIN's fields");

// Under a hold: the stored state with the live key PIN fields, saved when they differ. Nothing else of live is stored.
// The record is built in save_copy, as save_now's: until 2026-11-29 it was a settings_t in this frame, 632 bytes on
// the UI task's stack when a key PIN try is flushed during a hold
static void kp_through(void)
{
	storage_quick_lock();
	bool need = have_flash &&
		memcmp((const uint8_t *)&live + KP_AT, (const uint8_t *)&saved + KP_AT, KP_LEN) != 0;
	storage_quick_unlock();
	if (!need) {
		return;		// (the storage lock is not taken: as save_now)
	}
	storage_lock();		// save_copy; then the quick lock inside it, for the copy alone (the order: see save_copy)
	storage_quick_lock();
	save_copy = saved;
	memcpy((uint8_t *)&save_copy + KP_AT, (const uint8_t *)&live + KP_AT, KP_LEN);
	storage_quick_unlock();
	if (save(&save_copy)) {
		storage_quick_lock();
		memcpy((uint8_t *)&saved + KP_AT, (const uint8_t *)&save_copy + KP_AT, KP_LEN);
		storage_quick_unlock();
	}
	storage_unlock();
}
#endif

#endif
