// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Packet data on an AES channel (dmr-data.md 13.4). Included by dmrAesTest.c in place, inside the file's top level;
// not a header of its own

// Packet data on an AES channel (docs/spec/dmr-data.md 13.4): AES-256 OFB from the MI's IV, the key by its ID, one
// sequence position per packet, never one an over or another packet had, none without a reservation
static void test_data(void)
{
	dmrAesState_t st;
	dmrAesSeq_t q;
	uint8_t key[32], plain[100], data[100], zero[40], ks[40], iv[16], blk[16];
	aes256_ctx_t aes;

	hex(KEY_A, key, 32);
	dmrAesStateInit(&st);
	dmrAesSeqInit(&q);
	st.seq = &q;
	CHECK(dmrAesDataMi(&st) == 0, "no key: no MI");
	dmrAesSetKey(&st, 0, DMR_AES_ALG_AES256, 7, key);
	dmrAesSetTx(&st, 0);
	CHECK(dmrAesDataMi(&st) == 0, "no position: no MI");
	q.next = 0x1234567Bu;
	q.left = 3;

	// One position each, in sequence order; the next over starts past them
	uint32_t m1 = dmrAesDataMi(&st), m2 = dmrAesDataMi(&st);
	CHECK(m1 == 0x1234567Bu && m2 == dmrAesSeqAdvance(m1, 1), "data MIs walk the sequence: %08x %08x", m1, m2);
	CHECK(q.left == 1 && q.tx_mi == 0, "each packet used one position at once, %u left", (unsigned)q.left);
	uint32_t over = dmrAesNewMi(0, &st);
	CHECK(over == dmrAesSeqAdvance(m1, 2), "an over after them starts past them");
	q.tx_used = 1;
	CHECK(dmrAesDataMi(&st) == 0, "the reservation used up: no MI, the packet isn't sent");

	// The keystream: OFB from IV(mi), its first block AES(K, IV) not used (dmr-data.md 13.4); data starts on the
	// second, AES(K, AES(K, IV))
	memset(zero, 0, sizeof zero);
	memcpy(ks, zero, sizeof ks);
	CHECK(dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, m1, ks, sizeof ks), "crypt");
	aes256Init(&aes, key);
	dmrAesIv(m1, 0, iv);
	aes256Encrypt(&aes, iv, blk);
	CHECK(memcmp(ks, blk, 16) != 0, "the first block AES(K, IV) isn't used");
	aes256Encrypt(&aes, blk, blk);
	CHECK(memcmp(ks, blk, 16) == 0, "data starts on the second block, AES(K, first)");
	aes256Encrypt(&aes, blk, blk);
	CHECK(memcmp(ks + 16, blk, 16) == 0, "then the third");
	aes256Encrypt(&aes, blk, blk);
	CHECK(memcmp(ks + 32, blk, 8) == 0, "a short last block");

	// A round trip; another MI gives other ciphertext
	for (int i = 0; i < (int)sizeof plain; i++)
		plain[i] = (uint8_t)(i * 29 + 3);
	memcpy(data, plain, sizeof data);
	CHECK(dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, m1, data, sizeof data) && memcmp(data, plain, sizeof data) != 0,
	      "encrypted");
	uint8_t other[100];
	memcpy(other, plain, sizeof other);
	dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, m2, other, sizeof other);
	CHECK(memcmp(other, data, sizeof data) != 0, "another MI, another keystream");
	CHECK(dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, m1, data, sizeof data) && memcmp(data, plain, sizeof data) == 0,
	      "decrypted");

	// Refused, the data left alone: another key ID, MI 0, another algorithm, no key at all
	memcpy(data, plain, sizeof data);
	CHECK(!dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 8, m1, data, sizeof data), "another key ID");
	CHECK(!dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, 0, data, sizeof data), "MI 0");
	CHECK(!dmrAesDataCrypt(&st, DMR_AES_ALG_AES256, 7, m1, data, sizeof data), "the voice algorithm ID isn't data's");
	dmrAesClearKeys(&st);
	CHECK(!dmrAesDataCrypt(&st, DMR_AES_DATA_ALG, 7, m1, data, sizeof data), "no key");
	CHECK(memcmp(data, plain, sizeof data) == 0, "refused crypts leave the data as it was");
	CHECK(!dmrAesDataCrypt(NULL, DMR_AES_DATA_ALG, 7, m1, data, sizeof data), "no state");
}

// A captured AES-128 test call of our own from a radio of another make (algorithm 0x24, key ID 0x62, a throwaway
// key published with it, MI F51D2701), its first three superframes: each frame's 49 parameter bits as received
// (after the FEC decode, bit 0 most significant) and as they decrypt. The scheme is 5.1's with a 16-octet key: the
// same IV words, OFB, skip and per-frame layout. The first burst is the sender's key-up
static const char *KEY_128 = "64EE897F9A16607DA56344041D0B716C";
static const struct {
	uint64_t ct, pt;
} CAP128[18][3] = {
	{ { 0x06B9F1E05918FULL, 0x0000000000002ULL }, { 0x173B2D6CAEE3FULL, 0x0000000000005ULL }, { 0x0A95D6EE44F4CULL, 0x0000000000000ULL } },
	{ { 0x0DA2840B58AC3ULL, 0x0CF349A151269ULL }, { 0x0CEB74E0AE1E7ULL, 0x1E5FBE0337CD0ULL }, { 0x076D5752AD507ULL, 0x094DAD0AF23C5ULL } },
	{ { 0x08CA8475DA9ABULL, 0x1F043AD0D585FULL }, { 0x0689F298067F7ULL, 0x1F0434D19485AULL }, { 0x173EBDB0EA362ULL, 0x1F0338D0D5850ULL } },
	{ { 0x1C42959921E71ULL, 0x1F0434D0D0858ULL }, { 0x1350C82285D8AULL, 0x1F043450D08D3ULL }, { 0x0951B60BC43BFULL, 0x0782FD1B1EC2BULL } },
	{ { 0x0107096575D25ULL, 0x1F0222D2318A6ULL }, { 0x08B15A810F05FULL, 0x1F0222D2088A5ULL }, { 0x18AA32AD6D2CEULL, 0x1F0222D2008AEULL } },
	{ { 0x0CB81FCC4D385ULL, 0x1F0222D23086DULL }, { 0x00C867FECBF43ULL, 0x1F0222D2088A2ULL }, { 0x0E64BF77BACA0ULL, 0x1F0222C988890ULL } },
	{ { 0x1043CBE09BEFBULL, 0x1F0222D208897ULL }, { 0x1A4C3C049929AULL, 0x1F02229200913ULL }, { 0x062393565C2F8ULL, 0x1F0222D000860ULL } },
	{ { 0x18063814B70EFULL, 0x1F0222D000860ULL }, { 0x10177A6EEDC23ULL, 0x1F0222C380873ULL }, { 0x0543D6C06B3B1ULL, 0x1F0222C380870ULL } },
	{ { 0x1A4176DB4AE5CULL, 0x1F0222C200876ULL }, { 0x08308605107BEULL, 0x1F0222E3808F8ULL }, { 0x0A042EFBEE0BEULL, 0x1F022293B091CULL } },
	{ { 0x134CF2476255AULL, 0x1F0222D380865ULL }, { 0x0A9746659AA26ULL, 0x1F0222D200871ULL }, { 0x1B65B82B0255FULL, 0x1F0222F2009F2ULL } },
	{ { 0x03DE3FA377EB3ULL, 0x1F0222F8099F5ULL }, { 0x02141E5990E91ULL, 0x1CE5E3425E47BULL }, { 0x189C5510AA994ULL, 0x1CE18F40D452AULL } },
	{ { 0x1942B35EF41DEULL, 0x1D0118E3C14DBULL }, { 0x061B5AA87289FULL, 0x1D033B0120E53ULL }, { 0x0D03B7E79CE43ULL, 0x1D014B4B8DF62ULL } },
	{ { 0x0605592BEBFB0ULL, 0x1D00BE7019E16ULL }, { 0x054FB9C1D07D3ULL, 0x1F06B496C883BULL }, { 0x0EB8A6CF9E9F1ULL, 0x1F05692BF1984ULL } },
	{ { 0x1B16998DB809BULL, 0x1F05692B0998EULL }, { 0x07CEDA6308917ULL, 0x1F044C950991FULL }, { 0x06A954E3EEF91ULL, 0x1F045ED50881EULL } },
	{ { 0x04A5358210761ULL, 0x1F045F39F0987ULL }, { 0x19B19A6B33899ULL, 0x1F025E990190AULL }, { 0x03D03CAFC2842ULL, 0x1F024C990190DULL } },
	{ { 0x1B052BB146180ULL, 0x1F047095C0910ULL }, { 0x0278B10A3933AULL, 0x1F02709BC1918ULL }, { 0x1E625ABEEAABAULL, 0x1F027095C190AULL } },
	{ { 0x1242501028E57ULL, 0x1F02709BC191BULL }, { 0x0EB4977843007ULL, 0x1F027099C190BULL }, { 0x0445C1483B7FCULL, 0x1F027135C198DULL } },
	{ { 0x0DBCE71D37864ULL, 0x1F031C99C190FULL }, { 0x1EDD26FA24C23ULL, 0x1F024C95C183EULL }, { 0x0953D1571C741ULL, 0x1F025499C182AULL } },
};

static void test_capture_aes128(void)
{
	dmrAesState_t st;
	uint8_t key[32] = { 0 };

	hex(KEY_128, key, 16);
	dmrAesStateInit(&st);
	CHECK(dmrAesKeyBytes(DMR_AES_ALG_AES128) == 16 && dmrAesKeyBytes(0x23) == 0, "key lengths");
	CHECK(dmrAesSetKey(&st, 0, DMR_AES_ALG_AES128, 0x62, key), "set key");
	CHECK(dmrAesFindKey(&st, DMR_AES_ALG_AES256, 0x62) == -1, "an AES-256 call doesn't use the AES-128 key");
	for (int pass = 0; pass < 2; pass++) {
		for (unsigned n = 0; n < 18; n++) {
			uint8_t v[27];
			struct dmr_crypt_pos pos = { .alg = DMR_AES_ALG_AES128, .key_id = 0x62, .mi = 0xF51D2701,
						     .superframe = n / 6, .voice_index = (uint8_t)(n % 6) };

			if (pass) {
				dmrAesStateInit(&st);
				dmrAesSetKey(&st, 0, DMR_AES_ALG_AES128, 0x62, key);
			}
			for (int f = 0; f < 3; f++) {
				uint8_t bits[AMBE_PARAM_BITS];

				for (int i = 0; i < AMBE_PARAM_BITS; i++)
					bits[i] = (uint8_t)((CAP128[n][f].ct >> (AMBE_PARAM_BITS - 1 - i)) & 1u);
				ambeFecEncode(bits, &v[f * 9]);
			}
			CHECK(dmrAesCallHook(v, &pos, false, &st), "hook");
			for (int f = 0; f < 3; f++) {
				uint64_t b = frame_bits(&v[f * 9]);

				CHECK(b == CAP128[n][f].pt, "AES-128 pass %d burst %u frame %d: %013llX", pass, n, f,
				      (unsigned long long)b);
			}
		}
	}
	// The same key as AES-256 (zero padded) is another cipher: not the speech
	uint8_t v[27];
	struct dmr_crypt_pos pos = { .alg = DMR_AES_ALG_AES256, .key_id = 0x62, .mi = 0xF51D2701, .superframe = 1 };

	dmrAesSetKey(&st, 0, DMR_AES_ALG_AES256, 0x62, key);
	for (int f = 0; f < 3; f++) {
		uint8_t bits[AMBE_PARAM_BITS];

		for (int i = 0; i < AMBE_PARAM_BITS; i++)
			bits[i] = (uint8_t)((CAP128[6][f].ct >> (AMBE_PARAM_BITS - 1 - i)) & 1u);
		ambeFecEncode(bits, &v[f * 9]);
	}
	dmrAesCallHook(v, &pos, false, &st);
	CHECK(frame_bits(v) != CAP128[6][0].pt, "AES-256 under the AES-128 key decrypts");
}
