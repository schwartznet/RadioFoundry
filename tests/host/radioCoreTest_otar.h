// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR keysets on the radio core (otar.md 8). Included by radioCoreTest.c in place, inside test_aes;
// not a header of its own

#if CONFIG_OTAR
	{
		// OTAR keysets (otar.md 8): the system managed with key 0 in use, key 5 next. Before the changeover our overs
		// carry key 0; after it key 5, and key 0 is still heard through the overlap; after the overlap key 0 is erased
		uint8_t traffic5[sizeof traffic];
		memcpy(traffic5, traffic, sizeof traffic);
		traffic5[2] = 5;
		traffic5[CODEPLUG_TRAFFIC_HDR] ^= 0x5A;
		kv_t3_set(CODEPLUG_KEY_TRAFFIC + 1, traffic5, sizeof traffic5);
		radio_req_t o = { RREQ_OTAR, RADIO_OTAR_START, 0 };
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.on && sm.view.otar.has_kid && sm.view.otar.kid == 0 && sm.view.otar.keyset == 1);
		uint8_t kid = 0xFF;
		first = sim.air_count;
		tx_once();
		for (unsigned i = first; i < sim.air_count; i++)
			if (sim.air[i].kind == DMR_BURST_PI_HEADER)
				kid = sim.air[i].payload[2];
		CHECK(kid == 0);
		// Next: key 5 by hand. A key ID the system doesn't hold is the UI's to refuse; the radio holds what it's told
		o.arg = RADIO_OTAR_NEXT;
		o.arg2 = 5;
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.has_next && sm.view.otar.next_kid == 5 && sm.view.otar.changeover == 0);
		kid = 0xFF;
		first = sim.air_count;
		tx_once();
		for (unsigned i = first; i < sim.air_count; i++)
			if (sim.air[i].kind == DMR_BURST_PI_HEADER)
				kid = sim.air[i].payload[2];
		CHECK(kid == 0);	// the next key isn't used to send before the changeover
		// The changeover by hand while transmitting: held until the over ends, then made (a net control's last
		// CHANGEOVER copy is still going out when it asks)
		req(RREQ_PTT, 1);
		run(200);
		o.arg = RADIO_OTAR_NOW;
		o.arg2 = 0;
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.has_next && sm.view.otar.kid == 0);
		req(RREQ_PTT, 0);
		run(1000);
		CHECK(!sm.view.otar.has_next && sm.view.otar.kid == 5 && sm.view.otar.keyset == 2);
		CHECK(sm.view.otar.has_prev && sm.view.otar.prev_kid == 0);
		kid = 0xFF;
		first = sim.air_count;
		tx_once();
		for (unsigned i = first; i < sim.air_count; i++)
			if (sim.air[i].kind == DMR_BURST_PI_HEADER)
				kid = sim.air[i].payload[2];
		CHECK(kid == 5);
		// Saved in the settings record: a restart keeps keyset 2 with key 5
		settings_read(&sv);
		CHECK(sv.otar.system == 3 && sv.otar.ks_active == 2 && sv.otar.kid_active[0] == 5 &&
		      (sv.otar.flags & OTAR_F_PREV));
		// The overlap ends: key 0 dropped, key 5 kept. Key 0 is keyset 1's, the channel's own key loaded by hand (no
		// OTAR mark): it stays the user's (otar.md 39). Until 2026-11-29 it was erased here, an hour after a join's
		// first catch-up
		CHECK(traffic[4] == 0);
		poll_for(OTAR_GRACE_MS + 1000u);
		CHECK(!sm.view.otar.has_prev);
		for (int i = 0; i < 4; i++) {
			storage_job_poll();
			poll_for(200);
		}
		bool k0 = false, k5 = false;
		for (uint8_t i = 0; i < kv_t3_n; i++) {
			k0 = k0 || (kv_t3[i].key >= CODEPLUG_KEY_TRAFFIC && kv_t3[i].v[2] == 0 && kv_t3[i].key < 0x1D00u);
			k5 = k5 || (kv_t3[i].key >= CODEPLUG_KEY_TRAFFIC && kv_t3[i].v[2] == 5 && kv_t3[i].key < 0x1D00u);
		}
		CHECK(k0 && k5);
		settings_read(&sv);
		CHECK(!(sv.otar.flags & (OTAR_F_PREV | OTAR_F_OWED)) && sv.otar_erase[0] == 0);
		// From here every key is OTAR's (marked), as a net's keys after the first: erased once no keyset names it
		traffic[4] = CODEPLUG_TRAFFIC_F_OTAR;
		traffic5[4] = CODEPLUG_TRAFFIC_F_OTAR;
		kv_t3_set(CODEPLUG_KEY_TRAFFIC + 1, traffic5, sizeof traffic5);
		// By the clock: key 0 again next, due a minute from a hand-set time; not before, then at it
		kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
		o.arg = RADIO_OTAR_CLOCK;
		o.arg2 = 1795442700u;	// 2026-11-23 14:05 UTC
		radio_sm_request(&sm, &o, now);
		o.arg = RADIO_OTAR_NEXT;
		o.arg2 = 0u | (60u << 8);	// key 0, in 60 minutes
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.has_next && sm.view.otar.by_clock &&
		      sm.view.otar.changeover == otar_minutes(1795442700LL) + 60u);
		poll_for(59u * 60u * 1000u);
		CHECK(sm.view.otar.kid == 5 && sm.view.otar.has_next);
		poll_for(2u * 60u * 1000u);
		CHECK(sm.view.otar.kid == 0 && !sm.view.otar.has_next && sm.view.otar.keyset == 3);
		// A withdrawn next keyset (otar.md 7.9): its key erased even while the overlap's erase is still running, the
		// pending erase saved over a restart, and a replaced next keyset's old key erased too
		{
			uint8_t traffic7[sizeof traffic], traffic8[sizeof traffic];
			memcpy(traffic7, traffic, sizeof traffic);
			traffic7[2] = 7;
			traffic7[CODEPLUG_TRAFFIC_HDR] ^= 0x77;
			memcpy(traffic8, traffic, sizeof traffic);
			traffic8[2] = 8;
			traffic8[CODEPLUG_TRAFFIC_HDR] ^= 0x88;
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 2, traffic7, sizeof traffic7);
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 7;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.has_next && sm.view.otar.next_kid == 7 && sm.view.otar.has_prev);
			poll_for(OTAR_GRACE_MS + 1000u);	// the overlap ends: key 5's erase posted, not run yet
			CHECK(!sm.view.otar.has_prev);
			o.arg = RADIO_OTAR_DROP_NEXT;
			o.arg2 = 7;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(!sm.view.otar.has_next);
			settings_read(&sv);
			// saved until erased, with its system (the mark: the system + 2)
			CHECK(sv.otar_erase[0] == sv.otar.system + 1u && sv.otar_erase[1] == 7);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			bool w5 = false, k7 = false, w0 = false;
			for (uint8_t i = 0; i < kv_t3_n; i++) {
				if (kv_t3[i].key < CODEPLUG_KEY_TRAFFIC || kv_t3[i].key >= 0x1D00u || kv_t3[i].len <= CODEPLUG_TRAFFIC_HDR)
					continue;
				w0 = w0 || kv_t3[i].v[2] == 0;
				w5 = w5 || kv_t3[i].v[2] == 5;
				k7 = k7 || kv_t3[i].v[2] == 7;
			}
			CHECK(w0 && !w5 && !k7);
			settings_read(&sv);
			CHECK(sv.otar_erase[0] == 0);
			// Next key 7 again, replaced by key 8 under the same keyset: key 7 erased, key 8 kept
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 2, traffic7, sizeof traffic7);
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 7;
			radio_sm_request(&sm, &o, now);
			run(50);
			// (key 8 stored as it is named: an OTAR key no keyset names is swept, otar.md 39)
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 3, traffic8, sizeof traffic8);
			o.arg = RADIO_OTAR_NEXT_AT;
			o.arg2 = 8;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.has_next && sm.view.otar.next_kid == 8);
			for (int i = 0; i < 3; i++) {
				storage_job_poll();
				poll_for(200);
			}
			bool k8 = false;
			k7 = false;
			for (uint8_t i = 0; i < kv_t3_n; i++) {
				if (kv_t3[i].key < CODEPLUG_KEY_TRAFFIC || kv_t3[i].key >= 0x1D00u || kv_t3[i].len <= CODEPLUG_TRAFFIC_HDR)
					continue;
				k7 = k7 || kv_t3[i].v[2] == 7;
				k8 = k8 || kv_t3[i].v[2] == 8;
			}
			CHECK(!k7 && k8);
			// The review of 2026-11-28 (otar.md 32). A call heard under the next keyset's key is counted, once; one
			// under the active key isn't
			uint16_t nh = sm.view.otar.next_heard;
			CHECK(hear_pi_call(9994011, 8, 0x0A0A0A01u) == 0);
			run(50);
			CHECK(sm.view.otar.next_heard == (uint16_t)(nh + 1u));
			CHECK(hear_pi_call(9994012, 0, 0x0A0A0A02u) == 0);
			run(50);
			CHECK(sm.view.otar.next_heard == (uint16_t)(nh + 1u));
			// The overlap ends while the job slot holds another write: the previous keyset's key is erased once the
			// slot is free (it stayed for good)
			o.arg = RADIO_OTAR_NOW;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 8 && sm.view.otar.has_prev && sm.view.otar.prev_kid == 0);
			CHECK(storage_job_post(idle_job, NULL));
			poll_for(OTAR_GRACE_MS + 1000u);
			CHECK(!sm.view.otar.has_prev);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			CHECK(!otar_key_there(0) && otar_key_there(8));
			// A changeover while an erase still waits to run, an older previous keyset in its overlap: that keyset's
			// key is erased too (its key ID was overwritten before the erase)
			kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 1, traffic5, sizeof traffic5);
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 2, traffic7, sizeof traffic7);
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 7;
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_NOW;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 7 && sm.view.otar.has_prev && sm.view.otar.prev_kid == 8);
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 5;
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_DROP_NEXT;
			radio_sm_request(&sm, &o, now);
			poll_for(200);
			CHECK(storage_job_busy());	// key 5's erase posted, not run
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_NOW;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 0 && sm.view.otar.has_prev && sm.view.otar.prev_kid == 7);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			CHECK(!otar_key_there(8) && !otar_key_there(5) && otar_key_there(7) && otar_key_there(0));
			// Requests are made in the order asked: one that comes after the over, before the held ones are made,
			// goes behind them (a DROP_NEXT made before the NEXT it follows found nothing to drop)
			radio_aes_otar_defer(RADIO_OTAR_NEXT, 5);
			CHECK(!radio_aes_otar_request(RADIO_OTAR_DROP_NEXT, 5, &sm.view.ch, now));
			poll_for(200);
			CHECK(!sm.view.otar.has_next);
			// A request held twice takes one place; one that finds no room is counted
			uint8_t lost = sm.view.otar.defer_lost;
			for (int i = 0; i < 6; i++)
				radio_aes_otar_defer(RADIO_OTAR_DROP_NEXT, 99);
			for (uint32_t k = 0; k < 4; k++)
				radio_aes_otar_defer(RADIO_OTAR_DROP_NEXT, 100u + k);
			poll_for(200);
			CHECK(sm.view.otar.defer_lost == (uint8_t)(lost + 1u));
			// As it was for what follows: the overlap over, keys 0 and 8 held
			poll_for(OTAR_GRACE_MS + 1000u);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			CHECK(!otar_key_there(7));
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 3, traffic8, sizeof traffic8);
			o.arg = RADIO_OTAR_CLEAR_NEXT;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			// The net's active key taken under a next keyset (otar.md 7.1, OTAR_RESET_KEEP_NEXT): a member that was
			// behind while it held the key of an open run. Key 7 becomes the active keyset under its number; the
			// next keyset (key 8, two numbers on, its changeover by the clock) stays; the key it had (0) is erased
			uint16_t ks = sm.view.otar.keyset;
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 2, traffic7, sizeof traffic7);
			o.arg = RADIO_OTAR_NEXT_AT;
			o.arg2 = 8u | ((sm.view.otar.now_min + 5000u) << 8);
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_NEXT_KS;
			o.arg2 = ks + 3u;
			radio_sm_request(&sm, &o, now);
			run(50);
			uint32_t at = sm.view.otar.changeover;
			CHECK(sm.view.otar.has_next && sm.view.otar.next_kid == 8 && sm.view.otar.next_keyset == ks + 3u && at != 0);
			o.arg = RADIO_OTAR_RESET;
			o.arg2 = 7u | ((uint32_t)(ks + 1u) << 8) | OTAR_RESET_KEEP_NEXT;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 7 && sm.view.otar.keyset == ks + 1u && sm.view.otar.has_next &&
			      sm.view.otar.next_kid == 8 && sm.view.otar.next_keyset == ks + 3u && sm.view.otar.changeover == at &&
			      sm.view.otar.by_clock && !sm.view.otar.has_prev);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			CHECK(!otar_key_there(0) && otar_key_there(7) && otar_key_there(8));
			// ... never back to a number below the active one (the request can come after a changeover)
			o.arg2 = 8u | ((uint32_t)ks << 8) | OTAR_RESET_KEEP_NEXT;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 7 && sm.view.otar.keyset == ks + 1u && sm.view.otar.has_next);
			// Keyset numbers go round (otar.md 36): after 65535 comes 2, and newer is by the way round. On 65534
			// the next keyset opens as 65535; the net's number for it, 2, is newer and is taken, 65533 is not
			o.arg = RADIO_OTAR_RESET;
			o.arg2 = 7u | (65534u << 8);
			radio_sm_request(&sm, &o, now);
			run(50);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 3, traffic8, sizeof traffic8);	// erased by the reset: back
			CHECK(sm.view.otar.kid == 7 && sm.view.otar.keyset == 65534u && !sm.view.otar.has_next);
			o.arg = RADIO_OTAR_NEXT_AT;
			o.arg2 = 8u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.has_next && sm.view.otar.next_keyset == 65535u);
			o.arg = RADIO_OTAR_NEXT_KS;
			o.arg2 = 65533u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.next_keyset == 65535u);
			o.arg2 = 2u | (3u << OTAR_NEXT_KS_BY_SHIFT);
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.next_keyset == 2u);
			// ... with the rank of the backup net control that sent the key (3), saved with the keyset; the
			// authority's key after it (rank 0) clears it; and it goes with the next keyset
			settings_read(&sv);
			CHECK((sv.otar.flags & OTAR_F_BY_MASK) == (3u << OTAR_F_BY_SHIFT) && (sv.otar.flags & OTAR_F_NEXT));
			o.arg2 = 2u;
			radio_sm_request(&sm, &o, now);
			run(50);
			settings_read(&sv);
			CHECK((sv.otar.flags & OTAR_F_BY_MASK) == 0 && sm.view.otar.next_keyset == 2u);
			o.arg2 = 2u | (4u << OTAR_NEXT_KS_BY_SHIFT);
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_CLEAR_NEXT;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			settings_read(&sv);
			CHECK((sv.otar.flags & (OTAR_F_BY_MASK | OTAR_F_NEXT)) == 0);
			o.arg = RADIO_OTAR_NEXT_AT;
			o.arg2 = 8u;
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_NEXT_KS;
			o.arg2 = 2u | (4u << OTAR_NEXT_KS_BY_SHIFT);
			radio_sm_request(&sm, &o, now);
			run(50);
			settings_read(&sv);
			CHECK((sv.otar.flags & OTAR_F_BY_MASK) == (4u << OTAR_F_BY_SHIFT) && sm.view.otar.next_keyset == 2u);
			// The net's active key under 65535, taken between the two: the next keyset, 2, stays
			o.arg = RADIO_OTAR_RESET;
			o.arg2 = 7u | (65535u << 8) | OTAR_RESET_KEEP_NEXT;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 7 && sm.view.otar.keyset == 65535u && sm.view.otar.has_next &&
			      sm.view.otar.next_kid == 8 && sm.view.otar.next_keyset == 2u);
			// Changed over to keyset 2: nothing takes the radio back to 65535, which is older now
			o.arg = RADIO_OTAR_NOW;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 8 && sm.view.otar.keyset == 2u);
			o.arg = RADIO_OTAR_RESET;
			o.arg2 = 7u | (65535u << 8) | OTAR_RESET_KEEP_NEXT;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 8 && sm.view.otar.keyset == 2u);
			// Without the flag, as before: the keysets start again from the key named and every other key goes
			kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
			o.arg2 = 0u | ((uint32_t)(ks + 2u) << 8);
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.kid == 0 && sm.view.otar.keyset == ks + 2u && !sm.view.otar.has_next);
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			CHECK(otar_key_there(0) && !otar_key_there(7) && !otar_key_there(8));
			{
				// otar.md 37: in a net the old key's erase waits for the next key's store, which removes it in the
				// same rewrite of the sector (one rewrite per rekey, not two). Until then it is saved as owed
				const uint8_t *kb = &traffic7[CODEPLUG_TRAFFIC_HDR];
				const uint8_t osys = traffic[0];
				CHECK(sm.view.otar.system == osys);
				settings_t *stn = settings_begin();
				stn->otar_net.flags = OTAR_NET_IN;
				settings_end(0);
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 5, kb, 32));
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 5;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				CHECK(sm.view.otar.kid == 5 && sm.view.otar.has_prev && sm.view.otar.prev_kid == 0);
				poll_for(OTAR_GRACE_MS + 1000u);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();
					poll_for(200);
				}
				CHECK(!sm.view.otar.has_prev && otar_key_there(0));	// no longer heard, not yet erased
				settings_read(&sv);
				CHECK((sv.otar.flags & OTAR_F_OWED) && !(sv.otar.flags & OTAR_F_PREV) && sv.otar.kid_prev[0] == 0);
				unsigned w = kv_writes;
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 7, kb, 32));	// the next key's store
				CHECK(kv_writes == w + 1u && !otar_key_there(0) && otar_key_there(5) && otar_key_there(7));
				poll_for(200);
				storage_job_poll();
				settings_read(&sv);
				CHECK(!(sv.otar.flags & OTAR_F_OWED) && kv_writes == w + 1u);
				// No key within OTAR_OWED_MS of the overlap's end: the old key is erased alone, not before
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 7;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				poll_for(OTAR_GRACE_MS + 1000u);
				poll_for(OTAR_OWED_MS - 60000u);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();
					poll_for(200);
				}
				CHECK(sm.view.otar.kid == 7 && otar_key_there(5));
				poll_for(120000u);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();
					poll_for(200);
				}
				settings_read(&sv);
				CHECK(!otar_key_there(5) && otar_key_there(7) && !(sv.otar.flags & OTAR_F_OWED));
				// A key stored for another system doesn't remove it, and leaving the net erases it at once
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 9, kb, 32));
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 9;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				poll_for(OTAR_GRACE_MS + 1000u);
				CHECK(codeplug_traffic_key_set((uint8_t)(osys + 1u), DMR_AES_ALG_AES256, 1, kb, 32));
				poll_for(200);
				settings_read(&sv);
				CHECK(otar_key_there(7) && (sv.otar.flags & OTAR_F_OWED));
				stn = settings_begin();
				stn->otar_net.flags = 0;
				settings_end(0);
				for (int i = 0; i < 4; i++) {
					poll_for(200);
					storage_job_poll();
				}
				settings_read(&sv);
				CHECK(!otar_key_there(7) && otar_key_there(9) && !(sv.otar.flags & OTAR_F_OWED));
				CHECK(codeplug_traffic_key_remove((uint8_t)(osys + 1u), DMR_AES_ALG_AES256, 1));
				// A power cut while the erase is owed: the mark is in the settings, and the start erases the key
				stn = settings_begin();
				stn->otar_net.flags = OTAR_NET_IN;
				settings_end(0);
				kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				radio_sm_request(&sm, &o, now);
				run(50);
				poll_for(OTAR_GRACE_MS + 1000u);
				settings_read(&sv);
				CHECK(sm.view.otar.kid == 0 && otar_key_there(9) && (sv.otar.flags & OTAR_F_OWED));
				radio_aes_start(sv.aes_mi_res);
				for (int i = 0; i < 4; i++) {
					poll_for(200);
					storage_job_poll();
					CHECK(settings_flush());	// (the MI positions reserved again for the overs after this)
				}
				settings_read(&sv);
				CHECK(!otar_key_there(9) && otar_key_there(0) && !(sv.otar.flags & OTAR_F_OWED));
				// otar.md 38: a changeover inside the previous keyset's overlap. The record forgets that keyset's
				// key (the new previous keyset takes its place), so the saved erase mark names it, with its system,
				// until the erase ran. A power cut between the two (the job slot is taken here: nothing was erased,
				// and the queue is gone with the RAM): the start erases it. Until 2026-11-29 nothing named it
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 50, kb, 32));
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 51, kb, 32));
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 50;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				CHECK(sm.view.otar.kid == 50 && sm.view.otar.has_prev && sm.view.otar.prev_kid == 0);
				CHECK(storage_job_post(idle_job, NULL));
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 51;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				poll_for(400);
				settings_read(&sv);
				CHECK(sm.view.otar.kid == 51 && otar_key_there(0) && sv.otar.kid_prev[0] == 50);
				CHECK(sv.otar_erase[0] == osys + 2u && sv.otar_erase[1] == 0);
				radio_aes_test_reset();
				storage_job_poll();
				radio_aes_start(sv.aes_mi_res);
				for (int i = 0; i < 4; i++) {
					poll_for(200);
					storage_job_poll();
					CHECK(settings_flush());
				}
				settings_read(&sv);
				// (key 50 goes too: a previous keyset held over a restart is dropped at the first poll)
				CHECK(!otar_key_there(0) && !otar_key_there(50) && otar_key_there(51) && sv.otar_erase[0] == 0);
				// The same for a key owed an erase when key updates are turned off, started again or reset: the
				// keysets forget it at once, the mark names it until it is erased, over a power cut too. Turned
				// off, the start has no keysets to tell the system from: the mark's
				uint8_t was = 51;
				for (uint8_t op = 0; op < 3; op++) {
					uint8_t nk = (uint8_t)(60u + op);
					CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, nk, kb, 32));
					o.arg = RADIO_OTAR_NEXT;
					o.arg2 = nk;
					radio_sm_request(&sm, &o, now);
					o.arg = RADIO_OTAR_NOW;
					o.arg2 = 0;
					radio_sm_request(&sm, &o, now);
					run(50);
					poll_for(OTAR_GRACE_MS + 1000u);
					settings_read(&sv);
					CHECK(sm.view.otar.kid == nk && otar_key_there(was) && (sv.otar.flags & OTAR_F_OWED));
					CHECK(storage_job_post(idle_job, NULL));
					o.arg = op == 0 ? RADIO_OTAR_STOP : op == 1 ? RADIO_OTAR_START : RADIO_OTAR_RESET;
					o.arg2 = op == 2 ? nk | ((uint32_t)(sm.view.otar.keyset + 1u) << 8) : nk;
					radio_sm_request(&sm, &o, now);
					run(50);
					poll_for(400);
					settings_read(&sv);
					CHECK(sm.view.otar.on == (op != 0) && !(sv.otar.flags & OTAR_F_OWED) && sv.otar.kid_prev[0] == 0);
					CHECK(otar_key_there(was) && sv.otar_erase[0] == osys + 2u && sv.otar_erase[1] == was);
					radio_aes_test_reset();
					storage_job_poll();
					radio_aes_start(sv.aes_mi_res);
					for (int i = 0; i < 4; i++) {
						poll_for(200);
						storage_job_poll();
						CHECK(settings_flush());
					}
					settings_read(&sv);
					CHECK(!otar_key_there(was) && otar_key_there(nk) && sv.otar_erase[0] == 0);
					if (op == 0) {
						o.arg = RADIO_OTAR_START;
						o.arg2 = nk;
						radio_sm_request(&sm, &o, now);
						run(50);
					}
					CHECK(sm.view.otar.on && sm.view.otar.kid == nk);
					was = nk;
				}
				// As it was: key 0 the active one, alone
				kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
				o.arg = RADIO_OTAR_RESET;
				o.arg2 = 0u | ((uint32_t)(sm.view.otar.keyset + 1u) << 8);
				radio_sm_request(&sm, &o, now);
				run(50);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();
					poll_for(200);
				}
				CHECK(sm.view.otar.kid == 0 && otar_key_there(0) && !otar_key_there(62));
				// A key every hour for years through this file's keysets and erases (otar_soak), then as it was:
				// the key store as before, key 0 the active one, alone
				{
					uint8_t kn = kv_t3_n;
					memcpy(kv_soak, kv_t3, sizeof kv_t3);
					otar_soak(osys);
					memcpy(kv_t3, kv_soak, sizeof kv_t3);
					kv_t3_n = kn;
					kv_serial++;
					o.arg = RADIO_OTAR_RESET;
					o.arg2 = 0u | (7u << 8);
					radio_sm_request(&sm, &o, now);
					run(50);
					for (int i = 0; i < 4; i++) {
						storage_job_poll();
						poll_for(200);
					}
					for (int i = 0; i < 4; i++) {
						poll_for(200);
						CHECK(settings_flush());	// (the MI positions reserved again after the soak's power cuts)
					}
					settings_read(&sv);
					CHECK(sm.view.otar.kid == 0 && sm.view.otar.keyset == 7 && otar_key_there(0) && sv.otar_erase[0] == 0);
				}
				// Change over now asked twice with a new next key between them: both are made (the second was taken
				// for a repeat of the first and dropped)
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 20, kb, 32));
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 21, kb, 32));
				radio_aes_otar_defer(RADIO_OTAR_NEXT, 20);
				radio_aes_otar_defer(RADIO_OTAR_NOW, 0);
				radio_aes_otar_defer(RADIO_OTAR_NEXT, 21);
				radio_aes_otar_defer(RADIO_OTAR_NOW, 0);
				poll_for(200);
				CHECK(sm.view.otar.kid == 21 && !sm.view.otar.has_next);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();	// key 0's erase: its overlap was cut short by the second changeover
					poll_for(200);
				}
				// More keys queued for an erase than one job takes (four): the rest go with the next job (they were
				// dropped). The job slot is held while the next keyset's key is replaced six times
				CHECK(storage_job_post(idle_job, NULL));
				for (uint8_t id = 30; id <= 36; id++) {
					CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, id, kb, 32));
					o.arg = RADIO_OTAR_NEXT_AT;
					o.arg2 = id;
					radio_sm_request(&sm, &o, now);
					run(50);
				}
				for (int i = 0; i < 8; i++) {
					storage_job_poll();
					poll_for(200);
				}
				for (uint8_t id = 30; id <= 35; id++)
					CHECK(!otar_key_there(id));
				CHECK(otar_key_there(36) && sm.view.otar.next_kid == 36);
				// As it was for what follows: key 0 the active one, alone
				kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);
				o.arg = RADIO_OTAR_RESET;
				o.arg2 = 0u | ((uint32_t)(sm.view.otar.keyset + 1u) << 8);
				radio_sm_request(&sm, &o, now);
				run(50);
				for (int i = 0; i < 8; i++) {
					storage_job_poll();
					poll_for(200);
				}
				CHECK(sm.view.otar.kid == 0 && otar_key_there(0) && !otar_key_there(20) && !otar_key_there(21) &&
				      !otar_key_there(36));
				// ... and key 40 owed an erase when key updates are turned off below: it goes then
				CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 40, kb, 32));
				o.arg = RADIO_OTAR_NEXT;
				o.arg2 = 40;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				o.arg2 = 0;
				radio_sm_request(&sm, &o, now);
				run(50);
				o.arg = RADIO_OTAR_NEXT;
				radio_sm_request(&sm, &o, now);
				o.arg = RADIO_OTAR_NOW;
				radio_sm_request(&sm, &o, now);
				run(50);
				poll_for(OTAR_GRACE_MS + 1000u);
				for (int i = 0; i < 4; i++) {
					storage_job_poll();
					poll_for(200);
				}
				settings_read(&sv);
				CHECK(sm.view.otar.kid == 0 && otar_key_there(40) && (sv.otar.flags & OTAR_F_OWED));
			}
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 3, traffic8, sizeof traffic8);
		}
		// Stop: the channel's own key reference again (key ID 0 here)
		o.arg = RADIO_OTAR_STOP;
		o.arg2 = 0;
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(!sm.view.otar.on);
		{
			// The key owed an erase (otar.md 37) goes when key updates are turned off, not with them
			for (int i = 0; i < 4; i++) {
				storage_job_poll();
				poll_for(200);
			}
			bool k40 = false, kz = false;
			for (uint8_t i = 0; i < kv_t3_n; i++) {
				bool key = kv_t3[i].key >= CODEPLUG_KEY_TRAFFIC && kv_t3[i].key < 0x1D00u &&
					   kv_t3[i].len > CODEPLUG_TRAFFIC_HDR;
				k40 = k40 || (key && kv_t3[i].v[2] == 40);
				kz = kz || (key && kv_t3[i].v[2] == 0);
			}
			CHECK(!k40 && kz);
			settings_t *stn = settings_begin();
			stn->otar_net.flags = 0;
			settings_end(0);
		}
		{
			// otar.md 39: keys OTAR stored are marked, and one that no keyset names any more goes at the next key
			// switch, at a start, and with the rest when the radio leaves its net. Keys loaded by hand in the same
			// system (77) and OTAR keys stored before the mark (86: nothing tells them from a hand-loaded one) stay
			// Found on the bench: old net keys left by a rejoin, a codeplug restore and a Leave stayed for good
			const uint8_t osys = traffic[0];
			uint8_t hand[CODEPLUG_TRAFFIC_HDR + 32] = { osys, DMR_AES_ALG_AES256, 77, 0, 0, 7, 7 };
			uint8_t kb[32];
			memset(kb, 0x5A, sizeof kb);
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 60u, hand, sizeof hand);
			hand[2] = 86;
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 61u, hand, sizeof hand);
			o.arg = RADIO_OTAR_START;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			// Two keys stored that no keyset took up (a rejoin, a run given up): each store removes those of OTAR's
			// that nothing names in its own rewrite, but the one stored last (a keyset may not name it yet)
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 114, kb, 32));
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 115, kb, 32));
			unsigned w = kv_writes;
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 120, kb, 32));
			CHECK(kv_writes == w + 1u && !otar_key_there(114) && otar_key_there(115) && otar_key_there(120));
			bool marked = false;
			for (uint8_t i = 0; i < kv_t3_n; i++)
				marked = marked || (kv_t3[i].key >= CODEPLUG_KEY_TRAFFIC && kv_t3[i].v[2] == 120 &&
						    (kv_t3[i].v[4] & CODEPLUG_TRAFFIC_F_OTAR));
			CHECK(marked);
			// The switch to 120, then the next run's key 122: 115 goes in 122's rewrite; 0 (keyset 1's, the channel's
			// own and now the previous keyset's), 120 and the unmarked 77 and 86 stay
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 120;
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_NOW;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			w = kv_writes;
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 122, kb, 32));
			CHECK(sm.view.otar.kid == 120 && !otar_key_there(115) && otar_key_there(120) && otar_key_there(122) &&
			      otar_key_there(0) && otar_key_there(77) && otar_key_there(86) && kv_writes == w + 1u);
			o.arg = RADIO_OTAR_NEXT;
			o.arg2 = 122;
			radio_sm_request(&sm, &o, now);
			run(50);
			// A codeplug restored from a backup taken while 117 was a net key: the start erases it
			hand[2] = 117;
			hand[4] = CODEPLUG_TRAFFIC_F_OTAR;
			kv_t3_set(CODEPLUG_KEY_TRAFFIC + 62u, hand, sizeof hand);
			settings_t sv2;
			settings_read(&sv2);
			radio_aes_test_reset();
			radio_aes_start(sv2.aes_mi_res);
			for (int i = 0; i < 4; i++) {
				poll_for(200);
				storage_job_poll();
				CHECK(settings_flush());	// (the MI positions reserved again for the overs after this)
			}
			CHECK(!otar_key_there(117) && otar_key_there(120) && otar_key_there(122) && otar_key_there(77) &&
			      otar_key_there(86));
			w = kv_writes;
			settings_read(&sv2);
			radio_aes_start(sv2.aes_mi_res);
			for (int i = 0; i < 4; i++) {
				poll_for(200);
				storage_job_poll();
				CHECK(settings_flush());
			}
			CHECK(kv_writes == w);	// nothing to erase: nothing written
			// Out of the net: key updates off, the active key and every key OTAR stored erased; the hand-loaded ones
			// and the channel's own key 0 stay
			CHECK(codeplug_traffic_key_set(osys, DMR_AES_ALG_AES256, 121, kb, 32));	// a key no keyset took up yet
			o.arg = RADIO_OTAR_FORGET;
			o.arg2 = 0;
			radio_sm_request(&sm, &o, now);
			run(50);
			for (int i = 0; i < 6; i++) {
				poll_for(200);
				storage_job_poll();
			}
			CHECK(!sm.view.otar.on && !otar_key_there(120) && !otar_key_there(121) && !otar_key_there(122) &&
			      otar_key_there(77) &&
			      otar_key_there(86));
			settings_read(&sv2);
			CHECK(sv2.otar_erase[0] == 0);
			CHECK(codeplug_traffic_key_remove(osys, DMR_AES_ALG_AES256, 77) &&
			      codeplug_traffic_key_remove(osys, DMR_AES_ALG_AES256, 86));
			kv_t3_set(CODEPLUG_KEY_TRAFFIC, traffic, sizeof traffic);	// as it was: key 0 (the restart erased it as
										// the previous keyset's)
		}
		kv_t3_set(CODEPLUG_KEY_TRAFFIC + 1, traffic5, 0 + CODEPLUG_TRAFFIC_HDR);	// a short record: gone for the rest
		// TIME (otar.md 7.4): a radio with no clock takes the net's, then moves it at most 48 hours; a time set by
		// hand stays first
		utc_clock_clear();
		o.arg = RADIO_OTAR_TIME;
		o.arg2 = 1795442700u;
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.clock_ok && sm.view.otar.clock_src == UTC_SRC_NET &&
		      sm.view.otar.now_min == otar_minutes(1795442700LL));
		o.arg2 = 1795442700u + 3u * 86400u;	// three days on: refused
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.now_min < otar_minutes(1795442700LL) + 60u);
		o.arg2 = 1795442700u + 3600u;		// an hour on: taken
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.now_min == otar_minutes(1795442700LL) + 60u);
		o.arg = RADIO_OTAR_CLOCK;
		o.arg2 = 1795442700u;
		radio_sm_request(&sm, &o, now);
		o.arg = RADIO_OTAR_TIME;
		o.arg2 = 1795442700u + 600u;
		radio_sm_request(&sm, &o, now);
		run(50);
		CHECK(sm.view.otar.clock_src == UTC_SRC_HAND && sm.view.otar.now_min == otar_minutes(1795442700LL));
		// GPS net time (otar.md 47): a net control's TIME marked from GPS is taken over a time set by hand, an hour
		// off or a year off (no 48-hour limit), and kept in the board's backed clock, so a restart starts from it
#if HAL_RTC_HOST
		{
			settings_t sr;
			int64_t s = 0;
			uint8_t src = UTC_SRC_NONE;
			rtc_on = true;
			rtc_sets = 0;
			o.arg = RADIO_OTAR_CLOCK;
			o.arg2 = 1795442700u - 3600u;	// set by hand an hour slow (kept in the board's clock too)
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_GPS_TIME;
			o.arg2 = 1795442700u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.clock_src == UTC_SRC_NET && sm.view.otar.now_min == otar_minutes(1795442700LL));
			CHECK(rtc_sets == 2 && rtc_s == 1795442700LL);
			settings_read(&sr);
			CHECK(sr.otar_rtc == 1u);
			o.arg = RADIO_OTAR_CLOCK;
			o.arg2 = 1795442700u + 365u * 86400u;	// a year fast
			radio_sm_request(&sm, &o, now);
			o.arg = RADIO_OTAR_GPS_TIME;
			o.arg2 = 1795442700u + 120u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.clock_src == UTC_SRC_NET && sm.view.otar.now_min == otar_minutes(1795442700LL) + 2u);
			CHECK(rtc_sets == 4 && rtc_s == 1795442700LL + 120);
			// ... the board's clock set to the wrong day (a restart): the same
			utc_clock_set(1795442700LL + 86400 * 3, now, UTC_SRC_RTC);
			o.arg2 = 1795442700u + 180u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.clock_src == UTC_SRC_NET && sm.view.otar.now_min == otar_minutes(1795442700LL) + 3u);
			CHECK(rtc_sets == 5);
			// The same time again from the net (the next HELLO's answer): the board's clock isn't written again
			CHECK(utc_clock_now(now, &s, &src) && src == UTC_SRC_NET);
			o.arg2 = (uint32_t)s;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(rtc_sets == 5 && sm.view.otar.clock_src == UTC_SRC_NET);
			// The older, unmarked TIME still moves a net time at most 48 hours, a time set by hand not at all
			o.arg = RADIO_OTAR_TIME;
			o.arg2 = (uint32_t)s + 3u * 86400u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(utc_clock_now(now, &s, NULL) && s < 1795442700LL + 86400);
			// A radio with its own GPS time keeps it: the net's isn't taken, the board's clock not written
			utc_clock_set(1795442700LL, now, UTC_SRC_GPS);
			o.arg = RADIO_OTAR_GPS_TIME;
			o.arg2 = 1795442700u + 3600u;
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.clock_src == UTC_SRC_GPS && sm.view.otar.now_min == otar_minutes(1795442700LL));
			CHECK(rtc_sets == 5);
			// A board without a backed clock: the time is taken all the same
			rtc_on = false;
			utc_clock_set(1795442700LL - 7200, now, UTC_SRC_HAND);
			radio_sm_request(&sm, &o, now);
			run(50);
			CHECK(sm.view.otar.clock_src == UTC_SRC_NET && sm.view.otar.now_min == otar_minutes(1795442700LL) + 60u);
		}
#endif
		utc_clock_clear();
		// A clock set once still counts after the millisecond clock wraps (49.7 days): its base is moved up, here
		// 25 days on, and the time 50 days on is right (it read 49.7 days back)
		{
			int64_t s = 0;
			const uint32_t day = 86400000u;
			utc_clock_set(1795442700LL, 1000u, UTC_SRC_HAND);
			utc_clock_keep(1000u + 23u * day);	// not yet: nothing moves
			CHECK(utc_clock_now(1000u + 23u * day, &s, NULL) && s == 1795442700LL + 23 * 86400);
			utc_clock_keep(1000u + 25u * day);
			CHECK(utc_clock_now(1000u + 50u * day, &s, NULL) && s == 1795442700LL + 50 * 86400);
			utc_clock_keep(1000u + 50u * day);
			CHECK(utc_clock_now(1000u + 90u * day, &s, NULL) && s == 1795442700LL + 90 * 86400);
			utc_clock_clear();
		}
	}
#endif
	// Every key of the channel's system plays (#1086): its TX key 0 and key 6, chosen by the PI header's key ID.
	// Key 7 of another system and key 9 of none don't; our overs keep key 0
	uint8_t traffic6[CODEPLUG_TRAFFIC_HDR + 32] = { 2, 0x25, 6, 0, 0, 6, 6, 6 };
	uint8_t traffic7[CODEPLUG_TRAFFIC_HDR + 32] = { 3, 0x25, 7, 0, 0, 7, 7, 7 };
	kv_t3_set(CODEPLUG_KEY_TRAFFIC + 1, traffic6, sizeof traffic6);
	kv_t3_set(CODEPLUG_KEY_TRAFFIC + 2, traffic7, sizeof traffic7);
	reload_channel();
	uint16_t missed = sm.view.dmr.key_missed;
	CHECK(hear_pi_call(9994001, 0, 0x11111111u) == 0);
	CHECK(hear_pi_call(9994002, 6, 0x22222222u) == 0);
	CHECK(sm.view.dmr.key_missed == missed);	// played: not counted as missed (otar.md 30.1)
	CHECK(hear_pi_call(9994003, 7, 0x33333333u) == 12);
	// A call not played for want of its key: counted once (not per burst), with the PI header's algorithm and key ID
	CHECK(sm.view.dmr.key_missed == (uint16_t)(missed + 1u) && sm.view.dmr.key_missed_alg == 0x25 &&
	      sm.view.dmr.key_missed_kid == 7);
	CHECK(hear_pi_call(9994004, 9, 0x44444444u) == 12);
	CHECK(sm.view.dmr.key_missed == (uint16_t)(missed + 2u) && sm.view.dmr.key_missed_kid == 9);
	first = sim.air_count;
	tx_once();
	pi = false;
	for (unsigned i = first; i < sim.air_count; i++)
		if (sim.air[i].kind == DMR_BURST_PI_HEADER)
			pi = sim.air[i].payload[0] == 0x25 && sim.air[i].payload[2] == 0;
	CHECK(pi);
