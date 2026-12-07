// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR on the data service: the UDP port, the air queue, the messages held for the UI task (otar/otar_api.h)
#include "config.h"
#if CONFIG_OTAR	// the whole file
#include <string.h>
#include "otar/otar_api.h"
#include "dmr/dmrAirQueue.h"
#include "dmr/dmrDataService.h"
#include "dmr/dmrData.h"
#include "otar/otar_zone.h"
#if CONFIG_ZONE_SHARE
#include "dmr/zone_share_api.h"
#endif

// OTAR goes in the clear on an AES channel (dmrDataUdpClear): its messages are encrypted and MACed themselves
_Static_assert(OTAR_PORT == DMR_UDP_PORT_OTAR, "OTAR's port is the data layer's clear one");

#define UDP_HEADER	8

// Written by the radio task (the data service's receive path), read by the UI task, both under the data service's lock
static struct {
	uint8_t len;		// 0: free
	bool group;
	uint32_t src, dst;
	uint8_t msg[OTAR_MSG_MAX];
} held[OTAR_HELD];
static volatile bool open_rx;
static volatile uint8_t send_state = OTAR_SEND_IDLE;
static otar_svc_stats_t stats;

#if CONFIG_ZONE_SHARE
// A ZONE's segments (otar.md 47): one send at a time, its items tagged ZSEG_TAG | transfer; the end in zsend_state.
// A ZONE received: reassembled in zone sharing's buffer (zone_share_sealed_*), then held for the UI task until it
// says it is done with it (otar_zone_done)
#define ZSEG_TAG	0x100u
static volatile uint8_t zsend_state = OTAR_SEND_IDLE;
static uint8_t zsend_left, zsend_transfer;
static struct {
	bool held;
	bool group;
	uint32_t src, dst;
	uint16_t len;
} zin;

static void zone_done(const airqItem_t *item, airqResult_t result)
{
	if (zsend_state != OTAR_SEND_SENDING || item->tag != (ZSEG_TAG | zsend_transfer))
		return;
	if (result != AIRQ_SENT) {
		airqCancel(AIRQ_OWNER_OTAR, item->tag);	// the rest is no use without this one
		stats.zone_failed++;
		zsend_state = OTAR_SEND_FAILED;
	} else if (--zsend_left == 0) {
		stats.zone_sent++;
		zsend_state = OTAR_SEND_SENT;
	}
}
#endif

static void send_done(const airqItem_t *item, airqResult_t result)
{
#if CONFIG_ZONE_SHARE
	if (item->tag & ZSEG_TAG) {
		zone_done(item, result);
		return;
	}
#endif
	if (result == AIRQ_SENT) {
		stats.sent++;
		send_state = OTAR_SEND_SENT;
	} else {
		stats.send_failed++;
		send_state = OTAR_SEND_FAILED;
	}
}

void otar_svc_init(void)
{
	memset(held, 0, sizeof held);
	memset(&stats, 0, sizeof stats);
	stats.ack_last_result = 0xFFu;
	memset(stats.dbg, 0xFF, sizeof stats.dbg);
	stats.dbg[OTAR_DBG_APV_N] = 0;
	open_rx = false;
	send_state = OTAR_SEND_IDLE;
#if CONFIG_ZONE_SHARE
	zsend_state = OTAR_SEND_IDLE;
	memset(&zin, 0, sizeof zin);
#endif
	airqSetDone(AIRQ_OWNER_OTAR, send_done);
}

void otar_svc_open(bool open)
{
	if (open == open_rx)
		return;
	dmrDataServiceLock();
	open_rx = open;
	memset(held, 0, sizeof held);
	dmrDataServiceUnlock();
	if (!open) {
		airqCancel(AIRQ_OWNER_OTAR, 0);
#if CONFIG_ZONE_SHARE
		airqCancel(AIRQ_OWNER_OTAR, ZSEG_TAG | zsend_transfer);
		// (a ZONE held is the UI task's to let go: its import may be reading it, ui_svc_otar_zone.c nz_left)
#endif
	}
}

#if CONFIG_ZONE_SHARE
// The radio task: a ZSEG (otar.md 47.2), its fragment into zone sharing's buffer; a whole ZONE held for the UI task
static __attribute__((noinline)) void zseg_rx(uint32_t src, uint32_t dst, bool group, const uint8_t *payload,
					      int length)
{
	zsMessage_t m;
	stats.zseg_rx++;
	if (!otar_zseg_parse(payload, length, &m)) {
		stats.zseg_bad++;
		return;
	}
	uint16_t len = 0;
	switch (zone_share_sealed_assemble(src, &m, &len)) {
	case ZS_ASM_DONE:
		break;
	case ZS_ASM_BUSY:
		stats.zseg_busy++;
		return;
	case ZS_ASM_BAD:
		stats.zseg_bad++;
		return;
	default:
		return;
	}
	dmrDataServiceLock();
	zin.src = src;
	zin.dst = dst;
	zin.group = group;
	zin.len = len;
	zin.held = true;
	dmrDataServiceUnlock();
	stats.zone_rx++;
}

uint8_t *otar_zone_take(int *len, uint32_t *src, uint32_t *dst, bool *group)
{
	dmrDataServiceLock();
	bool h = zin.held;
	*len = zin.len;
	*src = zin.src;
	*dst = zin.dst;
	*group = zin.group;
	dmrDataServiceUnlock();
	return h ? zone_share_sealed_buffer() : NULL;
}

void otar_zone_done(bool offer)
{
	dmrDataServiceLock();
	bool h = zin.held;
	zin.held = false;
	dmrDataServiceUnlock();
	if (h && !offer)
		zone_share_sealed_done();
}

bool otar_zone_send(uint32_t dst, bool group, const uint8_t *zone, int len)
{
	int count = otar_zseg_count(len);
	if (dst == 0 || dst > 0xFFFFFFu || count == 0 || zsend_state == OTAR_SEND_SENDING)
		return false;
	uint8_t transfer = (uint8_t)(zsend_transfer + 1u);
	airqItem_t items[OTAR_ZSEG_SEND_MAX];
	uint8_t heads[OTAR_ZSEG_SEND_MAX][UDP_HEADER + OTAR_ZSEG_HDR];
	for (int i = 0; i < count; i++) {
		int offset = 0;
		int n = otar_zseg_header(transfer, len, i, &heads[i][UDP_HEADER], &offset);
		int u = UDP_HEADER + (int)OTAR_ZSEG_HDR + n;
		uint8_t *udp = heads[i];
		udp[0] = (uint8_t)(OTAR_PORT >> 8);
		udp[1] = (uint8_t)OTAR_PORT;
		udp[2] = (uint8_t)(OTAR_PORT >> 8);
		udp[3] = (uint8_t)OTAR_PORT;
		udp[4] = (uint8_t)(u >> 8);
		udp[5] = (uint8_t)u;
		udp[6] = 0;
		udp[7] = 0;
		items[i] = (airqItem_t){ .kind = AIRQ_IP, .owner = AIRQ_OWNER_OTAR, .protocol = DMR_IP_PROTO_UDP,
			.delivery = (group ? DMR_IPS_UNCONFIRMED : DMR_IPS_CONFIRMED) | DMR_IPS_SELF_PROTECTED,
			.dst = dst, .group = group, .tag = ZSEG_TAG | transfer, .waitMs = OTAR_SEND_WAIT_MS,
			.data = heads[i], .length = UDP_HEADER + OTAR_ZSEG_HDR, .tail = &zone[offset],
			.tailLength = (uint16_t)n };
	}
	zsend_transfer = transfer;
	zsend_left = (uint8_t)count;
	zsend_state = OTAR_SEND_SENDING;
	if (!airqPutBatch(items, count)) {
		zsend_state = OTAR_SEND_FAILED;
		return false;
	}
	return true;
}

otar_send_state_t otar_zone_send_state(void)
{
	return (otar_send_state_t)zsend_state;
}
#endif

// The radio task. Not inlined: the frame stays off handlePacket's deepest path (docs/dev/stack-check.md)
__attribute__((noinline)) void dmrDataServiceOtarRx(uint32_t src, uint32_t dst, bool group, const uint8_t *payload,
						    int length)
{
	stats.rx++;
	if (!open_rx) {
		stats.rx_closed++;
		return;
	}
#if CONFIG_ZONE_SHARE
	if (length > 2 && payload[2] == OTAR_ZSEG) {
		zseg_rx(src, dst, group, payload, length);
		return;
	}
#endif
	if (length < (int)OTAR_HDR || length > (int)OTAR_MSG_MAX)
		return;
	dmrDataServiceLock();
	int slot = -1;
	for (int i = 0; i < OTAR_HELD && slot < 0; i++)
		if (held[i].len == 0)
			slot = i;
	if (slot >= 0) {
		memcpy(held[slot].msg, payload, (size_t)length);
		held[slot].src = src;
		held[slot].dst = dst;
		held[slot].group = group;
		held[slot].len = (uint8_t)length;
	}
	dmrDataServiceUnlock();
	if (slot < 0)
		stats.rx_full++;
}

int otar_take(uint8_t out[OTAR_MSG_MAX], uint32_t *src, uint32_t *dst, bool *group)
{
	dmrDataServiceLock();
	int n = 0;
	for (int i = 0; i < OTAR_HELD && n == 0; i++) {
		if (held[i].len != 0) {
			n = held[i].len;
			memcpy(out, held[i].msg, (size_t)n);
			*src = held[i].src;
			*dst = held[i].dst;
			*group = held[i].group;
			memset(&held[i], 0, sizeof held[i]);
		}
	}
	dmrDataServiceUnlock();
	return n;
}

bool otar_send(uint32_t dst, bool group, const uint8_t *msg, int len)
{
	if (dst == 0 || dst > 0xFFFFFFu || len < 1 || len > (int)OTAR_MSG_MAX || send_state == OTAR_SEND_SENDING)
		return false;
	uint8_t udp[UDP_HEADER];
	int n = UDP_HEADER + len;
	udp[0] = (uint8_t)(OTAR_PORT >> 8);
	udp[1] = (uint8_t)OTAR_PORT;
	udp[2] = (uint8_t)(OTAR_PORT >> 8);
	udp[3] = (uint8_t)OTAR_PORT;
	udp[4] = (uint8_t)(n >> 8);
	udp[5] = (uint8_t)n;
	udp[6] = 0;
	udp[7] = 0;
	airqItem_t it = { .kind = AIRQ_IP, .owner = AIRQ_OWNER_OTAR, .protocol = DMR_IP_PROTO_UDP,
			  .delivery = (group ? DMR_IPS_UNCONFIRMED : DMR_IPS_CONFIRMED) | DMR_IPS_SELF_PROTECTED, .dst = dst, .group = group,
			  .waitMs = OTAR_SEND_WAIT_MS, .data = udp, .length = UDP_HEADER, .tail = msg,
			  .tailLength = (uint16_t)len };
	send_state = OTAR_SEND_SENDING;
	if (!airqPut(&it)) {
		send_state = OTAR_SEND_FAILED;
		return false;
	}
	return true;
}

otar_send_state_t otar_send_state(void)
{
	return (otar_send_state_t)send_state;
}

void otar_note_dbg(unsigned slot, uint8_t v)
{
	if (slot < sizeof stats.dbg)
		stats.dbg[slot] = v;
}

void otar_note_ack(otar_ack_note_t what, uint8_t result)
{
	if (what >= OTAR_AN_COUNT)
		return;
	if (stats.ack[what] != 0xFFFFu)
		stats.ack[what]++;
	if (what == OTAR_AN_COUNTED)
		stats.ack_last_result = result;
}

void otar_get_stats(otar_svc_stats_t *out)
{
	*out = stats;
}

#endif	// CONFIG_OTAR
