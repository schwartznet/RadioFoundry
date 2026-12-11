// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's scan speed keys (docs/spec/fork-codeplug-keys.md 2). Included by radioCoreTest.c before main, which runs
// it last: the tests before it time their steps from the start, so these runs must not come first. Not a header of its
// own
#if CONFIG_SCAN
static void test_fork_scan_keys(void)
{
	settings_t sv;
	// Absent keys: the menu shows the radio's own copy; a change writes the key (the settings area can be written) and
	// the radio's own copy follows
	(void)codeplug_kv_remove(CODEPLUG_KEY_SCAN_DWELL);
	(void)codeplug_kv_remove(CODEPLUG_KEY_SCAN_DELAY);
	kv_serial++;
	run(20);
	CHECK(ui_svc_setting_get(UI_SET_SCAN_DWELL) == RADIO_SCAN_DWELL_MS);
	CHECK(ui_svc_setting_get(UI_SET_SCAN_DELAY) == RADIO_SCAN_DELAY_MS);
	CHECK(ui_svc_setting_set(UI_SET_SCAN_DWELL, 75) && storage_job_busy());
	storage_job_poll();
	run(20);
	uint8_t kb[4];
	CHECK(sm.set.scan_dwell_ms == 75 && ui_svc_setting_get(UI_SET_SCAN_DWELL) == 75);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SCAN_DWELL, kb, sizeof kb) == 2 && kb[0] == 75);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SCAN_DELAY, kb, sizeof kb) < 0);	// only the row that changed
	settings_read(&sv);
	CHECK(sv.rs_scan_dwell_ms == 75);
	// Out of range: refused, nothing changes
	CHECK(!ui_svc_setting_set(UI_SET_SCAN_DWELL, 49) && !ui_svc_setting_set(UI_SET_SCAN_DELAY, 10001));
	CHECK(!storage_job_busy() && sm.set.scan_dwell_ms == 75);
	// A key written by the Codeplug Editor holds over the radio's own copy, which follows it
	const uint8_t dwell100[2] = { 100, 0 }, delay500[2] = { 0xF4, 0x01 };
	kv_t3_set(CODEPLUG_KEY_SCAN_DWELL, dwell100, 2);
	kv_t3_set(CODEPLUG_KEY_SCAN_DELAY, delay500, 2);
	run(20);
	settings_read(&sv);
	CHECK(sm.set.scan_dwell_ms == 100 && sm.set.scan_delay_ms == 500 && sv.rs_scan_dwell_ms == 100);
	CHECK(ui_svc_setting_get(UI_SET_SCAN_DELAY) == 500);
	// A value the setting can't take reads as absent: the radio keeps what it has
	const uint8_t dwell10[2] = { 10, 0 };
	kv_t3_set(CODEPLUG_KEY_SCAN_DWELL, dwell10, 2);
	run(20);
	CHECK(sm.set.scan_dwell_ms == 100);
	kv_t3_set(CODEPLUG_KEY_SCAN_DWELL, dwell100, 2);
	run(20);
	// A settings change from elsewhere (the UI's older copy) doesn't undo the key
	radio_settings_t rs;
	radio_get_settings(&rs);
	rs.scan_dwell_ms = 300;
	radio_set_settings(&rs);
	run(20);
	CHECK(sm.set.scan_dwell_ms == 100);
	// The menu with the key present writes the key too, then the radio's copy follows
	CHECK(ui_svc_setting_set(UI_SET_SCAN_DWELL, 250));
	storage_job_poll();
	run(20);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SCAN_DWELL, kb, sizeof kb) == 2 && kb[0] == 250 && kb[1] == 0);
	CHECK(sm.set.scan_dwell_ms == 250 && ui_svc_setting_get(UI_SET_SCAN_DWELL) == 250);
	// ... and a present key that can't be updated refuses the change
	kv_held = true;
	n_ev = 0;
	CHECK(ui_svc_setting_set(UI_SET_SCAN_DELAY, 1000));
	storage_job_poll();
	run(20);
	CHECK(n_ev == 1 && last_ev.kind == UI_EV_SAVE_FAILED && sm.set.scan_delay_ms == 500);
	// The debug link's SETTING 8 / 9 store as the menu does: busy while held, the key follows once it can be written,
	// a value out of range is a bad argument
	CHECK(debuglink_radio_feature_op(DL_OP_SETTING, (const uint8_t[]){ 8, 0xE8, 0x03 }, 3) == DL_ST_BUSY);
	kv_held = false;
	CHECK(debuglink_radio_feature_op(DL_OP_SETTING, (const uint8_t[]){ 8, 0xE8, 0x03 }, 3) == DL_ST_OK);
	run(20);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SCAN_DELAY, kb, sizeof kb) == 2 && kb[0] == 0xE8 && kb[1] == 0x03);
	CHECK(sm.set.scan_delay_ms == 1000);
	CHECK(debuglink_radio_feature_op(DL_OP_SETTING, (const uint8_t[]){ 9, 20, 0 }, 3) == DL_ST_BAD_ARG);
	CHECK(sm.set.scan_dwell_ms == 250);
	// Back to the defaults, no keys
	(void)codeplug_kv_remove(CODEPLUG_KEY_SCAN_DWELL);
	(void)codeplug_kv_remove(CODEPLUG_KEY_SCAN_DELAY);
	kv_serial++;
	radio_get_settings(&rs);
	rs.scan_dwell_ms = RADIO_SCAN_DWELL_MS;
	rs.scan_delay_ms = RADIO_SCAN_DELAY_MS;
	radio_set_settings(&rs);
	run(20);
	n_ev = 0;
}
#endif
