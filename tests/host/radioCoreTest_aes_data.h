// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// AES data: without the key no data goes. Included by radioCoreTest.c in place, inside test_aes;
// not a header of its own

	// Without the key no data goes at all, encrypted or clear
	first = sim.air_count;
	dmrDataServiceSendIP(false, 9991234, DMR_DATA_IP_OURS, DMR_DATA_IP_OURS, DMR_IP_TTL_DEFAULT, DMR_IP_PROTO_UDP, l4a,
			     sizeof(l4a));
	run(3000);
	dh = 0;
	for (unsigned i = first; i < sim.air_count; i++)
		dh += sim.air[i].kind == DMR_BURST_DATA_HEADER;
	CHECK(dh == 0);
	run(30000);
	// ARC4 (spec 5.2): the tag names algorithm 0x21 and the key is a 5-octet record of that algorithm. The AES key of
	// the same ID doesn't serve it, nor does an ARC4 record of AES length; with the right one the PI header names ARC4
	uint8_t tag4[] = { CODEPLUG_KIND_DMR_AES, 2, (uint8_t)check, (uint8_t)(check >> 8), CODEPLUG_TAG_TX, 0x21, 0x63 };
	uint8_t arc4[CODEPLUG_TRAFFIC_HDR + 5] = { 2, 0x21, 0x63, 0, 0, 0xB4, 0x39, 0x02, 0xF7, 0x06 };
	uint8_t arc4_long[CODEPLUG_TRAFFIC_HDR + 32] = { 2, 0x21, 0x63, 0, 0, 0xB4, 0x39, 0x02, 0xF7, 0x06 };
	traffic[2] = 0x63;
	kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
	kv_t3_set(CODEPLUG_KEY_CH_TAG + 3, tag4, sizeof tag4);
	reload_channel();
	CHECK(sm.view.ch.aes_alg == 0x21 && sm.view.ch.aes_ref == 0x64);
	first = sim.air_count;
	req(RREQ_PTT, 1);
	CHECK(sm.view.tx_deny == TXDENY_AES_KEY && sim.air_count == first);
	req(RREQ_PTT, 0);
	kv_t3_set(CODEPLUG_KEY_TRAFFIC, arc4_long, sizeof arc4_long);
	reload_channel();
	first = sim.air_count;
	req(RREQ_PTT, 1);
	CHECK(sm.view.tx_deny == TXDENY_AES_KEY && sim.air_count == first);
	req(RREQ_PTT, 0);
	kv_t3_set(CODEPLUG_KEY_TRAFFIC, arc4, sizeof arc4);
	reload_channel();
	run(RADIO_POLL_MS + 5);
	first = sim.air_count;
	tx_once();
	air_lc(first, &l);
	CHECK(l.fid == 0x10 && l.svc == DMR_SVC_PRIVACY);
	pi = false;
	for (unsigned i = first; i < sim.air_count; i++)
		pi |= sim.air[i].kind == DMR_BURST_PI_HEADER && sim.air[i].payload[0] == 0x21 &&
		      sim.air[i].payload[2] == 0x63;
	CHECK(pi);
	// AES-128: algorithm 0x24 with a 16-octet record; the PI header names it
	uint8_t tag128[] = { CODEPLUG_KIND_DMR_AES, 2, (uint8_t)check, (uint8_t)(check >> 8), CODEPLUG_TAG_TX, 0x24, 0x62 };
	uint8_t aes128[CODEPLUG_TRAFFIC_HDR + 16] = { 2, 0x24, 0x62, 0, 0, 0x64, 0xEE, 0x89, 0x7F };
	kv_t3_set(CODEPLUG_KEY_TRAFFIC, aes128, sizeof aes128 - 1);	// one octet short: no key
	kv_t3_set(CODEPLUG_KEY_CH_TAG + 3, tag128, sizeof tag128);
	reload_channel();
	CHECK(sm.view.ch.aes_alg == 0x24 && sm.view.ch.aes_ref == 0x63);
	first = sim.air_count;
	req(RREQ_PTT, 1);
	CHECK(sm.view.tx_deny == TXDENY_AES_KEY && sim.air_count == first);
	req(RREQ_PTT, 0);
	kv_t3_set(CODEPLUG_KEY_TRAFFIC, aes128, sizeof aes128);
	reload_channel();
	run(RADIO_POLL_MS + 5);
	first = sim.air_count;
	tx_once();
	pi = false;
	for (unsigned i = first; i < sim.air_count; i++)
		pi |= sim.air[i].kind == DMR_BURST_PI_HEADER && sim.air[i].payload[0] == 0x24 &&
		      sim.air[i].payload[2] == 0x62;
	CHECK(pi);
