// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key fill's and group key fill's datagrams on the data service. Included by dmrDataServiceTest.c in place, inside main;
// not a header of its own

	// Key fill's datagrams go in the clear on a channel that encrypts data (13.5): no privacy header, not blocked, and
	// a radio without the channel's key takes them. Another port's still go encrypted
	static uint8_t kf[8 + 12];
	memset(kf, 0x5A, sizeof kf);
	kf[0] = kf[2] = (uint8_t)(DMR_UDP_PORT_KEY_FILL >> 8);
	kf[1] = kf[3] = (uint8_t)DMR_UDP_PORT_KEY_FILL;
	kf[4] = 0;
	kf[5] = sizeof kf;
	kf[6] = kf[7] = 0;
	reset();
	ch.privacy = encrypt;
	runMainTask(100);
	blocked = stats.txPrivacyBlocked;
	before = stats.txPrivacy;
	CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf,
					   DMR_IPS_UNCONFIRMED | DMR_IPS_SELF_PROTECTED));
	runMainTask(300);
	h = txHeader();
	CHECK(h != NULL && stats.txPrivacyBlocked == blocked && stats.txPrivacy == before);
	CHECK(h != NULL && (h + 1 >= &lastTx[lastTxCount] || h[1].dataType != DMR_TYPE_DATA_HEADER ||
			    (h[1].payload[0] & 0x0F) != 15));
	CHECK(dmrDataUdpClear(DMR_UDP_PORT_OTAR, DMR_UDP_PORT_OTAR) && !dmrDataUdpClear(DMR_UDP_PORT_KEY_FILL, DMR_UDP_PORT_OTAR) &&
	      !dmrDataUdpClear(4105, 4105));	// OTAR's go in the clear too; mixed ports don't
	heard = packetsHeard;
	rxBursts(lastTx, lastTxCount);	// as a radio with this channel heard it: clear, so passed on
	// The same port from anyone else (a host through the gateway: no DMR_IPS_SELF_PROTECTED): encrypted
	runMainTask(2000);
	before = stats.txPrivacy;
	CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf, DMR_IPS_UNCONFIRMED));
	runMainTask(300);
	CHECK(stats.txPrivacy == before + 1);
	kf[1] = kf[3] = 0x09;		// port 4105 (no key fill, no OTAR): encrypted as before
	runMainTask(2000);
	before = stats.txPrivacy;
	CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf, DMR_IPS_UNCONFIRMED));
	runMainTask(300);
	CHECK(stats.txPrivacy == before + 1);
	h = txHeader();
	CHECK(h != NULL && h[1].dataType == DMR_TYPE_DATA_HEADER && (h[1].payload[0] & 0x0F) == 15);
	// The channel's key gone (found on air: a net control whose key was overwritten could send no OTAR at all): only
	// the clear self-protected packets go, so it can be given the key again; anything else waits for the key
	static const dmrDataPrivacy_t noKey = { .mode = DMR_DATA_PRIVACY_BLOCK };
	reset();
	ch.privacy = noKey;
	ch.canTransmit = false;
	ch.canSendClear = true;
	runMainTask(2000);
	CHECK(!dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf, DMR_IPS_UNCONFIRMED));
	CHECK(!dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf,
					    DMR_IPS_UNCONFIRMED | DMR_IPS_SELF_PROTECTED));	// port 4105: not a clear service
	kf[1] = kf[3] = (uint8_t)DMR_UDP_PORT_OTAR;
	blocked = stats.txPrivacyBlocked;
	uint32_t lists = stats.txLists, gaveUp = stats.txGaveUp;
	lastTxCount = 0;
	CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf,
					   DMR_IPS_UNCONFIRMED | DMR_IPS_SELF_PROTECTED));
	runMainTask(300);
	h = txHeader();
	// It goes out, not only into the queue (found on air: the start held it back until it was given up)
	CHECK(h != NULL && stats.txLists == lists + 1 && stats.txGaveUp == gaveUp);
	CHECK(stats.txPrivacyBlocked == blocked);
	// A confirmed OTAR packet heard there (key fill's are the same): its link response goes, or the sender tries
	// again and again and reports it failed
	runMainTask(2000);
	lists = stats.txLists;
	lastTxCount = 0;
	{
		static const uint8_t body[] = { 1, 2, 3, 4 };
		dmrBurst_t in[DMR_DATA_MAX_BURSTS];
		int n = dmrDataBuildUDP(false, OUR_ID, RADIO_B, DMR_UDP_PORT_OTAR, DMR_UDP_PORT_OTAR, body, sizeof body,
					DMR_TYPE_RATE_1_2, 0, in, DMR_DATA_MAX_BURSTS);
		dmrDataRxResult_t r = DMR_DATA_RX_NONE;
		dmrDataRxReset();
		for (int i = 0; (i < n) && (r != DMR_DATA_RX_PACKET); i++)
			r = dmrDataRxBurst(&in[i]);
		CHECK(r == DMR_DATA_RX_PACKET);
		dmrDataPacket_t pk = dmrDataRxPacket;
		pk.dpf = DMR_DPF_CONFIRMED;
		pk.responseRequested = true;
		pk.sendSeq = 0;
		millis += 60;
		now = millis;
		handlePacket(&pk);
		dmrDataRxReset();
	}
	runMainTask(300);
	h = txHeader();
	CHECK(h != NULL && (h->payload[0] & 0x0F) == DMR_DPF_RESPONSE);
	CHECK(stats.txLists == lists + 1 && stats.txGaveUp == gaveUp);
	runMainTask(2000);
	ch.canSendClear = false;	// not even that without a channel to send on
	runMainTask(2000);
	CHECK(!dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf,
					    DMR_IPS_UNCONFIRMED | DMR_IPS_SELF_PROTECTED));
	ch.canTransmit = true;
	ch.privacy = encrypt;
	runMainTask(2000);
	// A confirmed OTAR packet there: the receiver's link ACK (always clear) ends it, not counted as a clear drop
	uint32_t cd = stats.rxClearDropped;
	CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, kf, sizeof kf,
					   DMR_IPS_CONFIRMED | DMR_IPS_SELF_PROTECTED));
	runMainTask(300);
	h = txHeader();
	CHECK(h != NULL && (h->payload[0] & 0x0F) == DMR_DPF_CONFIRMED);
	if (h != NULL)
	{
		respond(RADIO_A, (h->payload[1] >> 4) & 0x0F, DMR_RESPONSE_ACK((h->payload[9] >> 4) & 7), NULL);
	}
	CHECK(!dmrDataServiceIpBusy() && dmrDataServiceIpResult() == DMR_REQ_OK);
	CHECK(stats.rxClearDropped == cd);
	runMainTask(2000);
	// A clear text on a channel that encrypts data: anyone could have sent it, so it is dropped (13.5)
	heard = packetsHeard;
	uint32_t clear_dropped = stats.rxClearDropped;
	dmrDataSetPrivacy(&clear);
	count = dmrDataBuildTMS(false, OUR_ID, RADIO_B, "forged", 3, true, DMR_TYPE_RATE_1_2, 1, bursts, DMR_DATA_MAX_BURSTS);
	dmrDataSetPrivacy(&encrypt);
	rxBursts(bursts, count);
	CHECK(packetsHeard == heard && stats.rxClearDropped == clear_dropped + 1);
#if CONFIG_DMR_AES
	// Encrypted only (#1159): a clear text to us is dropped as if not heard. With the switch off (digital monitor)
	// the same text is taken
	dmrDataPrivacy_t encOnly = block;
	encOnly.rxClearDrop = true;
	reset();
	ch.privacy = encOnly;
	runMainTask(100);
	heard = packetsHeard;
	dropped = stats.rxClearDropped;
	count = dmrDataBuildTMS(false, OUR_ID, RADIO_B, "in the clear", 3, true, DMR_TYPE_RATE_1_2, 1, bursts, DMR_DATA_MAX_BURSTS);
	CHECK(count > 0);
	rxBursts(bursts, count);
	runMainTask(500);
	CHECK((packetsHeard == heard) && (stats.rxClearDropped == dropped + 1));
	ch.privacy = block;
	runMainTask(100);
	count = dmrDataBuildTMS(false, OUR_ID, RADIO_B, "in the clear", 4, true, DMR_TYPE_RATE_1_2, 1, bursts, DMR_DATA_MAX_BURSTS);
	rxBursts(bursts, count);
	runMainTask(500);
	CHECK((packetsHeard == heard + 1) && (stats.rxClearDropped == dropped + 1));
	// Encrypted only with the key (data encrypted, 13.4): a clear text is dropped and not acknowledged (as not heard),
	// where a plain AES channel acknowledges it. OTAR's clear packets (13.5) and link responses are still taken
	dmrDataPrivacy_t encOnlyKey = encrypt;
	encOnlyKey.rxClearDrop = true;
	reset();
	ch.privacy = encOnlyKey;
	runMainTask(2000);
	heard = packetsHeard;
	dropped = stats.rxClearDropped;
	dmrDataSetPrivacy(&clear);
	count = dmrDataBuildTMS(false, OUR_ID, RADIO_B, "in the clear", 5, true, DMR_TYPE_RATE_1_2, 1, bursts, DMR_DATA_MAX_BURSTS);
	dmrDataSetPrivacy(&encOnlyKey);
	lastTxCount = 0;
	rxBursts(bursts, count);
	runMainTask(500);
	CHECK((packetsHeard == heard) && (stats.rxClearDropped == dropped + 1) && (lastTxCount == 0));
	{
		static const uint8_t body[] = { 1, 2, 3, 4 };
		dmrDataSetPrivacy(&clear);
		count = dmrDataBuildUDP(false, OUR_ID, RADIO_B, DMR_UDP_PORT_OTAR, DMR_UDP_PORT_OTAR, body, sizeof body,
					DMR_TYPE_RATE_1_2, 0, bursts, DMR_DATA_MAX_BURSTS);
		dmrDataSetPrivacy(&encOnlyKey);
		CHECK(count > 0);
		rxBursts(bursts, count);
		runMainTask(500);
		CHECK((packetsHeard == heard + 1) && (stats.rxClearDropped == dropped + 1));
		dmrDataSetPrivacy(&clear);
		count = dmrDataBuildUDP(false, OUR_ID, RADIO_B, DMR_UDP_PORT_KEY_FILL, DMR_UDP_PORT_KEY_FILL, body,
					sizeof body, DMR_TYPE_RATE_1_2, 0, bursts, DMR_DATA_MAX_BURSTS);
		dmrDataSetPrivacy(&encOnlyKey);
		rxBursts(bursts, count);
		runMainTask(500);
		CHECK((packetsHeard == heard + 2) && (stats.rxClearDropped == dropped + 1));
	}
	// Our confirmed OTAR packet: the receiver's link ACK (clear) ends it
	{
		static uint8_t ot[8 + 12];
		memset(ot, 0x5A, sizeof ot);
		ot[0] = ot[2] = (uint8_t)(DMR_UDP_PORT_OTAR >> 8);
		ot[1] = ot[3] = (uint8_t)DMR_UDP_PORT_OTAR;
		ot[4] = 0;
		ot[5] = sizeof ot;
		ot[6] = ot[7] = 0;
		runMainTask(2000);
		CHECK(dmrDataServiceSendIPDelivery(false, RADIO_A, DMR_IP_PROTO_UDP, ot, sizeof ot,
						   DMR_IPS_CONFIRMED | DMR_IPS_SELF_PROTECTED));
		runMainTask(300);
		const dmrBurst_t *oh = txHeader();
		CHECK(oh != NULL && (oh->payload[0] & 0x0F) == DMR_DPF_CONFIRMED);
		if (oh != NULL)
		{
			respond(RADIO_A, (oh->payload[1] >> 4) & 0x0F, DMR_RESPONSE_ACK((oh->payload[9] >> 4) & 7), NULL);
		}
		CHECK(!dmrDataServiceIpBusy() && dmrDataServiceIpResult() == DMR_REQ_OK);
		CHECK(stats.rxClearDropped == dropped + 1);
	}
#endif
