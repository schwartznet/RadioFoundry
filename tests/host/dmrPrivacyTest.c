// SPDX-License-Identifier: MIT AND ISC
// Copyright (c) 2026 The RadioFoundry Authors
// SPDX-FileCopyrightText: 2010 DSD Author (BPK_1_TO_4, from DSD-FME include/bp.h, ISC license, see LICENSES/ISC.txt)
/*
 * Host tests for the DMR privacy schemes: voice, and packet data (docs/spec/dmr-data.md 13)
 *
 *   make -C tests/host
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dmr/dmrPrivacy.h"
#include "dmr/dmrData.h"
#include "dmr/ambe/ambeFec.h"

static int failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The firmware's coded silence frame (HR-C6000.c SILENCE_AUDIO, MMDVM's AMBE silence) and its 49 bits (DSD-FME)
static const uint8_t SILENCE_FRAME[9] = { 0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B };
static const uint64_t SILENCE_BITS = 0xF801A99F8CE080ULL; // 56 bits, the first 49 used

// --- Reference keystreams, as DSD-FME applies them on receive (the behavior, written independently here) ---

// Motorola BP table values for keys 0-4 (third-party data: DSD-FME include/bp.h, ISC, see LICENSES/ISC.txt)
static const uint16_t BPK_1_TO_4[] = { 0x0000, 0x1F00, 0xE300, 0xFC00, 0x2503 };

// Motorola BP: the table value three times over bits 0-47, the first copy with its bits 4-7 cleared; bit 48 stays
static void refMotorolaBP(uint16_t key, uint8_t *bits)
{
	const uint16_t words[3] = { (uint16_t)(BPK_1_TO_4[key] & 0xFF0F), BPK_1_TO_4[key], BPK_1_TO_4[key] };

	for (int w = 0; w < 3; w++)
	{
		for (int b = 0; b < 16; b++)
		{
			bits[(16 * w) + b] ^= (words[w] >> (15 - b)) & 1;
		}
	}
}

// Anytone BP: the key's nibbles, first and third inverted, second and fourth plus 8 (mod 16), as 16 keystream bits
static void refAnytoneKeystream(uint16_t key, uint8_t *ks16)
{
	for (int n = 0; n < 4; n++)
	{
		uint8_t nibble = (key >> (12 - (4 * n))) & 0x0F;

		nibble = ((n & 1) == 0) ? (uint8_t)(~nibble & 0x0F) : (uint8_t)((nibble + 8) & 0x0F);
		for (int b = 0; b < 4; b++)
		{
			ks16[(4 * n) + b] = (nibble >> (3 - b)) & 1;
		}
	}
}

static void randomBits(uint8_t *bits)
{
	for (int i = 0; i < 49; i++)
	{
		bits[i] = rand() & 1;
	}
}

static void burstToBits(const uint8_t *burst, uint8_t bits[3][49])
{
	for (int f = 0; f < 3; f++)
	{
		dmrPrivacyAmbeExtract(&burst[f * 9], bits[f]);
	}
}

static void testFec(void)
{
	uint8_t bits[49], back[49], frame[9];

	for (int i = 0; i < 49; i++)
	{
		bits[i] = (SILENCE_BITS >> (55 - i)) & 1;
	}
	dmrPrivacyAmbeEncode(bits, frame);
	CHECK(memcmp(frame, SILENCE_FRAME, 9) == 0, "silence encodes to %02X%02X%02X%02X%02X%02X%02X%02X%02X", frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], frame[6], frame[7], frame[8]);
	dmrPrivacyAmbeExtract(SILENCE_FRAME, back);
	CHECK(memcmp(back, bits, 49) == 0, "silence frame extracts to the silence bits");

	for (int n = 0; n < 500; n++)
	{

		randomBits(bits);
		dmrPrivacyAmbeEncode(bits, frame);
		dmrPrivacyAmbeExtract(frame, back);
		CHECK(memcmp(back, bits, 49) == 0, "encode/extract round trip %d", n);

		// One error in C0 and three in C1 are corrected by the FEC decode (ambeFec) (on-air bit 4k+j is codeword bit 18j+k)
		uint8_t damaged[9];
		memcpy(damaged, frame, 9);
		int c0Bit = rand() % 23; // C0 stream bits 0..22 (bit 23 is the parity bit, not decoded)
		int onAir = 4 * (c0Bit % 18) + (c0Bit / 18);
		damaged[onAir >> 3] ^= 0x80 >> (onAir & 7);
		for (int e = 0; e < 3; e++)
		{
			int c1Bit = 24 + ((rand() % 7) + (e * 7)); // three distinct C1 stream bits
			onAir = 4 * (c1Bit % 18) + (c1Bit / 18);
			damaged[onAir >> 3] ^= 0x80 >> (onAir & 7);
		}
		ambeFecDecode(damaged, back, NULL);
		CHECK(memcmp(back, bits, 49) == 0, "the FEC decode corrects 1+3 errors %d", n);
	}
}

static void testMotorolaBP(void)
{
	for (uint16_t key = 1; key <= 4; key++)
	{
		uint8_t plain[3][49], burst[27], orig[27], got[3][49];

		for (int f = 0; f < 3; f++)
		{
			randomBits(plain[f]);
			dmrPrivacyAmbeEncode(plain[f], &burst[f * 9]);
		}
		memcpy(orig, burst, 27);

		dmrPrivacyApplyBurst(DMR_PRIVACY_MOTOROLA_BP, key, burst, 4, false);
		burstToBits(burst, got);
		for (int f = 0; f < 3; f++)
		{
			uint8_t expect[49];
			memcpy(expect, plain[f], 49);
			refMotorolaBP(key, expect);
			CHECK(memcmp(got[f], expect, 49) == 0, "Motorola BP key %d frame %d matches DSD-FME", key, f);
		}

		dmrPrivacyApplyBurst(DMR_PRIVACY_MOTOROLA_BP, key, burst, 4, true); // decrypt, through the RX path
		CHECK(memcmp(burst, orig, 27) == 0, "Motorola BP key %d decrypts back", key);
	}
}

// RX decrypt keeps the channel's errors: a corrected frame is counted downstream, a failed one stays as received
static void testRxErrors(void)
{
	uint8_t plain[3][49], burst[27], rx[27], bits[49];
	ambe_fec_result_t r;

	for (int f = 0; f < 3; f++)
	{
		randomBits(plain[f]);
		dmrPrivacyAmbeEncode(plain[f], &burst[f * 9]);
	}
	dmrPrivacyApplyBurst(DMR_PRIVACY_MOTOROLA_BP, 3, burst, 2, false);
	memcpy(rx, burst, 27);
	const uint8_t one[] = { 2, 28 }, four[] = { 0, 4, 8, 12 };
	for (unsigned i = 0; i < sizeof(one); i++)
	{
		uint8_t a = ambeAirBitOfSeq(one[i]);
		rx[a >> 3] ^= (uint8_t)(0x80u >> (a & 7));
	}
	for (unsigned i = 0; i < sizeof(four); i++)
	{
		uint8_t a = ambeAirBitOfSeq(four[i]);
		rx[9 + (a >> 3)] ^= (uint8_t)(0x80u >> (a & 7));
	}
	memcpy(burst, rx, 27);
	dmrPrivacyApplyBurst(DMR_PRIVACY_MOTOROLA_BP, 3, burst, 2, true);
	ambeFecDecode(&burst[0], bits, &r);
	CHECK(!r.c0_failed && r.errors == 2 && memcmp(bits, plain[0], 49) == 0, "corrected frame: 2 errors, clear voice (got %u)", r.errors);
	CHECK(memcmp(&burst[9], &rx[9], 9) == 0, "failed frame left as received");
	ambeFecDecode(&burst[18], bits, &r);
	CHECK(!r.c0_failed && r.errors == 0 && memcmp(bits, plain[2], 49) == 0, "clean frame");
}

static void testAnytoneBP(void)
{
	const uint16_t keys[] = { 0x0000, 0x1234, 0x00F8, 0xFFFF, 0xA5C3 };

	for (unsigned k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
	{
		uint8_t ks[16];
		uint8_t plain[18][49], burst[6][27];
		int counter = 0;

		refAnytoneKeystream(keys[k], ks);

		for (int f = 0; f < 18; f++)
		{
			randomBits(plain[f]);
			if (f == 7)
			{
				for (int i = 0; i < 49; i++)
				{
					plain[f][i] = (SILENCE_BITS >> (55 - i)) & 1; // a silence frame is skipped, but still counts
				}
			}
			dmrPrivacyAmbeEncode(plain[f], &burst[f / 3][(f % 3) * 9]);
		}

		for (int b = 0; b < 6; b++)
		{
			uint8_t got[3][49];

			dmrPrivacyApplyBurst(DMR_PRIVACY_ANYTONE_BP, keys[k], burst[b], b, false);
			burstToBits(burst[b], got);

			for (int i = 0; i < 3; i++)
			{
				int f = b * 3 + i;
				uint8_t expect[49];
				memcpy(expect, plain[f], 49);
				if (f == 7)
				{
					counter += 49;
				}
				else
				{
					for (int j = 0; j < 49; j++)
					{
						expect[j] ^= ks[(counter++) % 16];
					}
				}
				CHECK(memcmp(got[i], expect, 49) == 0, "Anytone BP key %04X frame %d matches DSD-FME", keys[k], f);
			}

			dmrPrivacyApplyBurst(DMR_PRIVACY_ANYTONE_BP, keys[k], burst[b], b, true);
			uint8_t back[3][49];
			burstToBits(burst[b], back);
			for (int i = 0; i < 3; i++)
			{
				CHECK(memcmp(back[i], plain[b * 3 + i], 49) == 0, "Anytone BP key %04X frame %d decrypts back", keys[k], b * 3 + i);
			}
		}
	}
}

// Kenwood 15-bit scrambler reference (NXDN TS 1-D scrambler, written independently): the 15-bit LFSR restarts at the
// key each superframe; frame f takes its keystream from offset f*49. Returns the 49 keystream bits for one frame
static void refKenwoodKeystream(uint16_t key, int frameIndex, uint8_t ks[49])
{
	uint16_t s = (uint16_t)(key & 0x7FFF);

	for (int n = 0; n < frameIndex * 49; n++)
	{
		s = (uint16_t)((s >> 1) | (((s ^ (s >> 1)) & 1) << 14));
	}
	for (int i = 0; i < 49; i++)
	{
		ks[i] = s & 1;
		s = (uint16_t)((s >> 1) | (((s ^ (s >> 1)) & 1) << 14));
	}
}

static void testKenwoodScrambler(void)
{
	const uint16_t keys[] = { 1, 1028, 32765, 0x7FFF };

	// Key range: 1-32767, nothing outside it (and never key 0)
	CHECK(!dmrPrivacyKeyIsValid(DMR_PRIVACY_KENWOOD_SCR, 0), "KW-SCR rejects key 0");
	CHECK(dmrPrivacyKeyIsValid(DMR_PRIVACY_KENWOOD_SCR, 1), "KW-SCR accepts key 1");
	CHECK(dmrPrivacyKeyIsValid(DMR_PRIVACY_KENWOOD_SCR, 32767), "KW-SCR accepts key 32767");
	CHECK(!dmrPrivacyKeyIsValid(DMR_PRIVACY_KENWOOD_SCR, 32768), "KW-SCR rejects key 32768");
	CHECK(dmrPrivacyKeyMax(DMR_PRIVACY_KENWOOD_SCR) == 32767, "KW-SCR key max");

	for (unsigned k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
	{
		uint8_t plain[18][49], burst[6][27], orig[6][27];

		for (int f = 0; f < 18; f++)
		{
			randomBits(plain[f]);
			dmrPrivacyAmbeEncode(plain[f], &burst[f / 3][(f % 3) * 9]);
		}
		memcpy(orig, burst, sizeof orig);

		// Scramble each burst (TX direction, no FEC correction) and check every frame against the reference keystream
		for (int b = 0; b < 6; b++)
		{
			uint8_t got[3][49];

			dmrPrivacyApplyBurst(DMR_PRIVACY_KENWOOD_SCR, keys[k], burst[b], b, false);
			burstToBits(burst[b], got);
			for (int i = 0; i < 3; i++)
			{
				int f = b * 3 + i;
				uint8_t expect[49], ks[49];

				memcpy(expect, plain[f], 49);
				refKenwoodKeystream(keys[k], f, ks);
				for (int j = 0; j < 49; j++)
				{
					expect[j] ^= ks[j];
				}
				CHECK(memcmp(got[i], expect, 49) == 0, "KW-SCR key %u frame %d matches the NXDN scrambler", keys[k], f);
			}
		}

		// Descramble through the RX path (FEC corrected). Burst 3 first, out of order: absolute A-F positioning means a
		// burst recovers without the ones before it (a lost burst never shifts the next)
		uint8_t back[3][49];
		dmrPrivacyApplyBurst(DMR_PRIVACY_KENWOOD_SCR, keys[k], burst[3], 3, true);
		burstToBits(burst[3], back);
		for (int i = 0; i < 3; i++)
		{
			CHECK(memcmp(back[i], plain[9 + i], 49) == 0, "KW-SCR key %u burst D recovers on its own", keys[k]);
		}
		for (int b = 0; b < 6; b++)
		{
			if (b == 3)
			{
				continue;
			}
			dmrPrivacyApplyBurst(DMR_PRIVACY_KENWOOD_SCR, keys[k], burst[b], b, true);
		}
		CHECK(memcmp(burst, orig, sizeof orig) == 0, "KW-SCR key %u decrypts back", keys[k]);
	}
}

// Hytera Basic Privacy reference, as DSD-FME's dsd_mbe.c builds it (written out again here, not shared with the code
// under test): the key as K1..K4 64-bit words (a 40-bit key shifted up 24), its bits MSB first into T_Key, repeated
// into pN[882]; frame f XORs pN[f*49 ..]. len is DSD-FME's: 39, 127 or 255 (bits - 1)
static void refHyteraKeystream(const uint64_t k[4], int frameIndex, uint8_t ks[49])
{
	int tKey[256] = { 0 };
	int pN[882] = { 0 };
	uint64_t k1 = k[0];
	int len = (k[1] == 0) ? 39 : (k[3] != 0) ? 255 : 127;
	int pos = 0;

	if (k[1] == 0)
	{
		k1 <<= 24;
	}
	for (int i = 0; i < 64; i++)
	{
		tKey[i] = (int)(((k1 << i) & 0x8000000000000000ULL) >> 63);
		tKey[i + 64] = (int)(((k[1] << i) & 0x8000000000000000ULL) >> 63);
		tKey[i + 128] = (int)(((k[2] << i) & 0x8000000000000000ULL) >> 63);
		tKey[i + 192] = (int)(((k[3] << i) & 0x8000000000000000ULL) >> 63);
	}
	for (int i = 0; i < 882; i++)
	{
		pN[i] = tKey[pos];
		if (++pos > len)
		{
			pos = 0;
		}
	}
	for (int i = 0; i < 49; i++)
	{
		ks[i] = (uint8_t)pN[frameIndex * 49 + i];
	}
}

// The key's octets from DSD-FME's -H words: 5 octets of K1's low 40 bits, or 16 / 32 octets of K1.. big endian
static void hyteraWide(const uint64_t k[4], unsigned len, dmrPrivacyKey_t *out)
{
	memset(out, 0, sizeof *out);
	out->type = DMR_PRIVACY_HYTERA_BP;
	out->wide_len = (uint8_t)len;
	for (unsigned i = 0; i < len; i++)
	{
		if (len == 5)
		{
			out->wide[i] = (uint8_t)(k[0] >> (32 - 8 * i));
		}
		else
		{
			out->wide[i] = (uint8_t)(k[i / 8] >> (56 - 8 * (i % 8)));
		}
	}
}

static void testHyteraBP(void)
{
	static const struct
	{
		uint64_t k[4];
		unsigned len;
	} keys[] = {
		{ { 0x1234567890ULL, 0, 0, 0 }, 5 },
		{ { 0xFFFFFFFFFFULL, 0, 0, 0 }, 5 },
		{ { 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL, 0, 0 }, 16 },
		{ { 0x0123456789ABCDEFULL, 0x1122334455667788ULL, 0x99AABBCCDDEEFF00ULL, 0x0F1E2D3C4B5A6978ULL }, 32 },
	};

	// Key checks: wide only, lengths 5/16/32, never all zero; the 16-bit API refuses it
	dmrPrivacyKey_t kk;
	hyteraWide(keys[0].k, 5, &kk);
	CHECK(dmrPrivacyKeyIsWide(DMR_PRIVACY_HYTERA_BP) && !dmrPrivacyKeyIsWide(DMR_PRIVACY_KENWOOD_SCR) &&
		  !dmrPrivacyKeyIsWide(DMR_PRIVACY_OFF), "Hytera BP's key is wide, the others' aren't");
	CHECK(dmrPrivacyKeyOk(&kk), "Hytera BP 40-bit key accepted");
	CHECK(!dmrPrivacyKeyIsValid(DMR_PRIVACY_HYTERA_BP, 1) && !dmrPrivacyKeyIsValid(DMR_PRIVACY_HYTERA_BP, 0),
		  "Hytera BP takes no 16-bit key");
	CHECK(dmrPrivacyWideLenOk(DMR_PRIVACY_HYTERA_BP, 5) && dmrPrivacyWideLenOk(DMR_PRIVACY_HYTERA_BP, 16) &&
		  dmrPrivacyWideLenOk(DMR_PRIVACY_HYTERA_BP, 32) && !dmrPrivacyWideLenOk(DMR_PRIVACY_HYTERA_BP, 2) &&
		  !dmrPrivacyWideLenOk(DMR_PRIVACY_HYTERA_BP, 8) && !dmrPrivacyWideLenOk(DMR_PRIVACY_MOTOROLA_BP, 5),
		  "Hytera BP key lengths");
	kk.wide_len = 6;
	CHECK(!dmrPrivacyKeyOk(&kk), "a 6-octet Hytera key refused");
	memset(kk.wide, 0, sizeof kk.wide);
	kk.wide_len = 5;
	CHECK(!dmrPrivacyKeyOk(&kk), "an all-zero Hytera key refused");
	CHECK(dmrPrivacyFID(DMR_PRIVACY_HYTERA_BP, 0) == DMR_PRIVACY_HYTERA_FID &&
		  dmrPrivacyFID(DMR_PRIVACY_KENWOOD_SCR, 0) == DMR_PRIVACY_FID, "Hytera's FID, the others keep Motorola's");
	CHECK(strcmp(dmrPrivacyTypeName(DMR_PRIVACY_HYTERA_BP), "Hytera BP") == 0, "Hytera BP name");

	for (unsigned k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
	{
		dmrPrivacyKey_t key;
		uint8_t plain[18][49], burst[6][27], orig[6][27];

		hyteraWide(keys[k].k, keys[k].len, &key);
		for (int f = 0; f < 18; f++)
		{
			randomBits(plain[f]);
			dmrPrivacyAmbeEncode(plain[f], &burst[f / 3][(f % 3) * 9]);
		}
		memcpy(orig, burst, sizeof orig);

		// The 16-bit entry point leaves a wide scheme alone (it has no key to use)
		dmrPrivacyApplyBurst(DMR_PRIVACY_HYTERA_BP, 1, burst[0], 0, false);
		CHECK(memcmp(burst[0], orig[0], 27) == 0, "Hytera BP through the 16-bit call does nothing");

		for (int b = 0; b < 6; b++)
		{
			uint8_t got[3][49];

			dmrPrivacyApplyBurstKey(&key, burst[b], b, false);
			burstToBits(burst[b], got);
			for (int i = 0; i < 3; i++)
			{
				int f = b * 3 + i;
				uint8_t expect[49], ks[49];

				memcpy(expect, plain[f], 49);
				refHyteraKeystream(keys[k].k, f, ks);
				for (int j = 0; j < 49; j++)
				{
					expect[j] ^= ks[j];
				}
				CHECK(memcmp(got[i], expect, 49) == 0, "Hytera BP %u-octet key %u frame %d matches DSD-FME's keystream",
					  keys[k].len, k, f);
			}
		}

		// Back through the RX path, burst E first on its own (positions are absolute within the superframe)
		uint8_t back[3][49];
		dmrPrivacyApplyBurstKey(&key, burst[4], 4, true);
		burstToBits(burst[4], back);
		for (int i = 0; i < 3; i++)
		{
			CHECK(memcmp(back[i], plain[12 + i], 49) == 0, "Hytera BP key %u burst E recovers on its own", k);
		}
		for (int b = 0; b < 6; b++)
		{
			if (b != 4)
			{
				dmrPrivacyCallHook(burst[b], (uint8_t)b, false, &key);	// RX through the call stack's hook
			}
		}
		CHECK(memcmp(burst, orig, sizeof orig) == 0, "Hytera BP key %u decrypts back", k);
	}

	// The AMBE+2 silence frame goes clear, as DSD-FME leaves it
	{
		static const uint8_t silence[7] = { 0xF8, 0x01, 0xA9, 0x9F, 0x8C, 0xE0, 0x80 };
		dmrPrivacyKey_t key;
		uint8_t bits[49], frames[27], got[3][49];

		hyteraWide(keys[0].k, 5, &key);
		for (int i = 0; i < 49; i++)
		{
			bits[i] = (silence[i >> 3] >> (7 - (i & 7))) & 1;
		}
		for (int f = 0; f < 3; f++)
		{
			dmrPrivacyAmbeEncode(bits, &frames[f * 9]);
		}
		dmrPrivacyApplyBurstKey(&key, frames, 2, false);
		burstToBits(frames, got);
		CHECK(memcmp(got[0], bits, 49) == 0 && memcmp(got[2], bits, 49) == 0, "Hytera BP leaves silence clear");
	}

	// No data form here: data is blocked, never sent clear
	{
		dmrPrivacyKey_t key;
		dmrDataPrivacy_t cfg;

		hyteraWide(keys[0].k, 5, &key);
		dmrPrivacyDataConfig(&key, &cfg);
		CHECK(cfg.mode == DMR_DATA_PRIVACY_BLOCK && cfg.crypt == NULL, "Hytera BP blocks packet data");
	}
}

static void testSignaling(void)
{
	uint8_t lc[12] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x98, 0x88, 0xFF, 0, 0, 0 };

	CHECK(dmrPrivacyLCIsPrivate(lc) == false, "clear LC");
	lc[1] = dmrPrivacyFID(DMR_PRIVACY_MOTOROLA_BP, 0);
	lc[2] = dmrPrivacyServiceOptions(DMR_PRIVACY_MOTOROLA_BP, 0);
	CHECK((lc[1] == 0x10) && (lc[2] == 0x40) && dmrPrivacyLCIsPrivate(lc), "private LC");
	CHECK((dmrPrivacyFID(DMR_PRIVACY_OFF, 0) == 0) && (dmrPrivacyServiceOptions(DMR_PRIVACY_OFF, 0) == 0), "clear when off");
	CHECK(dmrPrivacyKeyIsValid(DMR_PRIVACY_MOTOROLA_BP, 0) == false && dmrPrivacyKeyIsValid(DMR_PRIVACY_MOTOROLA_BP, 255), "BP key range");

	uint8_t burst[27], orig[27];
	for (int i = 0; i < 27; i++)
	{
		burst[i] = rand();
	}
	memcpy(orig, burst, 27);
	dmrPrivacyApplyBurst(DMR_PRIVACY_OFF, 1, burst, 0, false);
	dmrPrivacyApplyBurst(DMR_PRIVACY_MOTOROLA_BP, 1, burst, 6, false); // not a voice burst
	CHECK(memcmp(burst, orig, 27) == 0, "untouched when off or not a voice burst");
}


// Packet data: what each scheme does with it, and the Motorola BP keystream (the key's table value repeated over the
// octets, high octet first, from the first user data octet)
static void testData(void)
{
	dmrDataPrivacy_t d;
	dmrPrivacyKey_t moto = { .type = DMR_PRIVACY_MOTOROLA_BP, .key = 4 }, anytone = { .type = DMR_PRIVACY_ANYTONE_BP, .key = 0x1234 };
	dmrPrivacyKey_t off = { .type = DMR_PRIVACY_OFF, .key = 0 }, bad = { .type = DMR_PRIVACY_MOTOROLA_BP, .key = 0 };

	dmrPrivacyDataConfig(&moto, &d);
	CHECK(d.mode == DMR_DATA_PRIVACY_ENCRYPT && d.alg == DMR_DATA_ALG_BASIC && d.crypt != NULL && d.ctx == &moto,
	      "Moto BP encrypts data");
	dmrPrivacyDataConfig(&anytone, &d);
	CHECK(d.mode == DMR_DATA_PRIVACY_BLOCK && d.crypt == NULL, "Anytone BP has no data form: blocked");
	dmrPrivacyDataConfig(&off, &d);
	CHECK(d.mode == DMR_DATA_PRIVACY_CLEAR && d.crypt == NULL, "off: clear");
	dmrPrivacyDataConfig(&bad, &d);
	CHECK(d.mode == DMR_DATA_PRIVACY_CLEAR, "an invalid key: clear");
	dmrPrivacyDataConfig(NULL, &d);
	CHECK(d.mode == DMR_DATA_PRIVACY_CLEAR, "no key: clear");

	// An IPv4 header's first octets under key 4 (0x2503), and back
	uint8_t data[7] = { 0x45, 0x00, 0x00, 0x1C, 0x12, 0x34, 0x40 };
	const uint8_t want[7] = { 0x45 ^ 0x25, 0x00 ^ 0x03, 0x00 ^ 0x25, 0x1C ^ 0x03, 0x12 ^ 0x25, 0x34 ^ 0x03, 0x40 ^ 0x25 };
	CHECK(dmrPrivacyDataCrypt(&moto, DMR_DATA_ALG_BASIC, 0, data, 7) && memcmp(data, want, 7) == 0, "BP data keystream");
	CHECK(dmrPrivacyDataCrypt(&moto, DMR_DATA_ALG_BASIC, 0, data, 7) && data[0] == 0x45 && data[6] == 0x40,
	      "the same XOR decrypts");
	// Each key 1-4 is its table value, whatever the message indicator
	for (uint16_t key = 1; key <= 4; key++)
	{
		dmrPrivacyKey_t k = { .type = DMR_PRIVACY_MOTOROLA_BP, .key = key };
		uint8_t z[4] = { 0, 0, 0, 0 };

		CHECK(dmrPrivacyDataCrypt(&k, DMR_DATA_ALG_BASIC, 0x12345678, z, 4) && z[0] == (BPK_1_TO_4[key] >> 8) &&
		      z[1] == (BPK_1_TO_4[key] & 0xFF) && z[2] == z[0] && z[3] == z[1], "key %u", key);
	}
	// Other algorithms, schemes without a data form and invalid keys leave the data alone
	memcpy(data, want, 7);
	CHECK(!dmrPrivacyDataCrypt(&moto, DMR_DATA_ALG_RC4, 0, data, 7) && memcmp(data, want, 7) == 0, "RC4 isn't BP");
	CHECK(!dmrPrivacyDataCrypt(&anytone, DMR_DATA_ALG_BASIC, 0, data, 7) && memcmp(data, want, 7) == 0, "Anytone BP");
	CHECK(!dmrPrivacyDataCrypt(&bad, DMR_DATA_ALG_BASIC, 0, data, 7) && !dmrPrivacyDataCrypt(NULL, 0, 0, data, 7),
	      "no valid key");
	// The key ranges and names come from the same table
	CHECK(dmrPrivacyKeyIsValid(DMR_PRIVACY_MOTOROLA_BP, 255) && !dmrPrivacyKeyIsValid(DMR_PRIVACY_MOTOROLA_BP, 256) &&
	      dmrPrivacyKeyIsValid(DMR_PRIVACY_ANYTONE_BP, 0) && !dmrPrivacyKeyIsValid(DMR_PRIVACY_OFF, 0) &&
	      !dmrPrivacyKeyIsValid(DMR_PRIVACY_NUM_TYPES, 1) && !dmrPrivacyKeyIsValid(DMR_PRIVACY_NUM_TYPES, 0),
	      "key ranges");
	CHECK(dmrPrivacyKeyMax(DMR_PRIVACY_MOTOROLA_BP) == 255 && dmrPrivacyKeyMax(DMR_PRIVACY_ANYTONE_BP) == 0xFFFF,
	      "key max");
	CHECK(strcmp(dmrPrivacyTypeName(DMR_PRIVACY_MOTOROLA_BP), "Moto BP") == 0 &&
	      strcmp(dmrPrivacyTypeName(DMR_PRIVACY_NUM_TYPES), "Off") == 0, "names");
}

// A modem that plays through the MCU stands in the coded silence frame for a frame that never came (SCT on the D578):
// received, it stays as it is under every scheme, never descrambled into noise, and is counted. Sent, it is still
// scrambled as the scheme does (Kenwood: every frame)
static void testSilenceStandIn(void)
{
	static const dmrPrivacyType_t types[] = { DMR_PRIVACY_MOTOROLA_BP, DMR_PRIVACY_ANYTONE_BP, DMR_PRIVACY_KENWOOD_SCR };
	for (unsigned t = 0; t < sizeof types / sizeof types[0]; t++)
	{
		for (uint8_t seq = 0; seq < 6; seq++)
		{
			uint8_t burst[27];
			for (int f = 0; f < 3; f++)
			{
				memcpy(&burst[f * 9], SILENCE_FRAME, 9);
			}
			uint32_t before = dmrPrivacyRxSilenceKept();
			dmrPrivacyApplyBurst(types[t], 1028, burst, seq, true);
			for (int f = 0; f < 3; f++)
			{
				CHECK(memcmp(&burst[f * 9], SILENCE_FRAME, 9) == 0, "type %d burst %u frame %d: the stand-in plays as silence", (int)types[t], seq, f);
			}
			CHECK(dmrPrivacyRxSilenceKept() - before == 3, "type %d: the three stand-ins counted", (int)types[t]);
		}
	}
	uint8_t burst[27];
	for (int f = 0; f < 3; f++)
	{
		memcpy(&burst[f * 9], SILENCE_FRAME, 9);
	}
	dmrPrivacyApplyBurst(DMR_PRIVACY_KENWOOD_SCR, 1028, burst, 0, false);
	CHECK(memcmp(burst, SILENCE_FRAME, 9) != 0, "KW-SCR still scrambles a silence frame it sends");
}

int main(void)
{
	srand(1);
	testFec();
	testMotorolaBP();
	testAnytoneBP();
	testKenwoodScrambler();
	testHyteraBP();
	testSilenceStandIn();
	testRxErrors();
	testSignaling();
	testData();

	printf("# %s\n", failures ? "FAILED" : "PASSED");
	return failures ? 1 : 0;
}
