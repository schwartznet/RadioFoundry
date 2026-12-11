// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Zones over the air (docs/spec/otar.md 47) in otarEngineTest: the ZONE and ZSEG messages (otar_zone.c, real), and the
// engine's half (ui_svc_otar_zone.c) with zone sharing's buffer, the codeplug's zones, the export, the import and the
// segments' transport faked here. Included by otarEngineTest.c before main; not a header of its own
#include "otar/otar_zone.h"
#include "codeplug/zone_import.h"
#include "dmr/zone_share_api.h"
#include "fuzz.h"

// The owed list's record as ui_svc_otar_zone.c keeps it (NZ_KEY): entries, the next slot, 4 names, then the entries
#define NZ_KEY		0x7E65u
#define NZ_KEY_OLD	0x7E00u	// where builds before 2026-12-05 kept it (moved at the start)
#define NZ_NAMES	2u
#define NZ_ENT		(NZ_NAMES + 4u * CODEPLUG_NAME_LEN)
#define NZ_REC_MAX	(NZ_ENT + OTAR_ROSTER_MAX * 4u)
static uint8_t owe_get(const uint8_t *b, uint32_t id)
{
	for (uint8_t e = 0; e < b[0]; e++) {
		const uint8_t *p = &b[NZ_ENT + 4u * e];
		if ((((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]) == id)
			return p[3];
	}
	return 0;
}

// --- the codeplug's zones: names only, and the record an export makes of each (a stand-in: the engine only reads its
// name; the import is faked too). zx_len: how long the record is
#define ZX_ZONES 3
static const char *zx_names[ZX_ZONES] = { "OPS", "SAR", "" };
static int zx_len = 700;
uint16_t codeplug_zone_count(void) { return ZX_ZONES; }
bool codeplug_zone_name(uint16_t i, char out[CODEPLUG_NAME_LEN + 1])
{
	if (i >= ZX_ZONES)
		return false;
	snprintf(out, CODEPLUG_NAME_LEN + 1, "%s", zx_names[i]);
	return true;
}
// A record's stand-in: zone sharing's header (version, length (2), zone ID (4), flags, counts (2), the name), then
// filler; an empty zone none
static int zx_record(uint16_t zone, uint8_t *out, int size, uint8_t *inc)
{
	if (zone >= ZX_ZONES || zx_names[zone][0] == 0 || size < zx_len)
		return 0;
	int nl = (int)strlen(zx_names[zone]);
	memset(out, 0, (size_t)zx_len);
	out[0] = 1;
	out[1] = (uint8_t)(zx_len >> 8);
	out[2] = (uint8_t)zx_len;
	out[8] = 12;	// channels
	out[10] = (uint8_t)nl;
	memcpy(&out[11], zx_names[zone], (size_t)nl);
	for (int i = 11 + nl; i < zx_len; i++)
		out[i] = (uint8_t)(i * 7);
	if (inc)
		*inc = 12;
	return zx_len;
}
static uint16_t zx_own_sys;
int zone_export_net(uint16_t zone, uint16_t own_sys, uint8_t *out, int size, uint8_t *included, uint8_t *net_sys)
{
	zx_own_sys = own_sys;
	*net_sys = 1;
	return zx_record(zone, out, size, included);
}
int zone_export_zone(uint16_t zone, uint8_t *out, int size, uint8_t *included)
{
	return zx_record(zone, out, size, included);
}

// --- the import (zone_import_net): counted, what it was given kept; zi_st what it says
static int zi_n;
static zone_import_status_t zi_st = ZI_OK;
static uint8_t zi_rec[ZS_RECORD_MAX];
static int zi_len;
static uint32_t zi_key;
static uint8_t zi_net_rec, zi_own;
zone_import_status_t zone_import_net(const uint8_t *record, int length, uint32_t key, uint8_t net_rec_sys,
				     uint8_t own_sys, settings_zs_import_t imports[SETTINGS_ZS_IMPORTS],
				     zone_import_result_t *res)
{
	(void)imports;
	zi_n++;
	memcpy(zi_rec, record, (size_t)length);
	zi_len = length;
	zi_key = key;
	zi_net_rec = net_rec_sys;
	zi_own = own_sys;
	memset(res, 0, sizeof *res);
	if (zi_st != ZI_OK)
		return zi_st;
	res->channels = 12;
	res->out_of_band = 1;
	res->updated = zi_n > 1;
	snprintf(res->name, sizeof res->name, "%.*s", record[10], &record[11]);
	return ZI_OK;
}

// --- zone sharing's buffer: a ZONE held for the engine (zs_deliver), the offers it makes
static uint8_t zs_buf[ZS_RECORD_MAX];
static struct { bool held; int len; uint32_t src, dst; bool group; } zs_in;
static int zs_offers, zs_offer_len, zs_frees;
static uint32_t zs_offer_src;
static bool zs_offer_group, zs_offers_off;
uint8_t *zone_share_sealed_buffer(void) { return zs_buf; }
void zone_share_sealed_done(void) { zs_frees++; }
bool zone_share_sealed_offer(uint32_t src, bool group, uint16_t at, uint16_t length)
{
	if (zs_offers_off) {
		zs_frees++;
		return false;
	}
	memmove(zs_buf, &zs_buf[at], length);
	zs_offers++;
	zs_offer_len = length;
	zs_offer_src = src;
	zs_offer_group = group;
	return true;
}
uint8_t *otar_zone_take(int *len, uint32_t *src, uint32_t *dst, bool *group)
{
	*len = zs_in.len;
	*src = zs_in.src;
	*dst = zs_in.dst;
	*group = zs_in.group;
	return zs_in.held ? zs_buf : NULL;
}
void otar_zone_done(bool offer)
{
	if (zs_in.held && !offer)
		zone_share_sealed_done();
	zs_in.held = false;
}
static void zs_deliver(uint32_t src, uint32_t dst, bool group, const uint8_t *z, int len)
{
	memcpy(zs_buf, z, (size_t)len);
	zs_in.held = true;
	zs_in.len = len;
	zs_in.src = src;
	zs_in.dst = dst;
	zs_in.group = group;
}

// --- the segments' transport: each ZONE the engine sends, whole; zsend_st what the transport says of the last
#define ZOUT_MAX 8
static struct { uint32_t dst; bool group; int len; uint8_t z[ZS_RECORD_MAX]; } zout[ZOUT_MAX];
static int zout_n;
static otar_send_state_t zsend_st = OTAR_SEND_SENT;
bool otar_zone_send(uint32_t dst, bool group, const uint8_t *zone, int len)
{
	if (zout_n < ZOUT_MAX) {
		zout[zout_n].dst = dst;
		zout[zout_n].group = group;
		zout[zout_n].len = len;
		memcpy(zout[zout_n].z, zone, (size_t)len);
		zout_n++;
	}
	return true;
}
otar_send_state_t otar_zone_send_state(void) { return zsend_st; }

bool storage_job_busy(void) { return job_fn != NULL; }

int codeplug_kv_get(uint16_t key, void *buf, uint16_t max)
{
	for (int i = 0; i < kv_n; i++)
		if (kv[i].key == key) {
			memcpy(buf, kv[i].v, kv[i].len < max ? kv[i].len : max);
			return kv[i].len;
		}
	return -1;
}

// A ZONE of zone `zone` from src to dst (a radio, or a talkgroup when group), sealed under km; pair: flagged so
static int zone_seal_as(uint32_t src, uint32_t dst, const uint8_t km[32], uint16_t zone, uint32_t msgnum, uint8_t rank,
			bool pair, uint8_t *out)
{
	otar_zone_t z;
	memset(&z, 0, sizeof z);
	uint8_t inc;
	z.rec_len = (uint16_t)zx_record(zone, &out[OTAR_ZONE_PRE], (int)OTAR_ZONE_REC_MAX, &inc);
	z.net_id = NET_ID;
	z.msgnum = msgnum;
	z.rank = rank;
	z.flags = pair ? OTAR_ZONE_PAIR : 0u;
	z.net_sys = 1;
	otar_addr_t a = { src, dst };
	return otar_zone_seal(out, &a, km, &z);
}

// The message itself: seal and open both ways, every octet guarded by the MAC, the addresses and the key bound in; the
// segments it goes in, reassembled by zone sharing's code, one lost, out of order, a duplicate
static void test_net_zone_msg(void)
{
	static uint8_t z[ZS_RECORD_MAX], keep[ZS_RECORD_MAX], rec[ZS_RECORD_MAX];
	uint8_t km[32], other[32];
	memset(km, 0x3C, sizeof km);
	memset(other, 0x3D, sizeof other);
	uint8_t inc;
	int rl = zx_record(0, rec, sizeof rec, &inc);
	int len = zone_seal_as(PEER_ID, ENGINE_ID, km, 0, 77, 1, true, z);
	CHECK(len == (int)OTAR_ZONE_PRE + rl + (int)OTAR_MAC);
	CHECK(memcmp(&z[OTAR_ZONE_PRE], rec, (size_t)rl) != 0);	// encrypted
	memcpy(keep, z, (size_t)len);
	otar_zone_t o;
	otar_addr_t a = { PEER_ID, ENGINE_ID }, wrong = { PEER_ID, OTHER_NC }, back = { ENGINE_ID, PEER_ID };
	CHECK(otar_zone_peek(z, len, &o) && o.net_id == NET_ID && o.msgnum == 77 && o.rank == 1 && o.rec_len == rl);
	CHECK(!otar_zone_open(z, len, &a, other, &o) && memcmp(z, keep, (size_t)len) == 0);	// another key: untouched
	CHECK(!otar_zone_open(z, len, &wrong, km, &o) && memcmp(z, keep, (size_t)len) == 0);	// another receiver
	CHECK(!otar_zone_open(z, len, &back, km, &o));						// the way back
	CHECK(otar_zone_open(z, len, &a, km, &o) && o.flags == OTAR_ZONE_PAIR && o.net_sys == 1 &&
	      memcmp(&z[OTAR_ZONE_PRE], rec, (size_t)rl) == 0);
	// A bit flipped anywhere (header, flags, record, MAC): refused, the buffer as it came
	static const int at[] = { 2, 5, 9, 10, 11, 12, 400, 699, 711, 719 };
	for (unsigned i = 0; i < sizeof at / sizeof at[0]; i++) {
		memcpy(z, keep, (size_t)len);
		z[at[i]] ^= 0x10u;
		CHECK(!otar_zone_open(z, len, &a, km, &o));
	}
	// Cut short or longer: refused
	memcpy(z, keep, (size_t)len);
	CHECK(!otar_zone_open(z, len - 1, &a, km, &o) && !otar_zone_open(z, len + 1, &a, km, &o));
	// Too long to seal, empty, or a message of another type, version, net: refused
	otar_zone_t big;
	memset(&big, 0, sizeof big);
	big.net_id = NET_ID;
	big.rec_len = OTAR_ZONE_REC_MAX + 1u;
	CHECK(otar_zone_seal(z, &a, km, &big) == 0);
	big.rec_len = 0;
	CHECK(otar_zone_seal(z, &a, km, &big) == 0);
	memcpy(z, keep, (size_t)len);
	z[1] = 3;
	CHECK(!otar_zone_peek(z, len, &o));
	z[1] = OTAR_VERSION;
	z[2] = OTAR_REKEY;
	CHECK(!otar_zone_peek(z, len, &o));
	// A reserved flag set under a valid MAC: refused
	otar_zone_t rz;
	memset(&rz, 0, sizeof rz);
	rz.net_id = NET_ID;
	rz.msgnum = 5;
	rz.flags = 0x80u;
	rz.rec_len = (uint16_t)zx_record(0, &z[OTAR_ZONE_PRE], (int)OTAR_ZONE_REC_MAX, &inc);
	int rlen = otar_zone_seal(z, &a, km, &rz);
	CHECK(rlen > 0 && !otar_zone_open(z, rlen, &a, km, &o));
	// The largest record: 1024 octets in all
	rz.flags = 0;
	rz.rec_len = OTAR_ZONE_REC_MAX;
	CHECK(otar_zone_seal(z, &a, km, &rz) == (int)OTAR_ZONE_MAX && otar_zone_open(z, OTAR_ZONE_MAX, &a, km, &o));

	// Segments: 720 octets in 3 (322, 322, 76), each a ZSEG zone sharing's code reassembles
	memcpy(z, keep, (size_t)len);
	CHECK(otar_zseg_count(len) == 3 && otar_zseg_count(0) == 0 && otar_zseg_count(OTAR_ZONE_MAX + 1) == 0);
	static uint8_t seg[3][OTAR_ZSEG_HDR + OTAR_ZSEG_CHUNK];
	int sl[3];
	for (int i = 0; i < 3; i++) {
		int off = 0;
		int n = otar_zseg_header(9, len, i, seg[i], &off);
		CHECK(n > 0 && off == i * (int)OTAR_ZSEG_CHUNK);
		memcpy(&seg[i][OTAR_ZSEG_HDR], &z[off], (size_t)n);
		sl[i] = (int)OTAR_ZSEG_HDR + n;
		CHECK(seg[i][0] == 'O' && seg[i][1] == OTAR_VERSION && seg[i][2] == OTAR_ZSEG);
	}
	CHECK(sl[0] > (int)OTAR_MSG_MAX);	// longer than any other OTAR message: an older build drops it
	otar_msg_t h;
	CHECK(!otar_peek(seg[2], sl[2], &h));	// and the short last one as a type it doesn't know
	static zsAssembly_t asmb;
	zsMessage_t m;
	uint32_t t = 1000;
	// In order: whole at the last
	zsAssemblyReset(&asmb);
	for (int i = 0; i < 3; i++) {
		CHECK(otar_zseg_parse(seg[i], sl[i], &m));
		zsAsmResult_t r = zsAssemble(&asmb, PEER_ID, &m, t);
		CHECK(r == (i < 2 ? ZS_ASM_TAKEN : ZS_ASM_DONE));
	}
	CHECK(asmb.length == len && memcmp(asmb.data, z, (size_t)len) == 0);
	// Out of order, a duplicate: whole once all are in
	zsAssemblyReset(&asmb);
	CHECK(otar_zseg_parse(seg[2], sl[2], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_TAKEN);
	CHECK(otar_zseg_parse(seg[0], sl[0], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_TAKEN);
	CHECK(otar_zseg_parse(seg[0], sl[0], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_DUPLICATE);
	CHECK(otar_zseg_parse(seg[1], sl[1], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_DONE);
	CHECK(memcmp(asmb.data, z, (size_t)len) == 0);
	// One lost: never whole; another sender meanwhile is busy; 30 s later the transfer is dropped and the next taken
	zsAssemblyReset(&asmb);
	CHECK(otar_zseg_parse(seg[0], sl[0], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_TAKEN);
	CHECK(otar_zseg_parse(seg[2], sl[2], &m) && zsAssemble(&asmb, PEER_ID, &m, t) == ZS_ASM_TAKEN);
	CHECK(otar_zseg_parse(seg[0], sl[0], &m) && zsAssemble(&asmb, OTHER_NC, &m, t + 1000) == ZS_ASM_BUSY);
	CHECK(otar_zseg_parse(seg[0], sl[0], &m) && zsAssemble(&asmb, OTHER_NC, &m, t + 31000) == ZS_ASM_TAKEN);
	// Not a ZSEG: zone sharing's own fragment, another version, a bare prefix
	CHECK(!otar_zseg_parse(&seg[0][OTAR_ZSEG_PRE], sl[0] - (int)OTAR_ZSEG_PRE, &m));
	seg[0][1] = 3;
	CHECK(!otar_zseg_parse(seg[0], sl[0], &m));
	seg[0][1] = OTAR_VERSION;
	CHECK(!otar_zseg_parse(seg[0], (int)OTAR_ZSEG_HDR, &m));
}

// The engine's ACK to `to` echoing `echo` (any message the engine sent), opened under km: the whole message
static bool ack_msg(uint32_t to, const uint8_t km[32], uint32_t echo, otar_msg_t *r)
{
	for (int i = 0; i < out_n; i++) {
		otar_addr_t a = { ENGINE_ID, to };
		if (outbox[i].dst == to && otar_open(outbox[i].m, outbox[i].len, &a, NULL, km, r) && r->type == OTAR_ACK &&
		    r->echo == echo)
			return true;
	}
	return false;
}

static void zs_reset(void)
{
	memset(&zs_in, 0, sizeof zs_in);
	zs_offers = zs_frees = 0;
	zs_offers_off = false;
	zi_n = 0;
	zi_st = ZI_OK;
	zout_n = 0;
	zsend_st = OTAR_SEND_SENT;
}

// The engine a member: net control 1's zone imported without asking and answered; the same again answered without a
// write; a backup net control's and any radio's under the group key offered; a wrong sender, a tampered or replayed
// ZONE taken by nothing
static void test_net_zone_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t nc2, m3, stranger;
	uint8_t nc2_pub[32], nc2_km[32], m3_pub[32], m3_km[32], s_pub[32], s_km[32];
	other_member(0, &nc2, nc2_pub, nc2_km);
	other_member(1, &m3, m3_pub, m3_km);
	other_member(2, &stranger, s_pub, s_km);
	roster_add(nc2, 2, nc2_pub);
	roster_add(m3, 0, m3_pub);
	otar_start(&keys, 0, 77);
	memset(tek[77].k, 0x77, 32);
	tek[77].used = true;
	keys.ks_active = 4;
	zs_reset();
	run(1000);
	out_n = 0;
	static uint8_t z[ZS_RECORD_MAX];
	int len;

	// Net control 1's: imported (the net system and this radio's own passed on), ACK STORED with the channels, the
	// banner; the buffer freed
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 0, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	uint8_t want[ZS_RECORD_MAX], inc;
	int rl = zx_record(0, want, sizeof want, &inc);
	otar_msg_t r;
	CHECK(zi_n == 1 && zi_len == rl && memcmp(zi_rec, want, (size_t)rl) == 0 && zi_net_rec == 1 && zi_own == 0 &&
	      zi_key != 0);
	CHECK(ack_msg(PEER_ID, kmac, peer_msgnum, &r) && r.result == OTAR_ACK_STORED && r.keyset == 12 && r.kcv[0] == 1 &&
	      r.kcv[1] == 0 && r.ckr == 0);
	CHECK(ev_last.kind == UI_EV_NET_ZONE && ev_last.ok && strcmp(ev_last.name, "OPS") == 0 && ev_last.index == 12);
	CHECK(!zs_in.held && zs_frees == 1);
	uint32_t key1 = zi_key;

	// The same zone again (its answer was lost; a new message number): answered STORED, nothing written
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 0, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 1 && ack_msg(PEER_ID, kmac, peer_msgnum, &r) && r.result == OTAR_ACK_STORED);

	// Another zone: imported under its own key; the import failing (no room): ACK couldn't store with the status
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 2 && zi_key != key1 && ack_msg(PEER_ID, kmac, peer_msgnum, &r) && r.result == OTAR_ACK_STORED);
	zi_st = ZI_NO_CHANNELS;
	zx_names[0] = "OPS2";
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 0, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 3 && ack_msg(PEER_ID, kmac, peer_msgnum, &r) && r.result == OTAR_ACK_STORE_FAILED &&
	      r.keyset == ZI_NO_CHANNELS);
	CHECK(ev_last.kind == UI_EV_NET_ZONE && !ev_last.ok);
	zi_st = ZI_OK;

	// The storage busy when it comes: the import runs once it is free, the answer after it
	job_hold = true;
	zx_names[0] = "OPS3";
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 0, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 3 && !ack_msg(PEER_ID, kmac, peer_msgnum, &r));
	job_release();
	run(500);
	CHECK(zi_n == 4 && ack_msg(PEER_ID, kmac, peer_msgnum, &r) && r.result == OTAR_ACK_STORED);
	zx_names[0] = "OPS";

	// Tampered: nothing imported, nothing answered, the buffer freed
	int frees = zs_frees, before = out_n;
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	z[300] ^= 1;
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && out_n == before && zs_frees == frees + 1 && zs_offers == 0);

	// Replayed (a message number already taken): not imported again
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, peer_msgnum - 1u, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && zs_offers == 0);

	// A wrong sender: a radio not on the roster, under its own pair keys; a member claiming the pair flag under the
	// group key; another net: nothing
	len = zone_seal_as(stranger, ENGINE_ID, s_km, 1, 5000, 1, true, z);
	zs_deliver(stranger, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && zs_offers == 0);
	uint8_t gk[32];
	otar_group_mac_key(tek[77].k, OTAR_GK_ZS, gk);
	len = zone_seal_as(m3, ENGINE_ID, gk, 1, 5001, 0, true, z);
	zs_deliver(m3, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && zs_offers == 0);
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	z[4] ^= 1;	// another net ID (the MAC would fail too: refused before)
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && zs_offers == 0);

	// A backup net control's: offered to the user (a share), answered ASKED, nothing imported
	before = out_n;
	len = zone_seal_as(nc2, ENGINE_ID, nc2_km, 1, 900, 2, true, z);
	zs_deliver(nc2, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && zs_offers == 1 && zs_offer_src == nc2 && !zs_offer_group && zs_offer_len == zx_len &&
	      memcmp(zs_buf, want, 14) != 0 && memcmp(&zs_buf[11], "SAR", 3) == 0);	// the record moved to the start
	CHECK(ack_of(nc2, nc2_km, 900) == OTAR_ACK_ASKED);

	// A member's, under the group key to the talkgroup: offered, not answered; the same again dropped
	before = out_n;
	len = zone_seal_as(m3, 9, gk, 0, 77, 0, false, z);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	CHECK(zs_offers == 2 && zs_offer_src == m3 && zs_offer_group && out_n == before && zi_n == 4);
	CHECK(memcmp(zs_buf, want, (size_t)rl) == 0);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	CHECK(zs_offers == 2);
	// ... to this radio alone, under the group key: offered too
	len = zone_seal_as(m3, ENGINE_ID, gk, 0, 78, 0, false, z);
	zs_deliver(m3, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zs_offers == 3 && !zs_offer_group);
	// Offers Off (Accept zone shares): dropped, the buffer freed
	zs_offers_off = true;
	frees = zs_frees;
	len = zone_seal_as(m3, 9, gk, 0, 79, 0, false, z);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	CHECK(zs_offers == 3 && zs_frees == frees + 1);
	zs_offers_off = false;
	// A group key from another key (a radio without the net's key): nothing
	uint8_t bad[32], bk[32];
	memset(bad, 0x55, sizeof bad);
	otar_group_mac_key(bad, OTAR_GK_ZS, bk);
	len = zone_seal_as(m3, 9, bk, 0, 80, 0, false, z);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	CHECK(zs_offers == 3);
	// The next keyset's key (a sender that changed over first): offered
	CHECK(otar_set_next(&keys, 1, 78, 0, false));
	memset(tek[78].k, 0x78, 32);
	tek[78].used = true;
	otar_group_mac_key(tek[78].k, OTAR_GK_ZS, bk);
	len = zone_seal_as(m3, 9, bk, 0, 81, 0, false, z);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	CHECK(zs_offers == 4);
	otar_clear_next(&keys);

	// Removed from the net: nothing taken from anyone
	live.otar_net.flags |= OTAR_NET_REMOVED;
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	zx_names[1] = "SAR2";
	len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	CHECK(zi_n == 4 && !zs_in.held);
	zx_names[1] = "SAR";
	live.otar_net.flags &= (uint8_t)~OTAR_NET_REMOVED;
}

// The engine net control 1: a zone to every member, one at a time under each pair's keys, ACKs counted, the ones not
// reached owed it over a restart and sent it after their HELLO is answered; one member alone; the transport failing
static void test_net_zone_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t m2;
	uint8_t m2_pub[32], m2_km[32];
	other_member(3, &m2, m2_pub, m2_km);
	roster_add(m2, 0, m2_pub);
	uint32_t gone;
	uint8_t g_pub[32], g_km[32];
	other_member(4, &gone, g_pub, g_km);
	roster_add(gone, 0, g_pub);
	otar_member_t rv;
	CHECK(otar_roster_find(gone, &rv));
	rv.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&rv));
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	dmr_channel("AES TEST", 464500000u, 1, 1);
	zs_reset();
	run(3000);
	out_n = 0;
	uint8_t total = 0;
	static uint8_t want[ZS_RECORD_MAX];
	uint8_t inc;
	int rl = zx_record(0, want, sizeof want, &inc);

	// Off DMR, an empty zone: refused; then every member: one run at a time
	view.ch.mode = RADIO_MODE_FM;
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_NOT_DMR);
	view.ch.mode = RADIO_MODE_DMR;
	CHECK(ui_svc_net_zone_send(v_now(), 2, 0, &total) == UI_NET_NOT_AES);
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_OK && total == 12 && ui_svc_net_zone_sending());
	CHECK(ui_svc_net_zone_send(v_now(), 1, 0, &total) == UI_NET_BUSY);
	run(500);
	// The first member's ZONE: sealed under its pair's keys, the net control's own OTAR system carried
	CHECK(zout_n == 1 && zout[0].dst == PEER_ID && !zout[0].group && zx_own_sys == 0);
	otar_zone_t o;
	otar_addr_t a = { ENGINE_ID, PEER_ID };
	CHECK(otar_zone_open(zout[0].z, zout[0].len, &a, kmac, &o) && o.flags == OTAR_ZONE_PAIR && o.rank == 1 &&
	      o.rec_len == rl && memcmp(&zout[0].z[OTAR_ZONE_PRE], want, (size_t)rl) == 0 && o.net_sys == 1);
	uint32_t num1 = o.msgnum;
	// While its ACK is awaited, nothing else goes (one answer awaited at a time)
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 0);
	// An ACK echoing another message: not the ZONE's, still awaited
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = num1 - 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(zout_n == 1 && ui_svc_net_zone_sending());
	// Its ACK: counted; the next member (the revoked one passed over) gets its own ZONE, under its own keys
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = num1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(100);
	run(1000);
	// The channel run waited its turn; it goes first now (its NETCHAN), the second ZONE after its ACK wait
	int k = zout_n;
	run(25000);
	CHECK(zout_n >= 2 && zout[1].dst == m2);
	otar_addr_t a2 = { ENGINE_ID, m2 };
	CHECK(otar_zone_open(zout[1].z, zout[1].len, &a2, m2_km, &o));
	(void)k;
	// No answer from it: tried 3 times, 30 s apart, then owed; the run's end said: 1 of 2, 1 owed
	// (each try waits its turn behind the channel run's own retries: one awaited answer at a time)
	run(130000);
	int tries = 0;
	for (int i = 0; i < zout_n; i++)
		tries += zout[i].dst == m2;
	CHECK(tries == 3 && !ui_svc_net_zone_sending());
	CHECK(ev_last.kind == UI_EV_NET_ZONE_SENT && strcmp(ev_last.name, "OPS") == 0 && ev_last.index == 1 &&
	      ev_last.id == 2 && ev_last.ms == 1 && !ev_last.ok);
	// Owed, in the codeplug: over a restart too
	uint8_t ow[NZ_REC_MAX];
	int ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ol == (int)NZ_ENT + 4 && ow[0] == 1 && owe_get(ow, m2) != 0 && owe_get(ow, PEER_ID) == 0 &&
	      memcmp(&ow[NZ_NAMES], "OPS", 3) == 0);
	// SAR to it alone, not answered either: it is owed both
	CHECK(ui_svc_net_zone_send(v_now(), 1, m2, &total) == UI_NET_OK);
	for (int i = 0; i < 300 && ui_svc_net_zone_sending(); i++)
		run(1000);	// its tries share the air with the channel run's own retries
	CHECK(!ui_svc_net_zone_sending() && ev_last.ms == 1);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ow[0] == 1 && owe_get(ow, m2) == 3 && memcmp(&ow[NZ_NAMES + CODEPLUG_NAME_LEN], "SAR", 3) == 0);
	live.otar_net.flags = 0;
	run(300);
	live.otar_net.flags = OTAR_NET_IN;
	run(3000);
	// Its HELLO answered: the zone follows, once the answer's own messages have gone
	zout_n = 0;
	out_n = 0;
	uint8_t hb[OTAR_MSG_MAX];
	deliver(m2, ENGINE_ID, false, hb, hello_from(m2, m2_km, 4, 700, hb));
	run(2000);
	CHECK(out_n >= 1 && zout_n == 0);
	run(20000);
	CHECK(zout_n == 1 && zout[0].dst == m2 && otar_zone_open(zout[0].z, zout[0].len, &a2, m2_km, &o) &&
	      memcmp(&zout[0].z[OTAR_ZONE_PRE], want, (size_t)rl) == 0);
	// Its ACK: no longer owed; no banner for a catch-up
	int evs = ev_n;
	otar_msg_t am;
	memset(&am, 0, sizeof am);
	am.net_id = NET_ID;
	am.msgnum = 701;
	am.result = OTAR_ACK_STORED;
	am.echo = o.msgnum;
	otar_addr_t ma = { m2, ENGINE_ID };
	int al = otar_ack_build(buf, &ma, m2_km, &am);
	deliver(m2, ENGINE_ID, false, buf, al);
	run(2000);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ol >= (int)NZ_ENT && owe_get(ow, m2) == 2 && ev_n == evs);
	// ... and the next zone it is owed goes at once: SAR
	CHECK(zout_n == 2 && zout[1].dst == m2 && otar_zone_open(zout[1].z, zout[1].len, &a2, m2_km, &o) &&
	      memcmp(&zout[1].z[OTAR_ZONE_PRE + 11], "SAR", 3) == 0);
	am.msgnum = 702;
	am.echo = o.msgnum;
	al = otar_ack_build(buf, &ma, m2_km, &am);
	deliver(m2, ENGINE_ID, false, buf, al);
	run(2000);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ol >= (int)NZ_ENT && ow[0] == 0 && owe_get(ow, m2) == 0 && ev_n == evs && zout_n == 2);

	// One member alone; the transport failing every try: owed after 3
	zout_n = 0;
	zsend_st = OTAR_SEND_FAILED;
	CHECK(ui_svc_net_zone_send(v_now(), 1, PEER_ID, &total) == UI_NET_OK);
	run(5000);
	CHECK(zout_n == 3 && !ui_svc_net_zone_sending() && ev_last.kind == UI_EV_NET_ZONE_SENT && ev_last.id == 1 &&
	      ev_last.ms == 1 && strcmp(ev_last.name, "SAR") == 0);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(owe_get(ow, PEER_ID) != 0);
	zsend_st = OTAR_SEND_SENT;
	// A zone the net control has since deleted is owed no more: the member's next HELLO sends nothing
	zx_names[1] = "";
	zout_n = 0;
	run(130000);	// past the answer's gap
	deliver(PEER_ID, ENGINE_ID, false, hb, hello_from(PEER_ID, kmac, 4, ++peer_msgnum, hb));
	run(30000);
	CHECK(zout_n == 0);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(owe_get(ow, PEER_ID) == 0);
	zx_names[1] = "SAR";

	// The member's answer refused (not managed, say): done, not owed
	zout_n = 0;
	CHECK(ui_svc_net_zone_send(v_now(), 0, PEER_ID, &total) == UI_NET_OK);
	run(500);
	CHECK(zout_n == 1 && otar_zone_open(zout[0].z, zout[0].len, &a, kmac, &o));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_REFUSED;
	m.echo = o.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(!ui_svc_net_zone_sending() && ev_last.kind == UI_EV_NET_ZONE_SENT && ev_last.index == 0 && ev_last.ms == 0);

	// Leave: the zones owed go with the net
	ui_svc_net_leave(v_now());
	run(500);
	ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ol < 0 || (ow[0] == 0 && ow[NZ_NAMES] == 0));
}

// A member sends a zone under the group key: to the talkgroup the channel calls, or one radio; none without the key
static void test_net_zone_member_send(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	memset(tek[77].k, 0x77, 32);
	tek[77].used = true;
	keys.ks_active = 4;
	zs_reset();
	dmr_channel("AES TEST", 464500000u, 1, 1);
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	run(3000);
	uint8_t total = 0, gk[32];
	otar_group_mac_key(tek[77].k, OTAR_GK_ZS, gk);
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_OK && total == 12 && !ui_svc_net_zone_sending());
	CHECK(zout_n == 1 && zout[0].dst == 9 && zout[0].group);
	otar_zone_t o;
	otar_addr_t a = { ENGINE_ID, 9 };
	CHECK(otar_zone_open(zout[0].z, zout[0].len, &a, gk, &o) && o.flags == 0 && o.rank == 0);
	CHECK(ui_svc_net_zone_send(v_now(), 0, PEER_ID, &total) == UI_NET_OK && zout_n == 2 && zout[1].dst == PEER_ID &&
	      !zout[1].group);
	otar_addr_t b = { ENGINE_ID, PEER_ID };
	CHECK(otar_zone_open(zout[1].z, zout[1].len, &b, gk, &o));
	// Busy while the last send goes; a private call target for the whole net: no talkgroup; no key: refused
	zsend_st = OTAR_SEND_SENDING;
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_BUSY);
	zsend_st = OTAR_SEND_SENT;
	view.dmr.target_private = true;
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_NO_TG);
	view.dmr.target_private = false;
	tek[77].used = false;
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_NOT_MANAGED);
	tek[77].used = true;
	// Out of the net: nothing
	ui_svc_net_leave(v_now());
	run(500);
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total) == UI_NET_NO_MEMBER);
}

// Mutated ZONEs from the air (fuzz.h): whatever arrives, from net control 1 under the pair's keys or from a member
// under the group key, to this radio or the talkgroup, cut short, grown, bits flipped, nothing is imported or offered
// unless the message is the one sealed, zone sharing's buffer is always given back, and the engine still takes the
// real one after. Under make SANITIZE=1 the memory checks run too (RFOUNDRY_FUZZ_ITERS for longer runs)
static void test_net_zone_fuzz(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t m3;
	uint8_t m3_pub[32], m3_km[32];
	other_member(1, &m3, m3_pub, m3_km);
	roster_add(m3, 0, m3_pub);
	otar_start(&keys, 0, 77);
	memset(tek[77].k, 0x77, 32);
	tek[77].used = true;
	keys.ks_active = 4;
	zs_reset();
	run(1000);
	uint8_t gk[32];
	otar_group_mac_key(tek[77].k, OTAR_GK_ZS, gk);

	static uint8_t sealed[ZS_RECORD_MAX], z[ZS_RECORD_MAX];
	fuzz_t f;
	fuzz_init(&f, 0x2E5EEDu);
	int took_bad = 0, held = 0, real = 0;
	long iters = fuzz_iters(600);
	for (long i = 0; i < iters; i++) {
		bool from_nc = fuzz_below(&f, 2) == 0;
		bool group = !from_nc && fuzz_below(&f, 2) == 0;
		uint32_t src = from_nc ? PEER_ID : m3;
		uint32_t dst = group ? 9u : ENGINE_ID;
		uint32_t num = from_nc ? ++peer_msgnum : (uint32_t)(9000 + i);
		int len = zone_seal_as(src, dst, from_nc ? kmac : gk, (uint16_t)fuzz_below(&f, 2), num, from_nc ? 1 : 0,
				       from_nc, sealed);
		memcpy(z, sealed, (size_t)len);
		int n = fuzz_mutate(&f, z, len, (int)sizeof z);
		if (fuzz_below(&f, 8) == 0) {	// now and then plain noise behind a ZONE's first octets
			n = (int)fuzz_below(&f, sizeof z + 1);
			for (int k = 3; k < n; k++)
				z[k] = (uint8_t)fuzz_next(&f);
		}
		bool same = n == len && memcmp(z, sealed, (size_t)len) == 0;
		int imports = zi_n, offers = zs_offers;
		zs_deliver(src, dst, group, z, n);
		run(300);
		if (!same && (zi_n != imports || zs_offers != offers))
			took_bad++;
		if (zs_in.held)
			held++;
		zs_in.held = false;
	}
	CHECK(took_bad == 0);
	CHECK(held == 0);

	// Still working: net control 1's real one imported, a member's real one offered
	int imports = zi_n, offers = zs_offers;
	int len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 0, ++peer_msgnum, 1, true, z);
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(500);
	real += zi_n == imports + 1;
	len = zone_seal_as(m3, 9, gk, 1, 99999, 0, false, z);
	zs_deliver(m3, 9, true, z, len);
	run(500);
	real += zs_offers == offers + 1;
	CHECK(real == 2 && !zs_in.held);
}

// What the code review found (otar.md 47.4): a catch-up whose member's entry was replaced by one owed the same zone
// still saved (and not sent again); a catch-up waits for the owed list's save before reading it again; a net control
// demoted mid-run ends it; a zone deleted mid-run is never sent in its place; leaving while an import runs keeps
// zone sharing's buffer until the import is done, then lets it go, the old net's answer not sent
static uint8_t total_dummy;
static void test_net_zone_review(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t m2;
	uint8_t m2_pub[32], m2_km[32];
	other_member(3, &m2, m2_pub, m2_km);
	roster_add(m2, 0, m2_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	dmr_channel("AES TEST", 464500000u, 1, 1);
	zs_reset();
	run(3000);

	// Both owed OPS (slot 0), the HELLO's member first: entries [PEER_ID 1, m2 1]
	uint8_t ow[NZ_REC_MAX];
	memset(ow, 0, sizeof ow);
	ow[0] = 2;
	ow[1] = 1;
	memcpy(&ow[NZ_NAMES], "OPS", 3);
	uint8_t *e = &ow[NZ_ENT];
	e[0] = (uint8_t)(PEER_ID >> 16); e[1] = (uint8_t)(PEER_ID >> 8); e[2] = (uint8_t)PEER_ID; e[3] = 1;
	e[4] = (uint8_t)(m2 >> 16); e[5] = (uint8_t)(m2 >> 8); e[6] = (uint8_t)m2; e[7] = 1;
	CHECK(codeplug_kv_set(NZ_KEY, ow, (uint16_t)(NZ_ENT + 8u)));
	zout_n = 0;
	uint8_t hb[OTAR_MSG_MAX], buf[OTAR_MSG_MAX];
	deliver(PEER_ID, ENGINE_ID, false, hb, hello_from(PEER_ID, kmac, 4, ++peer_msgnum, hb));
	run(25000);
	otar_zone_t o;
	otar_addr_t a = { ENGINE_ID, PEER_ID };
	CHECK(zout_n == 1 && zout[0].dst == PEER_ID && otar_zone_open(zout[0].z, zout[0].len, &a, kmac, &o));
	// Its ACK, the owed list's save held by a busy storage: nothing read or sent meanwhile
	job_hold = true;
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = o.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(20000);
	CHECK(zout_n == 1 && job_fn != NULL);
	job_release();
	run(30000);
	int ol = codeplug_kv_get(NZ_KEY, ow, sizeof ow);
	CHECK(ol == (int)NZ_ENT + 4 && ow[0] == 1 && owe_get(ow, PEER_ID) == 0 && owe_get(ow, m2) == 1);
	CHECK(zout_n == 1);	// OPS isn't sent to it again

	// Every member, OPS moved to the second place after the first's ACK: m2 still gets OPS, not what took its place;
	// then OPS deleted while m2's answer is awaited: its next try sends nothing and the run ends
	CHECK(ui_svc_net_zone_send(v_now(), 0, 0, &total_dummy) == UI_NET_OK);
	zout_n = 0;
	run(500);
	CHECK(zout_n == 1 && zout[0].dst == PEER_ID && otar_zone_open(zout[0].z, zout[0].len, &a, kmac, &o));
	zx_names[0] = "XX";
	zx_names[1] = "OPS";
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = o.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	for (int i = 0; i < 60 && zout_n < 2; i++)
		run(1000);
	otar_addr_t a2 = { ENGINE_ID, m2 };
	CHECK(zout_n == 2 && zout[1].dst == m2 && otar_zone_open(zout[1].z, zout[1].len, &a2, m2_km, &o) &&
	      memcmp(&zout[1].z[OTAR_ZONE_PRE + 11], "OPS", 3) == 0);
	zx_names[1] = "";
	run(120000);
	CHECK(zout_n == 2 && !ui_svc_net_zone_sending() && ev_last.kind == UI_EV_NET_ZONE_SENT && ev_last.index == 1);
	zx_names[0] = "OPS";
	zx_names[1] = "SAR";

	// Demoted mid-run: it ends, and a new one can start once a net control again
	CHECK(ui_svc_net_zone_send(v_now(), 1, m2, &total_dummy) == UI_NET_OK);
	run(500);
	live.otar_net.rank = 0;
	run(1000);
	CHECK(!ui_svc_net_zone_sending());
	live.otar_net.rank = 1;
	run(1000);
	CHECK(ui_svc_net_zone_send(v_now(), 1, m2, &total_dummy) == UI_NET_OK);
	run(500);
	live.otar_net.rank = 0;
	run(1000);

	// A member: net control 1's ZONE being imported (the storage busy) when it leaves
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	memset(tek[77].k, 0x77, 32);
	tek[77].used = true;
	keys.ks_active = 4;
	zs_reset();
	run(1000);
	static uint8_t z[ZS_RECORD_MAX];
	zx_names[1] = "LEAVE";	// not the zone last imported (that one is answered without a write)
	int len = zone_seal_as(PEER_ID, ENGINE_ID, kmac, 1, ++peer_msgnum, 1, true, z);
	zx_names[1] = "SAR";
	job_hold = true;
	zs_deliver(PEER_ID, ENGINE_ID, false, z, len);
	run(300);
	CHECK(job_fn != NULL && zs_in.held && zi_n == 0);
	live.otar_net.flags = 0;
	run(1000);
	CHECK(zs_in.held);	// the import still reads it
	out_n = 0;
	job_release();
	run(1000);
	CHECK(zi_n == 1 && !zs_in.held && out_n == 0);
	live.otar_net.flags = OTAR_NET_IN;
	run(3000);
}

// The owed list a build before 2026-12-05 kept at 0x7E00, member name slot 0, moved to NZ_KEY as the radio is in its
// net (after the start, or a join) and removed there; a name record at 0x7E01 (13 octets at most) left alone
static void test_nz_migrate(void)
{
	setup(0);
	uint8_t ow[NZ_ENT + 4];
	memset(ow, 0, sizeof ow);
	ow[0] = 1;
	ow[NZ_ENT + 2] = 0x42;	// one entry: a member and its bits
	ow[NZ_ENT + 3] = 1;
	CHECK(codeplug_kv_set(NZ_KEY_OLD, ow, sizeof ow));
	uint8_t name[6] = { 0x47, 0x51, 0x9F, 'A', 'H', 'T' };
	CHECK(codeplug_kv_set(0x7E01, name, sizeof name));
	uint8_t ow2[NZ_ENT];
	memset(ow2, 0, sizeof ow2);
	CHECK(codeplug_kv_set(0x7E60, ow2, sizeof ow2));	// secure net's builds' place: removed, the first one kept
	run(1000);
	uint8_t b[NZ_ENT + 8];
	CHECK(codeplug_kv_get(NZ_KEY_OLD, b, sizeof b) < 0);
	CHECK(codeplug_kv_get(NZ_KEY, b, sizeof b) == (int)sizeof ow && memcmp(b, ow, sizeof ow) == 0);
	CHECK(codeplug_kv_get(0x7E01, b, sizeof b) == (int)sizeof name);
	CHECK(codeplug_kv_get(0x7E60, b, sizeof b) < 0);
}
