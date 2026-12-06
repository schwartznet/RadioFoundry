// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR's sealed zones in zone sharing's buffer (core/dmr/zoneShareSvc.c with CONFIG_OTAR, docs/spec/otar.md 47.7), on
// zoneShareSvcTest's fake data service, whose own tests run first: a sealed ZONE reassembled and held, plain shares
// and other ZONEs kept out meanwhile and let in once it is freed, a plain transfer under way keeping a ZONE out until
// it goes stale (and the reverse), and a ZONE checked by the engine made the offer, within the offers' rules
#define main zone_share_upstream_main
#include "zoneShareSvcTest.c"
#undef main

static zsAsmResult_t sealedFragment(uint32_t src, uint8_t transfer, const uint8_t *rec, int length, int i,
				    uint16_t *whole)
{
	uint8_t msg[ZS_MSG_MAX];
	zsMessage_t m;
	int n = zsBuildFragment(transfer, rec, length, i, msg);

	CHECK(zsParseMessage(msg, n, &m));
	return zone_share_sealed_assemble(src, &m, whole);
}

static void testSealed(void)
{
	zone_share_stats_t st;
	zone_share_offer_t o;
	const uint8_t *r;
	uint16_t whole = 0;

	zone_share_init();
	zone_share_set_offers(ZS_OFFERS_ASK);
	tick(10);
	// A stand-in for a sealed ZONE: any octets (the engine checks them); two fragments
	int len = twoFragments(0x5151, "Sealed");
	static uint8_t zone[ZS_RECORD_MAX];
	memcpy(zone, record, (size_t)len);

	CHECK(sealedFragment(RADIO_A, 1, zone, len, 0, &whole) == ZS_ASM_TAKEN);
	// While it comes in, a plain share from another radio waits (busy), and another radio's ZONE too
	zone_share_get_stats(&st);
	uint32_t busy = st.rxBusy;
	deliver(RADIO_B, false, 5, record, len, 0);
	zone_share_get_stats(&st);
	CHECK(st.rxBusy == busy + 1);
	CHECK(sealedFragment(RADIO_B, 2, zone, len, 0, &whole) == ZS_ASM_BUSY);
	CHECK(sealedFragment(RADIO_A, 1, zone, len, 1, &whole) == ZS_ASM_DONE && whole == len);
	CHECK(memcmp(zone_share_sealed_buffer(), zone, (size_t)len) == 0);
	// Held for the engine: nothing else is taken, not even the same sender's next one, and no offer is made
	CHECK(sealedFragment(RADIO_A, 3, zone, len, 0, &whole) == ZS_ASM_BUSY);
	deliver(RADIO_B, false, 6, record, len, -1);
	CHECK(!zone_share_offer(NULL, NULL));
	tick(ZS_REASSEMBLY_MS + 1000);	// held: no time-out frees it
	deliver(RADIO_B, false, 7, record, len, -1);
	CHECK(!zone_share_offer(NULL, NULL) && memcmp(zone_share_sealed_buffer(), zone, (size_t)len) == 0);
	// Freed: plain shares come in again
	zone_share_sealed_done();
	deliver(RADIO_B, false, 8, record, len, -1);
	CHECK(zone_share_offer(&o, &r) && o.src == RADIO_B);
	// ... and while that offer waits, ZONEs wait too
	CHECK(sealedFragment(RADIO_A, 4, zone, len, 0, &whole) == ZS_ASM_BUSY);
	zone_share_offer_done(o.serial);

	// A plain transfer under way keeps a ZONE out until it goes stale, then the ZONE takes the buffer; a ZONE from the
	// same radio too (it doesn't start the plain one over)
	deliver(RADIO_B, false, 9, record, len, 0);
	CHECK(sealedFragment(RADIO_A, 5, zone, len, 0, &whole) == ZS_ASM_BUSY);
	CHECK(sealedFragment(RADIO_B, 5, zone, len, 0, &whole) == ZS_ASM_BUSY);
	tick(ZS_REASSEMBLY_MS + 100);
	CHECK(sealedFragment(RADIO_A, 5, zone, len, 0, &whole) == ZS_ASM_TAKEN);
	// ... and a ZONE left half done keeps plain shares out only as long: then a plain one comes in whole
	zone_share_get_stats(&st);
	busy = st.rxBusy;
	deliver(RADIO_B, false, 10, record, len, 0);
	zone_share_get_stats(&st);
	CHECK(st.rxBusy == busy + 1);
	tick(ZS_REASSEMBLY_MS + 100);
	deliver(RADIO_B, false, 11, record, len, -1);
	CHECK(zone_share_offer(&o, &r) && o.src == RADIO_B && memcmp(r, record, (size_t)len) == 0);
	zone_share_offer_done(o.serial);

	// A ZONE the engine opened: its record (after the ZONE's 12-octet head) made the offer, moved to the start
	int rec = makeRecord(0x7777, 3, "Net offer");
	static uint8_t sealed[ZS_RECORD_MAX];
	memset(sealed, 0xEE, 12);
	memcpy(&sealed[12], record, (size_t)rec);
	int total = 12 + rec + 8;
	for (int i = 0; i < zsFragmentCount(total); i++) {
		zsAsmResult_t a = sealedFragment(RADIO_A, 12, sealed, total, i, &whole);
		CHECK(a == (i + 1 < zsFragmentCount(total) ? ZS_ASM_TAKEN : ZS_ASM_DONE));
	}
	memcpy(zone_share_sealed_buffer(), sealed, (size_t)total);	// as the engine leaves it: opened in place
	int offers = events[DMR_DATA_EV_ZONE_OFFER];
	CHECK(zone_share_sealed_offer(RADIO_A, true, 12, (uint16_t)rec));
	CHECK(zone_share_offer(&o, &r) && o.src == RADIO_A && o.group && o.length == rec && memcmp(r, record, (size_t)rec) == 0);
	CHECK(events[DMR_DATA_EV_ZONE_OFFER] == offers + 1);
	zone_share_offer_done(o.serial);
	// Not a record: no offer, the buffer freed
	CHECK(sealedFragment(RADIO_A, 13, sealed, total, 0, &whole) != ZS_ASM_BUSY);
	for (int i = 1; i < zsFragmentCount(total); i++)
		(void)sealedFragment(RADIO_A, 13, sealed, total, i, &whole);
	CHECK(!zone_share_sealed_offer(RADIO_A, false, 0, (uint16_t)rec));
	CHECK(!zone_share_offer(NULL, NULL));
	deliver(RADIO_B, false, 14, record, rec, -1);
	CHECK(zone_share_offer(&o, NULL));
	zone_share_offer_done(o.serial);
	// Offers Off: no offer, freed
	zone_share_set_offers(ZS_OFFERS_OFF);
	for (int i = 0; i < zsFragmentCount(total); i++)
		(void)sealedFragment(RADIO_A, 15, sealed, total, i, &whole);
	memcpy(zone_share_sealed_buffer(), sealed, (size_t)total);
	CHECK(!zone_share_sealed_offer(RADIO_A, true, 12, (uint16_t)rec) && !zone_share_offer(NULL, NULL));
	CHECK(sealedFragment(RADIO_A, 16, sealed, total, 0, &whole) != ZS_ASM_BUSY);	// the buffer is free again
}

int main(void)
{
	airqInit();
	zone_share_init();
	tick(10);
	testOffers();
	testRateLimit();
	testSend();
	testDirectory();
	testSealed();
	printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "PASSED", checks, failures);
	return failures ? 1 : 0;
}
