// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Zones over the air (docs/spec/otar.md 47): a zone-share record sealed the OTAR way (ZONE, type 20, up to 1024 octets)
// and the segments that carry it (ZSEG, type 19), zone sharing's fragments behind an OTAR prefix.
// Pure: no RTOS, no allocation. The record is sealed and opened in place in the caller's buffer
#ifndef RFOUNDRY_OTAR_ZONE_H
#define RFOUNDRY_OTAR_ZONE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "otar/otar_msg.h"
#include "dmr/zoneShare.h"

#define OTAR_ZONE_MAX		ZS_RECORD_MAX	// a whole ZONE: zone sharing's reassembly buffer holds it
#define OTAR_ZONE_PRE		(OTAR_HDR + 2u)	// header, flags, net system: the record starts here
#define OTAR_ZONE_REC_MAX	(OTAR_ZONE_MAX - OTAR_ZONE_PRE - OTAR_MAC)	// 1004
#define OTAR_ZONE_PAIR		0x01u	// ZONE flags: sealed under the pair's keys (clear: the group key)
#define OTAR_GK_ZS		"zs"	// the group key's label (7.3)
#define OTAR_ZSEG_PRE		3u	// 'O', version, type: then zone sharing's fragment message (zone-share.md 3.1)
#define OTAR_ZSEG_HDR		(OTAR_ZSEG_PRE + ZS_MSG_HEADER)	// 9
#define OTAR_ZSEG_CHUNK		ZS_SEND_CHUNK
#define OTAR_ZSEG_SEND_MAX	ZS_SEND_FRAGMENTS_MAX

typedef struct {
	uint16_t net_id;
	uint32_t msgnum;
	uint8_t rank;		// the sender's
	uint8_t flags;		// OTAR_ZONE_*
	uint8_t net_sys;	// the record's system that is the sender's OTAR system, 1-based; 0 none
	uint16_t rec_len;	// the record: buf[OTAR_ZONE_PRE ..]
} otar_zone_t;

// Seal the record the caller put at buf[OTAR_ZONE_PRE], z->rec_len octets (1 to OTAR_ZONE_REC_MAX), in place: header,
// flags, net system, body encrypted, MAC appended. The ZONE's length, 0 for a bad length
int otar_zone_seal(uint8_t *buf, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_zone_t *z);
// The header of a ZONE (no MAC checked): false when it isn't one of this version, or its length is out of range
bool otar_zone_peek(const uint8_t *buf, int len, otar_zone_t *z);
// Check the MAC under k_mac and decrypt in place: the record is then at buf[OTAR_ZONE_PRE], z->rec_len octets. False
// (buf unchanged) for a bad MAC or a malformed ZONE
bool otar_zone_open(uint8_t *buf, int len, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], otar_zone_t *z);

// ZSEG: the headers of segment i of a ZONE of len octets in transfer `transfer` into out (OTAR_ZSEG_HDR octets); its
// chunk's offset in *offset and length returned (0: no such segment). Inline: the transport (otar_svc.c) uses them,
// and builds without OTAR's cryptography link it
static inline int otar_zseg_header(uint8_t transfer, int len, int i, uint8_t out[OTAR_ZSEG_HDR], int *offset)
{
	out[0] = 'O';
	out[1] = OTAR_VERSION;
	out[2] = OTAR_ZSEG;
	return zsFragmentHeader(transfer, len, i, &out[OTAR_ZSEG_PRE], offset);
}
// How many segments a ZONE of len octets goes in (0: too long or empty)
static inline int otar_zseg_count(int len)
{
	return zsFragmentCount(len);
}
// A ZSEG received, as zone sharing's fragment message for zsAssemble: false when it isn't a ZSEG of this version or
// its fragment fields are out of range
static inline bool otar_zseg_parse(const uint8_t *msg, int len, zsMessage_t *m)
{
	if (msg == NULL || len <= (int)OTAR_ZSEG_HDR || msg[0] != 'O' || msg[1] != OTAR_VERSION || msg[2] != OTAR_ZSEG) {
		m->type = 0;
		return false;
	}
	return zsParseMessage(&msg[OTAR_ZSEG_PRE], len - (int)OTAR_ZSEG_PRE, m) && m->type == ZS_MSG_FRAGMENT;
}

#endif
