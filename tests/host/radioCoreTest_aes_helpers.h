// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// DMR AES test helpers. Included by radioCoreTest.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_DMR_AES
// A call heard with a PI header (the DMRA layout: algorithm, 0x10, key ID, MI, 3 octets) on channel 4's TG: the
// voice bursts the call stack didn't play for want of a key
static uint32_t hear_pi_call(uint32_t src, uint8_t key_id, uint32_t mi)
{
	dmr_call_stats_t st;
	uint8_t lc[9];
	dmr_lc_t l = { .flco = DMR_FLCO_GROUP_VOICE, .fid = 0x10, .svc = DMR_SVC_PRIVACY, .dst = 201, .src = src };
	uint8_t info[10] = { 0x25, 0x10, key_id, (uint8_t)(mi >> 24), (uint8_t)(mi >> 16), (uint8_t)(mi >> 8),
			     (uint8_t)mi };
	dmr_burst_t b;

	dmr_call_get_stats(&st);
	uint32_t dropped = st.rx_enc_dropped;

	dmr_lc_pack(&l, lc);
	for (int h = 0; h < 3; h++) {
		burst_lc(lc, 2, false);
		run(60);
	}
	memset(&b, 0, sizeof(b));
	b.kind = DMR_BURST_PI_HEADER;
	b.sync = DMR_SYNC_MS;
	b.cc = 2;
	b.crc_ok = true;
	b.in_step = true;
	b.len = 12;
	memcpy(b.payload, info, 10);
	uint16_t crc = (uint16_t)(dmr_crc_ccitt(info, 10) ^ DMR_CRC_MASK_PI);
	b.payload[10] = (uint8_t)(crc >> 8);
	b.payload[11] = (uint8_t)crc;
	sim_rx(&b);
	run(60);
	for (int sf = 0; sf < 2; sf++) {
		for (int i = 0; i < 6; i++) {
			burst_voice((uint8_t)i, 2, i == 5 ? lc : NULL);
			run(60);
		}
	}
	burst_lc(lc, 2, true);
	run(1000);
	dmr_call_get_stats(&st);
	return st.rx_enc_dropped - dropped;
}
#endif
