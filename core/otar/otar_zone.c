// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Zones over the air: see otar_zone.h (docs/spec/otar.md 47)
#include "config.h"
#if CONFIG_ZONE_SHARE	// the whole file: the segments are zone sharing's fragments
#include <string.h>
#include "otar/otar_zone.h"
#include "support/hkdf.h"

static void addr_octets(const otar_addr_t *a, uint8_t out[6])
{
	out[0] = (uint8_t)(a->src >> 16);
	out[1] = (uint8_t)(a->src >> 8);
	out[2] = (uint8_t)a->src;
	out[3] = (uint8_t)(a->dst >> 16);
	out[4] = (uint8_t)(a->dst >> 8);
	out[5] = (uint8_t)a->dst;
}

// The MAC as every OTAR message's (7): CMAC over the two DMR IDs and every octet before it, its first 8 octets
static void zone_mac(const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const uint8_t *buf, int n,
		     uint8_t out[OTAR_MAC])
{
	uint8_t ids[6], tag[OTAR_CMAC_LEN];
	addr_octets(a, ids);
	otar_cmac2(k_mac, ids, sizeof ids, buf, (size_t)n, tag);
	memcpy(out, tag, OTAR_MAC);
	crypto_wipe(tag, sizeof tag);
}

int otar_zone_seal(uint8_t *buf, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_zone_t *z)
{
	if (z->rec_len == 0 || z->rec_len > OTAR_ZONE_REC_MAX || z->net_id == 0 || z->rank > 4u)
		return 0;
	buf[0] = 'O';
	buf[1] = OTAR_VERSION;
	buf[2] = OTAR_ZONE;
	buf[3] = (uint8_t)(z->net_id >> 8);
	buf[4] = (uint8_t)z->net_id;
	buf[5] = (uint8_t)(z->msgnum >> 24);
	buf[6] = (uint8_t)(z->msgnum >> 16);
	buf[7] = (uint8_t)(z->msgnum >> 8);
	buf[8] = (uint8_t)z->msgnum;
	buf[9] = z->rank;
	buf[OTAR_HDR] = z->flags;
	buf[OTAR_HDR + 1u] = z->net_sys;
	int n = (int)OTAR_ZONE_PRE + z->rec_len;
	otar_body_crypt(a, k_mac, buf, &buf[OTAR_HDR], n - (int)OTAR_HDR);
	zone_mac(a, k_mac, buf, n, &buf[n]);
	return n + (int)OTAR_MAC;
}

bool otar_zone_peek(const uint8_t *buf, int len, otar_zone_t *z)
{
	memset(z, 0, sizeof *z);
	if (buf == NULL || len < (int)(OTAR_ZONE_PRE + 1u + OTAR_MAC) || len > (int)OTAR_ZONE_MAX || buf[0] != 'O' ||
	    buf[1] != OTAR_VERSION || buf[2] != OTAR_ZONE)
		return false;
	z->net_id = (uint16_t)((buf[3] << 8) | buf[4]);
	z->msgnum = ((uint32_t)buf[5] << 24) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 8) | buf[8];
	z->rank = buf[9];
	z->rec_len = (uint16_t)(len - (int)OTAR_ZONE_PRE - (int)OTAR_MAC);
	return z->net_id != 0 && z->rank <= 4u;
}

bool otar_zone_open(uint8_t *buf, int len, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], otar_zone_t *z)
{
	if (!otar_zone_peek(buf, len, z))
		return false;
	uint8_t want[OTAR_MAC];
	int n = len - (int)OTAR_MAC;
	zone_mac(a, k_mac, buf, n, want);
	bool ok = crypto_equal(want, &buf[n], OTAR_MAC);
	crypto_wipe(want, sizeof want);
	if (!ok)
		return false;
	otar_body_crypt(a, k_mac, buf, &buf[OTAR_HDR], n - (int)OTAR_HDR);
	z->flags = buf[OTAR_HDR];
	z->net_sys = buf[OTAR_HDR + 1u];
	if ((z->flags & (uint8_t)~OTAR_ZONE_PAIR) != 0u) {
		// Reserved bits set: refused whole, sealed again so the buffer is as it came
		otar_body_crypt(a, k_mac, buf, &buf[OTAR_HDR], n - (int)OTAR_HDR);
		return false;
	}
	return true;
}

int otar_zseg_count(int len)
{
	return zsFragmentCount(len);
}

int otar_zseg_header(uint8_t transfer, int len, int i, uint8_t out[OTAR_ZSEG_HDR], int *offset)
{
	out[0] = 'O';
	out[1] = OTAR_VERSION;
	out[2] = OTAR_ZSEG;
	return zsFragmentHeader(transfer, len, i, &out[OTAR_ZSEG_PRE], offset);
}

bool otar_zseg_parse(const uint8_t *msg, int len, zsMessage_t *m)
{
	memset(m, 0, sizeof *m);
	if (msg == NULL || len <= (int)OTAR_ZSEG_HDR || msg[0] != 'O' || msg[1] != OTAR_VERSION || msg[2] != OTAR_ZSEG)
		return false;
	return zsParseMessage(&msg[OTAR_ZSEG_PRE], len - (int)OTAR_ZSEG_PRE, m) && m->type == ZS_MSG_FRAGMENT;
}

#endif	// CONFIG_ZONE_SHARE
