// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's tables of radio core settings the codeplug's settings area holds (docs/spec/fork-codeplug-keys.md).
// Included at the end of radio_keys.h, not on its own
#ifndef RFOUNDRY_RADIO_KEYS_FORK_H
#define RFOUNDRY_RADIO_KEYS_FORK_H

// The scan's speed (Settings > Talk & listen): how long it listens on a quiet channel, and how long it waits after a
// signal ends. The radio's own copy is radio_settings_t.scan_dwell_ms and scan_delay_ms; its owner copies them into this
// struct for the table and back (radio_scan_get, radio_scan_put)
typedef struct {
	uint16_t dwell_ms;
	uint16_t delay_ms;
} radio_scan_t;

#define RADIO_SCAN_DWELL_MIN	50	// SCAN_SETTLE_MS: a shorter listen hears nothing
#define RADIO_SCAN_DWELL_MAX	1000
#define RADIO_SCAN_DELAY_MAX	10000

static const codeplug_key_row_t radio_scan_rows[] = {
	CODEPLUG_KEY_ROW(CODEPLUG_KEY_SCAN_DWELL, CODEPLUG_T_UINT, CONFIG_SCAN, radio_scan_t, dwell_ms, RADIO_SCAN_DWELL_MIN,
			 RADIO_SCAN_DWELL_MAX),
	CODEPLUG_KEY_ROW(CODEPLUG_KEY_SCAN_DELAY, CODEPLUG_T_UINT, CONFIG_SCAN, radio_scan_t, delay_ms, 0,
			 RADIO_SCAN_DELAY_MAX),
};
#define RADIO_SCAN_ROWS_N	((uint8_t)(sizeof(radio_scan_rows) / sizeof(radio_scan_rows[0])))

static inline void radio_scan_get(const radio_settings_t *s, radio_scan_t *t)
{
	t->dwell_ms = s->scan_dwell_ms;
	t->delay_ms = s->scan_delay_ms;
}

static inline void radio_scan_put(radio_settings_t *s, const radio_scan_t *t)
{
	s->scan_dwell_ms = t->dwell_ms;
	s->scan_delay_ms = t->delay_ms;
}

// The codeplug's scan keys over the radio's own copy. True if one changed
static inline bool radio_scan_apply(radio_settings_t *s)
{
	radio_scan_t t;
	radio_scan_get(s, &t);
	if (!codeplug_keys_apply(radio_scan_rows, RADIO_SCAN_ROWS_N, &t)) {
		return false;
	}
	radio_scan_put(s, &t);
	return true;
}

// Store a change of the scan's speed as every keyed setting is (codeplug-settings.md 5.2): a key the codeplug holds
// would put the old value back. was: before the change, s: after. 0 stored (or nothing to store), 1 a value out of
// range, 2 the key couldn't be written
static inline uint8_t radio_scan_store(const radio_settings_t *s, const radio_scan_t *was)
{
	radio_scan_t now;
	radio_scan_get(s, &now);
	for (uint8_t i = 0; i < RADIO_SCAN_ROWS_N; i++) {
		uint32_t f = codeplug_keys_field(&radio_scan_rows[i], &now);
		if (f != codeplug_keys_field(&radio_scan_rows[i], was) && !codeplug_keys_valid(&radio_scan_rows[i], f)) {
			return 1;
		}
	}
	return codeplug_keys_store(radio_scan_rows, RADIO_SCAN_ROWS_N, was, &now) ? 0 : 2;
}

#endif
