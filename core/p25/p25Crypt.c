// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
/*
 * P25 voice encryption (p25Crypt.h, docs/spec/p25.md 9). RC4 is the published algorithm (core/dmr/dmrArc4.c); the
 * schedule, the key layout and the MI rule are from public descriptions of P25 encryption (no other implementation's
 * source was used).
 */

#include "config.h"
#if CONFIG_P25_ADP
#include "p25/p25Crypt.h"

#include <string.h>

#include "dmr/dmrArc4.h"
#if CONFIG_P25_AES256
#include "dmr/dmrAes.h"
#endif

uint8_t p25_crypt_voice_at(bool ldu2, uint8_t n)
{
	// LDU1: 11 octets first (the link control's); either LDU: frames 0..7, the low speed data, frame 8
	unsigned at = (ldu2 ? P25_CRYPT_LDU2_AT : 11u) + 11u * n + (n >= 8 ? 2u : 0u);

	return (uint8_t)at;
}

uint8_t p25_crypt_lsd_at(bool ldu2)
{
	return (uint8_t)((ldu2 ? P25_CRYPT_LDU2_AT : 11u) + 11u * 8u);
}

void p25_mi_next(const uint8_t mi[P25_MI_BYTES], uint8_t out[P25_MI_BYTES])
{
	uint64_t w = 0;

	for (int i = 0; i < 8; i++)
		w = w << 8 | mi[i];
	for (int i = 0; i < 64; i++) {
		// The taps of x^64, x^62, x^46, x^38, x^27 and x^15: bits 63, 61, 45, 37, 26 and 14
		uint64_t bit = (w >> 63 ^ w >> 61 ^ w >> 45 ^ w >> 37 ^ w >> 26 ^ w >> 14) & 1u;

		w = w << 1 | bit;
	}
	for (int i = 7; i >= 0; i--) {
		out[i] = (uint8_t)w;
		w >>= 8;
	}
	out[8] = 0;
}

static void adp_key(uint8_t k[P25_ADP_KEY_BYTES + 8], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t mi[P25_MI_BYTES])
{
	memcpy(k, key, P25_ADP_KEY_BYTES);
	memcpy(k + P25_ADP_KEY_BYTES, mi, 8);
}

void p25_adp_keystream(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		       uint8_t *out, uint8_t n)
{
	uint8_t k[P25_ADP_KEY_BYTES + 8];

	adp_key(k, key, mi);
	arc4Keystream(s, k, sizeof k, (uint16_t)(P25_ADP_SKIP + at), out, n);
	p25_crypt_wipe(k, sizeof k);
}

void p25_adp_crypt(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		   uint8_t *buf, uint8_t n)
{
	uint8_t ks[16];

	while (n) {
		uint8_t m = n < sizeof ks ? n : (uint8_t)sizeof ks;

		p25_adp_keystream(s, key, mi, at, ks, m);
		for (uint8_t i = 0; i < m; i++)
			buf[i] ^= ks[i];
		buf += m;
		at = (uint8_t)(at + m);
		n = (uint8_t)(n - m);
	}
	p25_crypt_wipe(ks, sizeof ks);
}

void p25_adp_new_mi(uint8_t s[256], const uint8_t key[P25_ADP_KEY_BYTES], const uint8_t *seed, uint8_t seed_len,
		    uint8_t mi[P25_MI_BYTES])
{
	uint8_t k[P25_ADP_KEY_BYTES + 32];

	if (seed_len > 32)
		seed_len = 32;
	memcpy(k, key, P25_ADP_KEY_BYTES);
	memcpy(k + P25_ADP_KEY_BYTES, seed, seed_len);
	arc4Keystream(s, k, (uint8_t)(P25_ADP_KEY_BYTES + seed_len), P25_ADP_SKIP, mi, 8);
	p25_crypt_wipe(k, sizeof k);
	mi[8] = 0;
	// An all-zero MI is the LFSR's stuck state
	uint8_t any = 0;

	for (int i = 0; i < 8; i++)
		any |= mi[i];
	if (!any)
		mi[7] = 1;
}

void p25_crypt_wipe(void *p, uint16_t n)
{
	volatile uint8_t *v = p;

	while (n--)
		*v++ = 0;
}

#if CONFIG_P25_AES256
void p25_aes256_keystream(const uint8_t key[P25_AES256_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
			  uint8_t *out, uint8_t n)
{
	aes256_ctx_t ctx;
	uint8_t block[16];
	uint16_t pos = 0, end = (uint16_t)at + n;

	aes256Init(&ctx, key);
	// OFB seed: the 9-octet MI in the first 9 octets, the next 7 its first 7 (the 72-bit MI expanded to the block)
	memcpy(block, mi, P25_MI_BYTES);
	memcpy(block + P25_MI_BYTES, mi, 16 - P25_MI_BYTES);
	// Each keystream block is the cipher of the last (no skip); keep the octets of the asked window
	while (pos < end) {
		aes256Encrypt(&ctx, block, block);
		for (uint8_t i = 0; i < 16 && pos < end; i++, pos++)
			if (pos >= at)
				out[pos - at] = block[i];
	}
	p25_crypt_wipe(block, sizeof block);
	p25_crypt_wipe(&ctx, sizeof ctx);
}

void p25_aes256_crypt(const uint8_t key[P25_AES256_KEY_BYTES], const uint8_t mi[P25_MI_BYTES], uint8_t at,
		      uint8_t *buf, uint8_t n)
{
	uint8_t ks[16];

	while (n) {
		uint8_t m = n < sizeof ks ? n : (uint8_t)sizeof ks;

		p25_aes256_keystream(key, mi, at, ks, m);
		for (uint8_t i = 0; i < m; i++)
			buf[i] ^= ks[i];
		buf += m;
		at = (uint8_t)(at + m);
		n = (uint8_t)(n - m);
	}
	p25_crypt_wipe(ks, sizeof ks);
}
#endif	// CONFIG_P25_AES256

void p25_voice_crypt(uint8_t algid, uint8_t *rc4, const uint8_t *key, const uint8_t mi[P25_MI_BYTES], uint8_t at,
		     uint8_t *buf, uint8_t n)
{
#if CONFIG_P25_AES256
	if (algid == P25_ALGID_AES256) {
		p25_aes256_crypt(key, mi, at, buf, n);
		return;
	}
#endif
	(void)algid;
	p25_adp_crypt(rc4, key, mi, at, buf, n);
}
#endif	// CONFIG_P25_ADP
