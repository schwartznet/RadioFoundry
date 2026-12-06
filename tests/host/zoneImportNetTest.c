// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The net's zone (docs/spec/otar.md 47.5) through zone sharing's import (zone_import_net) and export (zone_export_net)
// on the simulated flash of zoneImportTest, whose fixtures and checks this file reuses (its own tests run first): the
// zone of the record's name, the net's copy whole, the user's channels out of the zone but kept, transmit as sent where
// the bands allow it, an update by the same name, and (with the modes part) the sender's OTAR system carried as its
// identity and put on the receiver's own
#define main zone_import_upstream_main
#include "zoneImportTest.c"
#undef main
#include "fuzz.h"

#define NET_KEY	0xFF8B1601u

// A record of three: a simplex channel that may transmit, one the sender keeps receive only, one whose transmit
// frequency is outside this radio's bands (rx 478 MHz, tx 483 MHz)
static int net_record(const char *name, bool third, uint8_t *out)
{
	zsWriter_t w;
	zsChannel_t z;
	zsContact_t c;

	zsWriterBegin(&w, out, ZS_RECORD_MAX, 0x1234, 0, name);
	c = zct("Net TG", 9, ZS_CONTACT_GROUP);
	zsWriterContact(&w, &c);
	z = zch("Net 1", 464500000, 0, true, 1);
	zsWriterChannel(&w, &z);
	z = zch("Listen", 462000000, 0, true, 1);
	z.rxOnly = true;
	zsWriterChannel(&w, &z);
	if (third) {
		z = zch("Edge", 478000000, 5000000, true, 1);
		zsWriterChannel(&w, &z);
	}
	int n = zsWriterEnd(&w);

	CHECK(n > 0);
	return n;
}

static bool zone_named(const char *name, zone_t *z, uint16_t *at)
{
	for (uint16_t i = 0; i < codeplug_zone_count(); i++) {
		if (codeplug_zone(i, z) && strcmp(z->name, name) == 0) {
			*at = i;
			return true;
		}
	}
	return false;
}

static void test_net_new_and_update(void)
{
	zone_import_result_t res;
	zone_t z;
	channel_t ch;
	uint16_t at;

	fresh();
	with_zones();
	int len = net_record("OPS", true, recbuf);

	// New: a zone of the record's name, as it is (no " 2"); transmit as sent within the bands
	CHECK(zone_import_net(recbuf, len, NET_KEY, 0, CODEPLUG_SYSTEM_NONE, imports, &res) == ZI_OK && res.channels == 3 &&
	      !res.updated && strcmp(res.name, "OPS") == 0);
	CHECK(zone_named("OPS", &z, &at) && z.count == 3);
	CHECK(codeplug_channel(z.channels[0], &ch) && strcmp(ch.name, "Net 1") == 0 && !ch.rx_only);
	CHECK(codeplug_channel(z.channels[1], &ch) && strcmp(ch.name, "Listen") == 0 && ch.rx_only);
	CHECK(codeplug_channel(z.channels[2], &ch) && strcmp(ch.name, "Edge") == 0 && ch.rx_only);	// tx out of band
	CHECK(imports[0].key == NET_KEY && imports[0].count == 3);
	// A zone share of the same record stays receive only (zone-share.md 5.3): the net's mode ends with its import
	CHECK(zone_import_zone(recbuf, len, 77, imports, &res) == ZI_OK && strcmp(res.name, "OPS 2") == 0);
	CHECK(zone_named("OPS 2", &z, &at) && codeplug_channel(z.channels[0], &ch) && ch.rx_only);

	// The user adds a channel of their own at the end of OPS
	CHECK(zone_named("OPS", &z, &at));
	uint16_t at_before = at, old_edge = z.channels[2];
	channel_t mine = make("Mine", 146520000, 146520000, false);
	uint16_t mine_n = codeplug_free_channel();
	CHECK(mine_n != 0 && codeplug_set_channel(mine_n, &mine));
	z.channels[z.count++] = mine_n;
	CHECK(codeplug_set_zone(at, &z));
	int before = used_channels();

	// The net's copy again, without Edge: the zone is exactly the copy, in place (same index); the earlier copy's
	// channels no zone holds are deleted (Edge too), the user's own is out of the zone but kept
	len = net_record("OPS", false, recbuf);
	CHECK(zone_import_net(recbuf, len, NET_KEY, 0, CODEPLUG_SYSTEM_NONE, imports, &res) == ZI_OK && res.updated &&
	      res.channels == 2 && res.zone == at_before);
	CHECK(zone_named("OPS", &z, &at) && at == at_before && z.count == 2);
	CHECK(codeplug_channel(z.channels[0], &ch) && strcmp(ch.name, "Net 1") == 0 && !ch.rx_only);
	CHECK(codeplug_channel(mine_n, &ch) && strcmp(ch.name, "Mine") == 0);	// kept
	for (uint16_t k = 0; k < z.count; k++) {
		CHECK(z.channels[k] != mine_n);
	}
	CHECK(!codeplug_channel(old_edge, &ch) && used_channels() == before - 3 + 2);

	// The user turns transmit off on the net's Net 1: the next copy can't tell that channel is the net's any more, so
	// it is kept (out of the zone), never deleted; the unchanged Listen is replaced; the zone is the copy again
	uint16_t old_net1 = z.channels[0];
	CHECK(codeplug_channel(old_net1, &ch));
	ch.rx_only = true;
	CHECK(codeplug_set_channel(old_net1, &ch));
	before = used_channels();
	CHECK(zone_import_net(recbuf, len, NET_KEY, 0, CODEPLUG_SYSTEM_NONE, imports, &res) == ZI_OK && res.updated);
	CHECK(zone_named("OPS", &z, &at) && z.count == 2 && z.channels[0] != old_net1);
	CHECK(codeplug_channel(z.channels[0], &ch) && !ch.rx_only);
	CHECK(codeplug_channel(old_net1, &ch) && ch.rx_only && used_channels() == before - 1 + 2);
}

// The user's own zone of the name, never imported before: it becomes the net's copy; its channels are kept
static void test_net_takes_named_zone(void)
{
	zone_import_result_t res;
	zone_t z;
	channel_t ch;
	uint16_t at;

	fresh();
	with_zones();
	channel_t own = make("Their own", 146400000, 146400000, false);
	CHECK(codeplug_set_channel(2, &own));
	memset(&z, 0, sizeof(z));
	strcpy(z.name, "OPS");
	z.count = 1;
	z.channels[0] = 2;
	CHECK(codeplug_set_zone(1, &z));
	int len = net_record("OPS", true, recbuf);
	CHECK(zone_import_net(recbuf, len, NET_KEY, 0, CODEPLUG_SYSTEM_NONE, imports, &res) == ZI_OK && res.updated &&
	      res.zone == 1);
	CHECK(zone_named("OPS", &z, &at) && at == 1 && z.count == 3 && z.channels[0] != 2);
	CHECK(codeplug_channel(2, &ch) && strcmp(ch.name, "Their own") == 0);
	CHECK(codeplug_zone_count() == 2);	// no second OPS
	// Not in band at all: refused, nothing written
	fresh();
	with_zones();
	zsWriter_t w;
	zsChannel_t c = zch("Far", 902000000, 0, true, 0);
	zsWriterBegin(&w, recbuf, ZS_RECORD_MAX, 1, 0, "FAR");
	zsWriterChannel(&w, &c);
	len = zsWriterEnd(&w);
	CHECK(zone_import_net(recbuf, len, NET_KEY, 0, CODEPLUG_SYSTEM_NONE, imports, &res) == ZI_NONE_IN_BAND);
	CHECK(codeplug_zone_count() == 1);
}

#if CONFIG_ZONE_SHARE_MODES
// The sender's OTAR system (here "Private", sharing off) goes as its identity alone, never its block, entries or
// secret; the receiver puts its channel on its own OTAR system, transmit kept. Other systems follow zone sharing's rules
static void test_net_system(void)
{
	zone_import_result_t res;
	zsRecord_t rec;
	zsSystem_t s;
	zsTag_t t;
	uint8_t included = 0, net_sys = 0;
	static uint8_t sent[ZS_RECORD_MAX];

	modes_zone();
	int plain = zone_export_zone(0, recbuf, sizeof(recbuf), &included);
	CHECK(plain > 0 && zsParse(recbuf, plain, &rec) && rec.systems == 2);	// a share leaves Private out
	int len = zone_export_net(0, 2, sent, sizeof(sent), &included, &net_sys);
	CHECK(len > plain && zsParse(sent, len, &rec) && rec.systems == 3 && net_sys == 3);
	CHECK(zsSystemAt(&rec, 2, &s) && s.type == 1 && s.level == ZS_LEVEL_IDENTITY && s.blockLen == 2 &&
	      s.entries == 0 && s.secretLen == 0);
	CHECK(zsTagAt(&rec, 2, &t) && t.channel == 4 && t.system == 3);
	// The net's system shared whole on the sender (County: block, entries, a secret): still its identity alone
	uint8_t county = 0;
	int cl = zone_export_net(0, 0, recbuf, sizeof(recbuf), &included, &county);
	CHECK(cl > 0 && county == 1 && zsParse(recbuf, cl, &rec) && zsSystemAt(&rec, 0, &s) && s.type == 3 && s.level == ZS_LEVEL_IDENTITY &&
	      s.entries == 0 && s.secretLen == 0 && s.blockLen == 5);
	// A system the sender has no channel on: none named
	uint8_t none = 9;
	CHECK(zone_export_net(0, 7, recbuf, sizeof(recbuf), &included, &none) > 0 && none == 0);
	// The export after it is a share's again
	CHECK(zone_export_zone(0, recbuf, sizeof(recbuf), &included) == plain);

	// The receiver's own OTAR system is 6, another identity: Hidden lands on it and may transmit
	fresh();
	with_zones();
	static const uint8_t mine[] = { 0x01, 0x02, 0x03 };
	put_system(6, 1, CODEPLUG_SYS_TX, CODEPLUG_SHARE_OFF, "Our net", mine, 3, sizeof(mine));
	zone_import_status_t st = zone_import_net(sent, len, NET_KEY, net_sys, 6, imports, &res);
	CHECK(st == ZI_OK && res.channels == 4 && res.unavailable == 1);	// T3 ops: its system isn't here, as for a share
	zone_t z;
	channel_t ch;
	CHECK(codeplug_zone(res.zone, &z) && z.count == 4);
	CHECK(codeplug_channel(z.channels[0], &ch) && ch.kind == 0 && !ch.rx_only);	// plain, transmit as sent
	CHECK(codeplug_channel(z.channels[3], &ch) && ch.kind == 1 && ch.system == 6 && !ch.rx_only);
	CHECK(codeplug_channel(z.channels[2], &ch) && ch.kind == 1 && ch.system == CODEPLUG_SYSTEM_NONE && ch.rx_only);
	codeplug_system_t sys;
	uint8_t block[64];
	CHECK(codeplug_system(6, &sys, block, sizeof(block)) == 3 && strcmp(sys.name, "Our net") == 0);	// unchanged
}
#endif

// Mutated records (fuzz.h) from a sender holding the net's keys: whatever the record says, the import never crashes,
// a refusal writes nothing, and a zone taken lists only channels that are there. Under make SANITIZE=1 the memory
// checks run too (RFOUNDRY_FUZZ_ITERS for longer runs)
static void test_net_fuzz(void)
{
	static uint8_t seed[ZS_RECORD_MAX], buf[ZS_RECORD_MAX];
	zone_import_result_t res;
	zone_t z;
	channel_t ch;
	fuzz_t f;
	int bad = 0, ok = 0;

	fuzz_init(&f, 0x2E11u);
	int seed_len = net_record("OPS", true, seed);
	long iters = fuzz_iters(400);
	for (long i = 0; i < iters; i++) {
		if (i % 20 == 0) {
			fresh();
			with_zones();
		}
		memcpy(buf, seed, (size_t)seed_len);
		int n = fuzz_mutate(&f, buf, seed_len, (int)sizeof buf);
		uint8_t *p = fuzz_exact(buf, n);
		uint16_t zones = codeplug_zone_count();
		zone_import_status_t st = zone_import_net(p, n, NET_KEY, (uint8_t)fuzz_below(&f, 4),
							  (uint8_t)fuzz_below(&f, 8), imports, &res);
		free(p);
		if (st != ZI_OK) {
			bad += codeplug_zone_count() != zones;
			continue;
		}
		ok++;
		if (!codeplug_zone(res.zone, &z) || z.count > codeplug_zone_capacity()) {
			bad++;
			continue;
		}
		for (int k = 0; k < z.count; k++)
			bad += !codeplug_channel(z.channels[k], &ch);
	}
	CHECK(bad == 0);
	CHECK(ok > 0);	// some mutations still a record: the import's own paths reached
}

int main(void)
{
	(void)zone_import_upstream_main();
	int upstream_failures = failures;

	test_net_new_and_update();
	test_net_takes_named_zone();
	test_net_fuzz();
#if CONFIG_ZONE_SHARE_MODES
	test_net_system();
#endif
	printf("zoneImportNetTest: %d checks, %d failures\n", checks, failures);
	(void)upstream_failures;
	return failures != 0;
}
