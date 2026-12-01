// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A section's change noticed by a sum of the live settings. Included by settingsTest.c in place, inside the file's top level;
// not a header of its own

// A section's change is noticed by a sum of the live settings, not against a copy of them (settings.c live_sum):
// a change of any one byte restarts the wait, one that changes nothing doesn't, and settings_end_soon asks what is
// unsaved, so it never depends on the sum. settings_peek reads the settings in force in place
static void test_sections(void)
{
	settings_stats_t st;
	uint32_t t = 100000u;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	settings_poll(t);			// the first save, if the start-up left one to do
	for (size_t i = 0; i < sizeof(settings_t); i++, t += 3u * SETTINGS_SAVE_DELAY_MS) {
		settings_get_stats(&st);
		uint32_t saves = st.saves;
		settings_t *w = settings_begin();
		((uint8_t *)w)[i] ^= 0x5Au;
		settings_end(t);
		w = settings_begin();		// nothing changed: the wait runs from t still
		settings_end(t + 1u);
		settings_poll(t + SETTINGS_SAVE_DELAY_MS - 1u);
		settings_get_stats(&st);
		if (st.saves != saves || !st.dirty) {
			CHECK(false);		// byte i's change didn't restart the wait
			break;
		}
		settings_poll(t + SETTINGS_SAVE_DELAY_MS);
		settings_get_stats(&st);
		if (st.saves != saves + 1u || st.dirty) {
			CHECK(false);
			break;
		}
	}

	// In place: what settings_read copies, and a change shows at once
	settings_t s;
	settings_read(&s);
	const settings_t *p = settings_peek();
	CHECK(memcmp(p, &s, sizeof(s)) == 0);
	settings_peek_end();
	settings_t *w = settings_begin();
	w->squelch = (uint8_t)(s.squelch + 1u);
	settings_end(t);
	p = settings_peek();
	CHECK(p->squelch == (uint8_t)(s.squelch + 1u));
	settings_peek_end();

	// settings_end_soon: the squelch change above is resting; a section that changes nothing itself still has it
	// saved at the next poll
	settings_get_stats(&st);
	uint32_t saves = st.saves;
	CHECK(st.dirty);
	settings_begin();
	settings_end_soon(t + 1u);
	settings_poll(t + 2u);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 1u && !st.dirty);
	// ... its own change too, and with nothing unsaved it saves nothing
	w = settings_begin();
	w->squelch = s.squelch;
	settings_end_soon(t + 3u);
	settings_poll(t + 4u);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 2u && !st.dirty);
	settings_begin();
	settings_end_soon(t + 5u);
	settings_poll(t + 6u);
	settings_poll(t + 6u + SETTINGS_SAVE_DELAY_MS);
	settings_get_stats(&st);
	CHECK(st.saves == saves + 2u);
	CHECK(sim_flash_violations() == 0);
}
