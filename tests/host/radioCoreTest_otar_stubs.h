// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR's settings, codeplug and transport stubs. Included by radioCoreTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_OTAR
#if HAL_RTC_HOST
// The board's backed clock (hal_rtc.h), in place of utc_clock.c's defaults: none, as on a board without one, until a
// test turns it on. It holds the time last set; it doesn't run
static bool rtc_on;
static int64_t rtc_s;
static int rtc_sets;
bool hal_rtc_get(int64_t *unix_s)
{
	if (!rtc_on)
		return false;
	*unix_s = rtc_s;
	return true;
}
bool hal_rtc_set(int64_t unix_s)
{
	if (!rtc_on)
		return false;
	rtc_s = unix_s;
	rtc_sets++;
	return true;
}
#endif

// A storage job that does nothing: the job slot taken by another write
static void idle_job(void *ctx) { (void)ctx; }
void radio_aes_test_reset(void);	// radio_aes.c: its RAM as a power cut leaves it

// --- A key every hour for years, through the radio task's own keysets and erases (radio_aes.c; otar.md 36, 37, 38)
static __typeof__(kv_t3) kv_soak;	// the key store as it was before
// Rewrites of the key area's sector: the stores, and the keys removed alone
static unsigned soak_wear(void) { return kv_writes + kv_alone; }
static bool otar_key_there(uint8_t kid);
static void soak_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 1000u) {
		now += 1000u;
		radio_sm_poll(&sm, now);
		storage_job_poll();
	}
}

static void soak_req(uint8_t op, uint32_t value)
{
	radio_req_t o = { RREQ_OTAR, op, value };
	radio_sm_request(&sm, &o, now);
	soak_for(1000);
}

// The system's traffic keys: every one is named by the saved keysets (the previous one through its overlap and
// while its erase is owed) or by the saved erase mark, so none is ever left with nothing naming it; and the active
// key is there
static void soak_check(uint8_t osys, unsigned line)
{
	settings_t sv;
	settings_read(&sv);
	const otar_keys_t *k = &sv.otar;
	unsigned n = 0, stray = 0;
	bool act = false;
	for (uint8_t i = 0; i < kv_t3_n; i++) {
		if (kv_t3[i].key < CODEPLUG_KEY_TRAFFIC || kv_t3[i].key >= 0x1D00u || kv_t3[i].len <= CODEPLUG_TRAFFIC_HDR ||
		    kv_t3[i].v[0] != osys)
			continue;
		uint8_t kid = kv_t3[i].v[2];
		n++;
		act = act || kid == k->kid_active[0];
		if (kid != k->kid_active[0] && !((k->flags & OTAR_F_NEXT) && kid == k->kid_next[0]) &&
		    !((k->flags & (OTAR_F_PREV | OTAR_F_OWED)) && kid == k->kid_prev[0]) &&
		    !(sv.otar_erase[0] != 0 && sv.otar_erase[1] == kid))
			stray++;
	}
	if (stray != 0 || !act || n > 3u) {
		printf("FAIL %s:%u: soak: %u keys, %u named by nothing, active %s\n", __FILE__, line, n, stray,
		       act ? "there" : "gone");
		failures++;
	}
	checks++;
}

static void soak_key(unsigned r, uint8_t key[32])
{
	for (unsigned i = 0; i < 32; i++)
		key[i] = (uint8_t)(r * 31u + i * 7u + 1u);
	key[0] = (uint8_t)r;
	key[1] = (uint8_t)(r >> 8);
	key[2] = 0xA5;
}

static bool soak_holds(uint8_t osys, uint8_t kid, unsigned r)
{
	uint8_t want[32], have[32];
	soak_key(r, want);
	return codeplug_traffic_key(osys, DMR_AES_ALG_AES256, kid, have, sizeof have) == 32 && memcmp(want, have, 32) == 0;
}

// The next key ID as a net control picks it: 1 to 255 and round again, never one a keyset names
static uint8_t soak_id(uint8_t last)
{
	settings_t sv;
	settings_read(&sv);
	const otar_keys_t *k = &sv.otar;
	for (;;) {
		last = last == 255u ? 1u : (uint8_t)(last + 1u);
		if (last != k->kid_active[0] && !((k->flags & OTAR_F_NEXT) && last == k->kid_next[0]) &&
		    !((k->flags & OTAR_F_PREV) && last == k->kid_prev[0]))
			return last;
	}
}

// 620 soaked and more on the hourly schedule of a member in a net: the next key stored 45 minutes after a key switch,
// the switch on the hour. Most take one write of the key area (the store, which removes the old key with it). In
// between: a key stored early and two switches 10 minutes apart with the first old key's erase still owed; the next
// key stored under the owed key's own ID; a power cut between the store and the mark's clearing; a power cut during
// the overlap; and a member the run reaches late, a minute before the switch (otar.md 38: one write all the same).
// The key IDs go round more than twice and the keyset number over the top
static void otar_soak(uint8_t osys)
{
	enum { PLAIN, TWICE, SAME_ID, CUT_STORE, CUT_OVERLAP, LATE };
	const uint32_t min = 60000u;
	settings_t sv;
	uint8_t key[32];
	unsigned soaked = 0, plain = 0, kinds[6] = { 0 }, id_rounds = 0;
	uint8_t act = sm.view.otar.kid, prev = act, last_id = act;
	bool has_prev = false;

	// From keyset 65300, the active key alone
	soak_req(RADIO_OTAR_RESET, act | (65300u << 8));
	soak_for(2000);
	uint16_t ks = 65300u;
	CHECK(sm.view.otar.keyset == ks && sm.view.otar.kid == act && !sm.view.otar.has_next && !sm.view.otar.has_prev);
	soak_check(osys, __LINE__);
	for (unsigned r = 0; soaked < 620u; r++) {
		unsigned kind = !has_prev ? PLAIN : r % 7u == 3u ? TWICE : r % 11u == 5u ? SAME_ID : r % 13u == 6u ? CUT_STORE :
				r % 17u == 8u ? CUT_OVERLAP : r % 5u == 2u ? LATE : PLAIN;
		unsigned w = soak_wear();
		uint8_t nk = kind == SAME_ID ? prev : soak_id(last_id);
		if (kind != SAME_ID) {
			id_rounds += nk < last_id;
			last_id = nk;
		}
		kinds[kind]++;
		soak_key(r, key);
		if (kind == TWICE) {
			// The next key comes early, 10 minutes after the switch: nothing is owed yet, one write
			soak_for(10u * min);
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, nk, key, 32) && soak_wear() == w + 1u);
			soak_req(RADIO_OTAR_NEXT, nk);
			soak_for(21u * min);
		} else if (kind == CUT_OVERLAP) {
			// The power goes 20 minutes into the overlap: the previous keyset is dropped at the start, its key
			// erased alone (a second write)
			soak_for(20u * min);
			radio_aes_test_reset();
			settings_read(&sv);
			radio_aes_start(sv.aes_mi_res);
			soak_for(11u * min);
			CHECK(!otar_key_there(prev) && soak_wear() == w + 1u);
		} else {
			soak_for(31u * min);
		}
		// The overlap is over: the old key isn't heard, and in a net its erase waits for the next key's store
		settings_read(&sv);
		CHECK(!sm.view.otar.has_prev && !(sv.otar.flags & OTAR_F_PREV));
		if (has_prev && kind != CUT_OVERLAP)
			CHECK((sv.otar.flags & OTAR_F_OWED) && sv.otar.kid_prev[0] == prev && otar_key_there(prev));
		soak_check(osys, __LINE__);
		if (kind == TWICE) {
			// No store came. The switch 40 minutes after the last one finds the erase still owed: the keysets
			// forget that key, the erase mark names it, and it is erased alone (a second write)
			soak_for(9u * min);
			soak_req(RADIO_OTAR_NOW, 0);
			ks = otar_ks_after(ks);
			soaked++;
			soak_for(2000);
			settings_read(&sv);
			CHECK(sm.view.otar.kid == nk && sm.view.otar.keyset == ks && sm.view.otar.prev_kid == act);
			CHECK(!otar_key_there(prev) && sv.otar_erase[0] == 0 && soak_wear() == w + 2u && soak_holds(osys, nk, r));
			soak_check(osys, __LINE__);
			prev = act;
			act = nk;
			// ... and a second switch 10 minutes later, inside the overlap of the first: that previous key goes at
			// once too (its store, then its own write)
			nk = soak_id(last_id);
			id_rounds += nk < last_id;
			last_id = nk;
			soak_key(r + 5000u, key);
			soak_for(5u * min);
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, nk, key, 32) && soak_wear() == w + 3u);
			soak_req(RADIO_OTAR_NEXT, nk);
			soak_for(5u * min);
			soak_req(RADIO_OTAR_NOW, 0);
			ks = otar_ks_after(ks);
			soaked++;
			soak_for(2000);
			settings_read(&sv);
			CHECK(sm.view.otar.kid == nk && sm.view.otar.keyset == ks && sm.view.otar.has_prev &&
			      sm.view.otar.prev_kid == act);
			CHECK(!otar_key_there(prev) && sv.otar_erase[0] == 0 && soak_wear() == w + 4u && soak_holds(osys, nk, r + 5000u));
			soak_check(osys, __LINE__);
			prev = act;
			act = nk;
			has_prev = true;
			continue;
		}
		// 45 minutes after the switch: the next key's store. It removes the old key in its own write of the sector;
		// under the old key's own ID it writes over it. A member the run reaches late gets it a minute before the
		// switch, 29 minutes after the overlap's end: the old key waited for it (OTAR_OWED_MS)
		const uint32_t at = kind == LATE ? 59u : 45u;
		soak_for((at - 31u) * min);
		settings_read(&sv);
		CHECK(soak_wear() == w + (kind == CUT_OVERLAP ? 1u : 0u) && (!has_prev || kind == CUT_OVERLAP ||
		      ((sv.otar.flags & OTAR_F_OWED) && otar_key_there(prev))));
		w = soak_wear();
		CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, nk, key, 32) && soak_wear() == w + 1u);
		CHECK(soak_holds(osys, nk, r) && (kind == SAME_ID || !has_prev || !otar_key_there(prev)));
		if (kind == CUT_STORE) {
			// The power goes before the mark is cleared and before the key is made the next one: the start finds
			// the mark, the key it names already gone, and writes nothing. The key comes again (a member asks
			// with its HELLO), stored under the same ID
			radio_aes_test_reset();
			settings_read(&sv);
			CHECK(sv.otar.flags & OTAR_F_OWED);
			radio_aes_start(sv.aes_mi_res);
			soak_for(5000);
			settings_read(&sv);
			CHECK(!(sv.otar.flags & OTAR_F_OWED) && soak_wear() == w + 1u && soak_holds(osys, nk, r));
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, nk, key, 32));
		}
		soak_req(RADIO_OTAR_NEXT, nk);
		soak_for(2000);
		settings_read(&sv);
		CHECK(sm.view.otar.has_next && sm.view.otar.next_kid == nk && !(sv.otar.flags & OTAR_F_OWED) &&
		      sv.otar_erase[0] == 0);
		CHECK(soak_wear() == w + (kind == CUT_STORE ? 2u : 1u));
		soak_check(osys, __LINE__);
		// On the hour: the switch
		soak_for((60u - at) * min - 3000u);
		soak_req(RADIO_OTAR_NOW, 0);
		ks = otar_ks_after(ks);
		soaked++;
		CHECK(sm.view.otar.kid == nk && sm.view.otar.keyset == ks && sm.view.otar.has_prev &&
		      sm.view.otar.prev_kid == act && soak_holds(osys, nk, r));
		if (kind == PLAIN || kind == LATE) {
			CHECK(soak_wear() == w + 1u);	// one write of the key area for this rekey
			plain++;
		}
		soak_check(osys, __LINE__);
		prev = act;
		act = nk;
		has_prev = true;
	}
	CHECK(soaked >= 620u && plain >= 350u && kinds[TWICE] >= 40u && kinds[SAME_ID] >= 30u && kinds[CUT_STORE] >= 20u &&
	      kinds[CUT_OVERLAP] >= 15u && kinds[LATE] >= 60u);
	if (failures != 0)
		printf("soak: %u rekeys, one write %u, twice %u, same ID %u, cut after the store %u, cut in the overlap %u, late %u, "
		       "ID rounds %u, keyset %u\n", soaked, plain, kinds[TWICE], kinds[SAME_ID], kinds[CUT_STORE],
		       kinds[CUT_OVERLAP], kinds[LATE], id_rounds, ks);
	CHECK(id_rounds >= 2u && ks < 1000u && ks >= 2u);	// the key IDs round more than twice, the keyset number over the top
}
// Whether the codeplug holds a traffic key record with key ID kid
static bool otar_key_there(uint8_t kid)
{
	for (uint8_t i = 0; i < kv_t3_n; i++)
		if (kv_t3[i].key >= CODEPLUG_KEY_TRAFFIC && kv_t3[i].key < 0x1D00u && kv_t3[i].len > CODEPLUG_TRAFFIC_HDR &&
		    kv_t3[i].v[2] == kid)
			return true;
	return false;
}
#endif
