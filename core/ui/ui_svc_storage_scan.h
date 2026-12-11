// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's Settings > Talk & listen scan speed rows (radio_keys_fork.h), read and stored as the Sound tones are.
// Included by ui_svc_storage.c after its storage jobs, which this file uses. Not a header of its own

#if CONFIG_SCAN
// The radio core's copy: the key, when the codeplug has one, is already in it (kv_load)
static int32_t scan_get(uint8_t id)
{
	radio_settings_t rs;
	radio_get_settings(&rs);
	return id == UI_SET_SCAN_DWELL ? rs.scan_dwell_ms : rs.scan_delay_ms;
}

// The key is written when the settings area can be, then the radio core takes the value (tone_job). The row in
// job.channel (UI_SET_SCAN_*); the value is wider than job.temp, so its low byte goes in job.squelch, its high byte in
// job.power
static void scan_job(void *ctx)
{
	(void)ctx;
	uint16_t v = (uint16_t)(job.squelch | job.power << 8);
	radio_settings_t rs;
	radio_get_settings(&rs);
	radio_scan_t was;
	radio_scan_get(&rs, &was);
	if (job.channel == UI_SET_SCAN_DWELL) {
		rs.scan_dwell_ms = v;
	} else {
		rs.scan_delay_ms = v;
	}
	if (radio_scan_store(&rs, &was) != 0) {
		save_failed(TRN(STORE_ERR_CODEPLUG_WRITE, "Couldn't write the codeplug: not saved"));
		return;
	}
	radio_get_settings(&rs);	// again after the write: another change meanwhile stays, only this one changes
	if (job.channel == UI_SET_SCAN_DWELL) {
		rs.scan_dwell_ms = v;
	} else {
		rs.scan_delay_ms = v;
	}
	radio_set_settings(&rs);
}

static bool scan_post(uint8_t id, int32_t value)
{
	const codeplug_key_row_t *row = &radio_scan_rows[id == UI_SET_SCAN_DWELL ? 0 : 1];
	if (value < 0 || !codeplug_keys_valid(row, (uint32_t)value) || job_busy())
		return false;
	job.channel = id;
	job.squelch = (uint8_t)value;
	job.power = (uint8_t)((uint32_t)value >> 8);
	return storage_job_post(scan_job, NULL);
}
#else
static int32_t scan_get(uint8_t id)
{
	(void)id;
	return 0;
}

static bool scan_post(uint8_t id, int32_t value)
{
	(void)id;
	(void)value;
	return false;
}
#endif
