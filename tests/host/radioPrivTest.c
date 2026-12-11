// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Per-channel privacy key lookup (core/radio/radio_priv.c): the voice setup reads the key from the codeplug each time;
// what asks every tick (the data layer) reuses that answer and reads the codeplug only for another channel's key
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "radio/radio_priv.h"
#include "codeplug/codeplug_records.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// The codeplug's traffic keys: one per (system, alg, id), counted
static int reads;
static int stored = 1;		// whether the key is provisioned
static uint16_t value = 1028;

int codeplug_traffic_key(uint8_t system, uint8_t alg, uint16_t key_id, uint8_t *key, uint16_t cap)
{
	reads++;
	if (!stored || system != 1 || cap < 2)
		return -1;
	if (alg == DMR_PRIVACY_HYTERA_BP) {	// a wide key: key ID 1 a 40-bit one, 2 a 128-bit one, 3 six octets (none)
		static const uint8_t k40[5] = { 0x12, 0x34, 0x56, 0x78, 0x90 };
		uint16_t n = key_id == 1 ? 5 : key_id == 2 ? 16 : 6;
		if (cap < n)
			return -1;
		for (uint16_t i = 0; i < n; i++)
			key[i] = key_id == 1 ? k40[i] : (uint8_t)(0xA0 + i);
		return n;
	}
	uint16_t v = (uint16_t)(value + key_id - 1u);	// another key ID, another value
	key[0] = (uint8_t)v;
	key[1] = (uint8_t)(v >> 8);
	(void)alg;
	return 2;
}

static channel_t chan(uint8_t kind, uint8_t alg, uint16_t id)
{
	channel_t c;
	memset(&c, 0, sizeof c);
	c.kind = kind;
	c.system = 1;
	c.priv_alg = alg;
	c.priv_id = id;
	return c;
}

int main(void)
{
#if CONFIG_DMR_CHAN_PRIVACY
	dmrPrivacyKey_t k;
	channel_t kw = chan(CODEPLUG_KIND_DMR_KW_SCR, DMR_PRIVACY_KENWOOD_SCR, 1);

	// The voice setup reads every time
	reads = 0;
	CHECK(radio_priv_configure(&kw, &k) && k.type == DMR_PRIVACY_KENWOOD_SCR && k.key == 1028);
	CHECK(radio_priv_configure(&kw, &k) && reads == 2);

	// Every tick after it: the same answer, no read
	for (int i = 0; i < 1000; i++) {
		memset(&k, 0, sizeof k);
		CHECK(radio_priv_configured(&kw, &k) && k.type == DMR_PRIVACY_KENWOOD_SCR && k.key == 1028);
	}
	CHECK(reads == 2);

	// Another key ID: read once, then kept
	channel_t kw2 = chan(CODEPLUG_KIND_DMR_KW_SCR, DMR_PRIVACY_KENWOOD_SCR, 2);
	CHECK(radio_priv_configured(&kw2, &k) && k.key == 1029 && reads == 3);
	CHECK(radio_priv_configured(&kw2, &k) && reads == 3);

	// A key gone: the voice setup sees it, and the ticks follow without reading
	stored = 0;
	CHECK(!radio_priv_configure(&kw2, &k) && reads == 4);
	k.type = DMR_PRIVACY_OFF;
	k.key = 7;
	CHECK(!radio_priv_configured(&kw2, &k) && k.key == 7 && reads == 4);	// untouched on false
	stored = 1;
	CHECK(!radio_priv_configured(&kw2, &k) && reads == 4);	// until the voice setup reads again
	CHECK(radio_priv_configure(&kw2, &k) && radio_priv_configured(&kw2, &k) && k.key == 1029 && reads == 5);

	// Not a privacy channel, or no scheme chosen: no read
	channel_t plain = chan(0, DMR_PRIVACY_KENWOOD_SCR, 1);
	channel_t none = chan(CODEPLUG_KIND_DMR_BASIC_PRIVACY, 0, 1);
	CHECK(!radio_priv_configured(&plain, &k) && !radio_priv_configure(&none, &k) && reads == 5);

	// Hytera BP: the traffic key's octets as they are (5 or 16), never a 16-bit value; any other length refused
	channel_t h40 = chan(CODEPLUG_KIND_DMR_BASIC_PRIVACY, DMR_PRIVACY_HYTERA_BP, 1);
	channel_t h128 = chan(CODEPLUG_KIND_DMR_BASIC_PRIVACY, DMR_PRIVACY_HYTERA_BP, 2);
	channel_t hbad = chan(CODEPLUG_KIND_DMR_BASIC_PRIVACY, DMR_PRIVACY_HYTERA_BP, 3);
	CHECK(radio_priv_configure(&h40, &k) && k.type == DMR_PRIVACY_HYTERA_BP && k.wide_len == 5 && k.wide[0] == 0x12 &&
	      k.wide[4] == 0x90 && k.key == 0);
	CHECK(radio_priv_configured(&h40, &k) && k.wide_len == 5 && k.wide[2] == 0x56);
	CHECK(radio_priv_configure(&h128, &k) && k.wide_len == 16 && k.wide[15] == 0xAF);
	k.type = DMR_PRIVACY_OFF;
	CHECK(!radio_priv_configure(&hbad, &k) && k.type == DMR_PRIVACY_OFF);
#endif
	printf("radioPrivTest: %s\n", failures ? "FAILED" : "ok");
	return failures != 0;
}
