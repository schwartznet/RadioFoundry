// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
/*
 * P25 voice encryption (CONFIG_P25_ADP), docs/spec/p25.md 9: ADP, algorithm ID 0xAA, the 40-bit RC4 privacy other
 * makes' P25 radios offer. Interoperability only: a 40-bit key is found by exhaustive search, so this is not
 * protection against a determined listener.
 *
 * A superframe (LDU1 and LDU2) has one message indicator (MI, 72 bits). Its keystream follows the encryption
 * schedule, 213 octets a superframe: 11 octets before LDU1's first voice frame (the link control's place), then per
 * LDU the voice frames 1 to 8 (11 octets each), the low speed data (2), voice frame 9 (11). ADP's keystream is RC4
 * keyed with the 5 key octets followed by the first 8 octets of the MI, its first 256 octets skipped.
 *
 * The MI of the first superframe is the header's. The MI an LDU2 carries is the next superframe's. Each MI follows
 * from the one before by 64 steps of an LFSR on its first 64 bits.
 *
 * No RTOS calls, no allocation, no state: the caller lends the 256-octet RC4 state (scratch, wiped after use).
 */
#ifndef RFOUNDRY_P25CRYPT_H
#define RFOUNDRY_P25CRYPT_H

#include <stdbool.h>
#include <stdint.h>

#define P25_ALGID_ADP		0xAA	// Motorola ADP (RC4, 40-bit key)
#define P25_MI_BYTES		9
#define P25_ADP_KEY_BYTES	5
#define P25_ADP_SKIP		256u	// keystream octets skipped before the schedule
#define P25_CRYPT_SF_BYTES	213u	// the schedule: octets of keystream a superframe
#define P25_CRYPT_LDU2_AT	112u	// where LDU2's part of the schedule starts

// The schedule's octet where voice frame n (0..8) of an LDU starts, and where its low speed data does
uint8_t p25_crypt_voice_at(bool ldu2, uint8_t n);
uint8_t p25_crypt_lsd_at(bool ldu2);

// The next superframe's MI: 64 steps of the LFSR x^64 + x^62 + x^46 + x^38 + x^27 + x^15 + 1 over octets 0..7, most
// significant bit first; octet 8 is 0
void p25_mi_next(const uint8_t mi[P25_MI_BYTES], uint8_t out[P25_MI_BYTES]);

// n octets of the superframe's ADP keystream from schedule octet `at` on. s: scratch, left wiped
void p25_adp_keystream(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		       uint8_t *out, uint8_t n);
// XOR n octets of it onto buf (encrypt and decrypt alike)
void p25_adp_crypt(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		   uint8_t *buf, uint8_t n);

// A first MI for a transmission: RC4 under the key over `seed` (what the caller has that differs from call to call:
// the chip, the clock, the last MI), never all zeros. s: scratch, left wiped
void p25_adp_new_mi(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t *seed, uint8_t seed_len,
		    uint8_t mi[P25_MI_BYTES]);

// Zero a buffer of key material in a way the compiler keeps
void p25_crypt_wipe(void *p, uint16_t n);

#if CONFIG_P25_AES256
// AES-256 (FIPS-197) in OFB (TIA-102.AAAD): the same superframe schedule and MI rule as ADP, the keystream from the
// AES-256 cipher (core/dmr/dmrAes.c) in output feedback instead of RC4. The OFB seed is the 9-octet MI expanded to the
// 128-bit block by its first 7 octets; each keystream block is the cipher of the last, with no skip. The 32-octet key
#define P25_ALGID_AES256	0x84
#define P25_AES256_KEY_BYTES	32

// n octets of the superframe's AES-256 keystream from schedule octet `at` on
void p25_aes256_keystream(const uint8_t key[P25_AES256_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
			  uint8_t *out, uint8_t n);
// XOR n octets of it onto buf (encrypt and decrypt alike)
void p25_aes256_crypt(const uint8_t key[P25_AES256_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		      uint8_t *buf, uint8_t n);
#define P25_KEY_BYTES_MAX	P25_AES256_KEY_BYTES	// the longest algorithm key a call carries
#else
#define P25_KEY_BYTES_MAX	P25_ADP_KEY_BYTES
#endif

// Encrypt or decrypt n octets at schedule octet `at` by the call's algorithm: ADP (RC4, rc4 the 256-octet scratch) or
// AES-256. key holds that algorithm's key. Encrypt and decrypt are the same
void p25_voice_crypt(uint8_t algid, uint8_t *rc4, const uint8_t *key, const uint8_t mi[P25_MI_BYTES], uint8_t at,
		     uint8_t *buf, uint8_t n);

// Whether this build's voice crypto runs an algorithm: ADP always, AES-256 when built
static inline bool p25_algid_runs(uint8_t algid)
{
	if (algid == P25_ALGID_ADP)
		return true;
#if CONFIG_P25_AES256
	if (algid == P25_ALGID_AES256)
		return true;
#endif
	return false;
}

#endif
