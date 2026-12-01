// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key fill with an air-framed mode. Included by radioCoreTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_FILL && CONFIG_AIR
// The receiver's floor for the noise grab's gate (key-fill.md 6.1): down at once, up 1 dB per RADIO_FLOOR_RISE_MS at
// most, never above RADIO_FLOOR_MAX_DBM
static void test_rf_floor(void)
{
	static radio_sm_t f;
	memset(&f, 0, sizeof f);
	CHECK(radio_sm_rf_floor(&f) == 0);
	radio_sm_floor_track(&f, 0, 1000);		// no reading: nothing
	radio_sm_floor_track(&f, -127, 1000);		// the chip's "nothing yet" after a retune: nothing
	CHECK(radio_sm_rf_floor(&f) == 0);
	uint32_t t = 1000;
	for (int i = 0; i < 40; i++)
		radio_sm_floor_track(&f, -106, t += 100);	// the channel's floor, read again and again
	CHECK(radio_sm_rf_floor(&f) == -106);
	radio_sm_floor_track(&f, -118, t += 100);	// one odd low reading: the floor moves little
	CHECK(radio_sm_rf_floor(&f) >= -108);
	for (int i = 0; i < 40; i++)
		radio_sm_floor_track(&f, -106, t += 100);
	for (int i = 0; i < 40; i++)
		radio_sm_floor_track(&f, -110, t += 100);	// quieter for a few seconds: down with it
	CHECK(radio_sm_rf_floor(&f) <= -109);
	int16_t low = radio_sm_rf_floor(&f);
	radio_sm_floor_track(&f, -60, t += 100);	// a carrier: up only 1 dB per RADIO_FLOOR_RISE_MS
	for (int i = 0; i < 6; i++) {
		t += RADIO_FLOOR_RISE_MS;
		radio_sm_floor_track(&f, -60, t);
	}
	CHECK(radio_sm_rf_floor(&f) <= low + 6);
	for (int i = 0; i < 60; i++) {
		t += RADIO_FLOOR_RISE_MS;
		radio_sm_floor_track(&f, -60, t);
	}
	CHECK(radio_sm_rf_floor(&f) == RADIO_FLOOR_MAX_DBM);	// capped however long it lasts
	for (int i = 0; i < 60; i++)
		radio_sm_floor_track(&f, -104, t += 100);	// gone: back down as the average comes down
	CHECK(radio_sm_rf_floor(&f) <= -103);

	// The gate waits for the receiver to settle on the channel: not scanning or in dual watch, and
	// RADIO_NOISE_SETTLE_MS after a tune (review: the reading before the hold could be another frequency's)
	f.rf_tuned_ms = t;
	CHECK(!radio_sm_noise_settled(&f, t + 100));
	CHECK(radio_sm_noise_settled(&f, t + RADIO_NOISE_SETTLE_MS));
	f.scan.kind = SCAN_DUAL;
	CHECK(!radio_sm_noise_settled(&f, t + 10000));
	f.scan.kind = SCAN_ZONE;
	CHECK(!radio_sm_noise_settled(&f, t + 10000));
	f.scan.kind = SCAN_OFF;
	CHECK(radio_sm_noise_settled(&f, t + 10000));
}
#endif
