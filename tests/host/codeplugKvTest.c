// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The codeplug settings area (core/codeplug/codeplug_kv.c, docs/spec/codeplug-settings.md) on a simulated NOR flash:
// reads of a blank, valid, invalid and newer area, writes that keep unknown keys and drop duplicates, values longer
// than a reader knows, scalars of every width, a record's fields set from the front, a full area, batches of sets and
// removes, walks over a key range, the raw write rule (codeplug_kv_keep, codeplug_kv_commit), the serial, and power
// cuts during a write
#define _GNU_SOURCE	// memmem
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "keypin/keypin.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"
#include "sim/sim_flash.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

void storage_lock(void) {}
void storage_unlock(void) {}

#define FLASH_SIZE	0x200000u
#define EE		0x000000u
#define FL		0x020000u
#define AREA		(EE + CODEPLUG_KV_ADDR)

static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = EE, .openfw_flash = FL, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};

static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };

const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash };

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

// An area as another tool would write it: the header over data of len bytes, the CRC computed unless bad_crc
static void raw_area(const uint8_t *data, uint16_t len, uint8_t version, uint8_t hdr, bool bad_crc)
{
	uint8_t *s = &sim_flash_data[AREA];
	memset(s, 0xFF, STORAGE_SECTOR);
	put32(&s[0], CODEPLUG_KV_MAGIC);
	s[4] = version;
	s[5] = hdr;
	put16(&s[6], len);
	put32(&s[8], storage_crc32(0, data, len) ^ (bad_crc ? 1u : 0u));
	memset(&s[12], 0, hdr - 12u);
	memcpy(&s[hdr], data, len);
}

static uint16_t entry(uint8_t *p, uint16_t key, const void *v, uint16_t n)
{
	put16(p, key);
	put16(p + 2, n);
	memcpy(p + 4, v, n);
	return (uint16_t)(4u + n);
}

static void test_blank(void)
{
	fresh();
	uint8_t v[4];
	uint16_t len, n;
	uint32_t id;
	CHECK(codeplug_kv_info(&len, &n) == CODEPLUG_KV_EMPTY && len == 0 && n == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_ARS_SERVER, v, sizeof(v)) == -1);
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	// A blank flash keeps the built-in codeplug: the area is apart from the records and doesn't store them
	uint32_t serial = codeplug_kv_serial(), cp_serial = codeplug_serial();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
	CHECK(codeplug_kv_serial() != serial && codeplug_serial() == cp_serial);	// a key written: no codeplug reload
	CHECK(codeplug_source() == CODEPLUG_BUILTIN);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 3100999);
	CHECK(codeplug_kv_info(&len, &n) == CODEPLUG_KV_VALID && len == 8 && n == 1);
	// The bytes as the spec gives them
	const uint8_t *s = &sim_flash_data[AREA];
	CHECK(memcmp(s, "RFKV", 4) == 0 && s[4] == 1 && s[5] == 16 && s[6] == 8 && s[7] == 0);
	CHECK(s[16] == 0x01 && s[17] == 0 && s[18] == 4 && s[19] == 0);
	CHECK(s[20] == 0x47 && s[21] == 0x51 && s[22] == 0x2F && s[23] == 0);	// 3100999 = 0x2F5147
	CHECK(s[24] == 0xFF && s[STORAGE_SECTOR - 1] == 0xFF);
	CHECK(sim_flash_violations() == 0);
}

static void test_edits(void)
{
	fresh();
	uint32_t id;
	uint16_t len, n;
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1234));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 3100500));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 0));		// off: present, 0
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 0);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 3100500);
	CHECK(codeplug_kv_info(&len, &n) == CODEPLUG_KV_VALID && len == 16 && n == 2);
	// A longer and a shorter value: replaced in place, the order kept
	uint8_t big[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, back[16];
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, big, sizeof(big)));
	CHECK(codeplug_kv_get(CODEPLUG_KEY_ARS_SERVER, back, sizeof(back)) == 10 && memcmp(back, big, 10) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_ARS_SERVER, back, 3) == 10);	// the length, only max bytes copied
	CHECK(sim_flash_data[AREA + 16] == 0x01 && sim_flash_data[AREA + 16 + 14] == 0x02);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 3100500);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, big, 1));
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);	// shorter than a u32: zero-extended
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, (const uint8_t[]){ 0x40, 0x42, 0x0F }, 3));	// a 3-byte ID
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1000000);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, big, 0));
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));	// empty: as if absent
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 3100500);
	// Not keys
	CHECK(!codeplug_kv_set(0, big, 4) && !codeplug_kv_set(0xFFFF, big, 4));
	// An ID above the radios' range reads as absent
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, CODEPLUG_DMR_ID_MAX + 1u));
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, CODEPLUG_DMR_ID_MAX));
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == CODEPLUG_DMR_ID_MAX);
}

// Another tool's area: unknown keys, a value longer than we know, a longer header, a duplicate
static void test_foreign(void)
{
	fresh();
	uint8_t d[64], gw[8] = { 0x10, 0x27, 0, 0, 0xAA, 0xBB, 0xCC, 0xDD }, odd[3] = { 7, 8, 9 }, four[4] = { 1, 0, 0, 0 };
	uint16_t len = 0;
	len += entry(&d[len], 0x7123, odd, sizeof(odd));
	len += entry(&d[len], CODEPLUG_KEY_IP_GATEWAY, gw, sizeof(gw));	// a number past 32 bits: no ID this reader holds
	len += entry(&d[len], CODEPLUG_KEY_IP_GATEWAY, four, sizeof(four));	// a duplicate: not read
	raw_area(d, len, 1, 20, false);
	uint32_t id;
	uint16_t l, n;
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && l == len && n == 3);
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id));	// read as absent, and kept
	uint8_t back[8];
	CHECK(codeplug_kv_get(0x7123, back, sizeof(back)) == 3 && memcmp(back, odd, 3) == 0);
	// A write keeps the unknown key and the longer header, drops the duplicate
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 42));
	const uint8_t *s = &sim_flash_data[AREA];
	CHECK(s[5] == 20);
	CHECK(memcmp(&s[20], d, 4 + 3 + 4 + 8) == 0);	// the unknown key and the gateway, byte for byte
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 3 && l == 7 + 12 + 8);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 42);
	CHECK(codeplug_kv_get(0x7123, back, sizeof(back)) == 3);
}

static void test_invalid(void)
{
	uint8_t d[16], v[4] = { 5, 0, 0, 0 };
	uint16_t len = entry(d, CODEPLUG_KEY_ARS_SERVER, v, sizeof(v)), l, n;
	uint32_t id;

	// A bad CRC: read as empty, a write starts over
	fresh();
	raw_area(d, len, 1, 16, true);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD);
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 77));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 1);
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));

	// An entry that runs past the data
	fresh();
	put16(&d[2], 40);
	raw_area(d, len, 1, 16, false);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD);
	put16(&d[2], 4);

	// Data longer than the sector
	fresh();
	raw_area(d, len, 1, 16, false);
	put16(&sim_flash_data[AREA + 6], STORAGE_SECTOR);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD);

	// Some other tool's bytes, and a header shorter than ours
	fresh();
	memset(&sim_flash_data[AREA], 0, 16);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD);
	fresh();
	raw_area(d, len, 1, 16, false);
	sim_flash_data[AREA + 5] = 12;
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD);

	// Version 0 was never written: a damaged byte, not a later firmware's area. Read as empty, and a write starts
	// over, so the area can't be stuck
	fresh();
	raw_area(d, len, 0, 16, false);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_BAD && codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_BAD);
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 78));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 1);

	// A later version: read as empty and never rewritten
	fresh();
	raw_area(d, len, 2, 16, false);
	uint8_t before[STORAGE_SECTOR];
	memcpy(before, &sim_flash_data[AREA], sizeof(before));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_NEWER);
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	uint32_t serial = codeplug_kv_serial();
	CHECK(!codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 9));
	CHECK(memcmp(before, &sim_flash_data[AREA], sizeof(before)) == 0 && codeplug_kv_serial() == serial);
}

// codeplug_kv_check on a sector in RAM (TFTP's staged area) says what a reader of the same bytes in flash says
static void test_check(void)
{
	fresh();
	const uint8_t *s = &sim_flash_data[AREA];
	uint16_t len, n;
	uint8_t d[16];
	uint16_t dl = entry(d, CODEPLUG_KEY_ARS_SERVER, "\x01\x02\x03\x00", 4);
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_EMPTY);
	raw_area(d, dl, 1, 16, false);
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_VALID && codeplug_kv_info(&len, &n) == CODEPLUG_KV_VALID);
	raw_area(d, dl, 1, 20, false);	// a longer header
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_VALID && codeplug_kv_info(&len, &n) == CODEPLUG_KV_VALID);
	raw_area(d, dl, 1, 16, true);
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_BAD && codeplug_kv_info(&len, &n) == CODEPLUG_KV_BAD);
	raw_area(d, dl, 2, 16, false);
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_NEWER && codeplug_kv_info(&len, &n) == CODEPLUG_KV_NEWER);
	put16(&d[2], 5);		// the entry runs past the data
	raw_area(d, dl, 1, 16, false);
	CHECK(codeplug_kv_check(s) == CODEPLUG_KV_BAD && codeplug_kv_info(&len, &n) == CODEPLUG_KV_BAD);
}

static void test_full(void)
{
	fresh();
	static uint8_t big[STORAGE_SECTOR];
	memset(big, 0x5A, sizeof(big));
	uint16_t room = STORAGE_SECTOR - CODEPLUG_KV_HDR;
	CHECK(!codeplug_kv_set(0x7000, big, (uint16_t)(room - 3u)));	// one byte too many with its 4-byte entry header
	CHECK(codeplug_kv_set(0x7000, big, (uint16_t)(room - 4u)));
	CHECK(!codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1));
	uint16_t l, n;
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && l == room && n == 1);
	CHECK(codeplug_kv_set(0x7000, big, 100));	// shrinks: room again
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1));
}

static uint32_t sector_writes(void)
{
	storage_stats_t st;
	storage_get_stats(&st);
	return st.sector_writes;
}

// Several sets and removes in one rewrite, all or nothing
static void test_batch(void)
{
	fresh();
	uint32_t id;
	uint8_t a4[4], b4[4], big[STORAGE_SECTOR];
	uint16_t l, n;
	put32(a4, 3100111);
	put32(b4, 3100222);
	CHECK(codeplug_kv_set(0x7001, "x", 1));
	uint32_t w = sector_writes(), serial = codeplug_kv_serial();
	codeplug_kv_op_t ops[] = {
		{ CODEPLUG_KEY_ARS_SERVER, 4, a4 },
		{ CODEPLUG_KEY_IP_GATEWAY, 4, b4 },
		{ 0x7001, CODEPLUG_KV_REMOVE, NULL },
		{ 0x7002, 0, NULL },			// an empty value: present, length 0
	};
	CHECK(codeplug_kv_write(ops, 4));
	CHECK(sector_writes() == w + 1 && codeplug_kv_serial() != serial);	// one rewrite, one serial move
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 3100111);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 3100222);
	CHECK(codeplug_kv_get(0x7001, a4, 4) == -1);
	CHECK(codeplug_kv_get(0x7002, a4, 4) == 0);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 3);

	// One op that doesn't fit: nothing of the batch is written
	memset(big, 0x5A, sizeof(big));
	uint8_t before[STORAGE_SECTOR];
	memcpy(before, &sim_flash_data[AREA], sizeof(before));
	w = sector_writes();
	serial = codeplug_kv_serial();
	codeplug_kv_op_t too_big[] = {
		{ CODEPLUG_KEY_ARS_SERVER, CODEPLUG_KV_REMOVE, NULL },
		{ 0x7003, STORAGE_SECTOR - CODEPLUG_KV_HDR, big },
	};
	CHECK(!codeplug_kv_write(too_big, 2));
	CHECK(memcmp(before, &sim_flash_data[AREA], sizeof(before)) == 0 && sector_writes() == w && codeplug_kv_serial() == serial);
	codeplug_kv_op_t no_key[] = { { CODEPLUG_KEY_ARS_SERVER, CODEPLUG_KV_REMOVE, NULL }, { 0, 4, a4 } };
	CHECK(!codeplug_kv_write(no_key, 2) && sector_writes() == w);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));

	// Ops apply in order: a set then a remove of the same key leaves it absent
	codeplug_kv_op_t order[] = { { 0x7004, 4, a4 }, { 0x7004, CODEPLUG_KV_REMOVE, NULL } };
	CHECK(codeplug_kv_write(order, 2) && codeplug_kv_get(0x7004, a4, 4) == -1);

	// Nothing changed: no rewrite, the serial stays (a key set to its value, an absent key removed, an empty batch)
	w = sector_writes();
	serial = codeplug_kv_serial();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 3100222));
	CHECK(codeplug_kv_remove(0x7123));
	CHECK(codeplug_kv_write(NULL, 0));
	CHECK(sector_writes() == w && codeplug_kv_serial() == serial);
}

static void test_remove(void)
{
	uint32_t id;
	uint16_t l, n;
	fresh();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 5));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 6));
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_ARS_SERVER));
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 6);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 1 && l == 8);
	CHECK(sim_flash_data[AREA + 16] == 0x02 && sim_flash_data[AREA + 24] == 0xFF);	// the gap closed
	// The last key out: a valid area with no entries
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_IP_GATEWAY));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 0 && l == 0);
	CHECK(!codeplug_kv_remove(0) && !codeplug_kv_remove(0xFFFF));

	// Every entry of a key goes, a later duplicate too
	fresh();
	uint8_t d[32];
	uint16_t len = 0;
	len += entry(&d[len], CODEPLUG_KEY_ARS_SERVER, "\x01\x00\x00\x00", 4);
	len += entry(&d[len], 0x7123, "z", 1);
	len += entry(&d[len], CODEPLUG_KEY_ARS_SERVER, "\x02\x00\x00\x00", 4);
	raw_area(d, len, 1, 16, false);
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_ARS_SERVER));
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 1 && l == 5);

	// Over an area that isn't valid, a remove has nothing to take out: no write, the bytes stay
	fresh();
	memset(&sim_flash_data[AREA], 0x00, 32);
	uint32_t w = sector_writes();
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_ARS_SERVER) && sector_writes() == w && sim_flash_data[AREA] == 0x00);
	// Nor over a newer one
	fresh();
	raw_area(d, len, 2, 16, false);
	CHECK(!codeplug_kv_remove(CODEPLUG_KEY_ARS_SERVER));
}

// A walk over a key range: checked once, entries in the area's order, a later duplicate skipped, ended by a change
static void test_walk(void)
{
	fresh();
	uint8_t d[96], v[8];
	uint16_t len = 0, key;
	len += entry(&d[len], 0x7105, "e", 1);
	len += entry(&d[len], CODEPLUG_KEY_ARS_SERVER, "\x01\x00\x00\x00", 4);
	len += entry(&d[len], 0x7100, "a", 1);
	len += entry(&d[len], 0x7105, "E", 1);	// a duplicate: no reader takes it
	len += entry(&d[len], 0x7200, "out", 3);
	len += entry(&d[len], 0x7102, "cc", 2);
	raw_area(d, len, 1, 16, false);

	codeplug_kv_cursor_t c;
	codeplug_kv_begin(&c, 0x7100, 0x71FF);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == 1 && key == 0x7105 && v[0] == 'e');
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == 1 && key == 0x7100 && v[0] == 'a');
	CHECK(codeplug_kv_next(&c, &key, v, 1) == 2 && key == 0x7102 && v[0] == 'c');	// only max bytes copied
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == -1);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == -1);		// stays at the end

	// The whole key space: 0x0000 and 0xFFFF are never keys
	unsigned count = 0;
	codeplug_kv_begin(&c, 0, 0xFFFF);
	while (codeplug_kv_next(&c, &key, v, sizeof(v)) >= 0) {
		count++;
	}
	CHECK(count == 5);
	codeplug_kv_begin(&c, 0, 0);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == -1);

	// The area rewritten during the walk: it ends rather than read old offsets
	codeplug_kv_begin(&c, 0x7100, 0x71FF);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == 1 && key == 0x7105);
	CHECK(codeplug_kv_set(0x7101, "b", 1));
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == -1);

	// A walk over an area that isn't valid finds nothing
	sim_flash_data[AREA + 20] ^= 1;
	codeplug_kv_begin(&c, 0, 0xFFFF);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == -1);

	// The cost: the first call reads the whole area once, later ones only a header and entries
	fresh();
	for (uint16_t k = 0; k < 100; k++) {
		CHECK(codeplug_kv_set(0x7000 + k, "\x00\x00\x00\x00\x00\x00\x00\x00", 8));
	}
	codeplug_kv_begin(&c, 0x7050, 0x705F);
	CHECK(codeplug_kv_next(&c, &key, v, sizeof(v)) == 8 && key == 0x7050);
	uint32_t at = sim_flash_reads();
	count = 1;
	while (codeplug_kv_next(&c, &key, v, sizeof(v)) >= 0) {
		count++;
	}
	CHECK(count == 16);
	uint32_t walk = sim_flash_reads() - at;
	at = sim_flash_reads();
	CHECK(codeplug_kv_get(0x705F, v, sizeof(v)) == 8);
	uint32_t get = sim_flash_reads() - at;
	CHECK(walk < 4u * get);		// 15 more entries for less than four lookups' reads
}

// The raw write rule every transfer path applies (docs/spec/codeplug-settings.md 6)
static void test_keep(void)
{
	static uint8_t file[STORAGE_SECTOR];
	uint8_t d[16];
	uint16_t len = entry(d, CODEPLUG_KEY_ARS_SERVER, "\x07\x00\x00\x00", 4);
	fresh();
	memset(file, 0xFF, sizeof(file));
	CHECK(!codeplug_kv_keep(AREA, file));		// nothing to keep: the radio's area is erased
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1));
	CHECK(codeplug_kv_keep(AREA, file));		// erased over valid: kept
	CHECK(!codeplug_kv_keep(AREA + STORAGE_SECTOR, file) && !codeplug_kv_keep(AREA - STORAGE_SECTOR, file));
	memset(file, 0x00, 32);
	CHECK(codeplug_kv_keep(AREA, file));		// some other bytes over valid: kept
	// A valid file area: taken, an empty one too (erase every key)
	memcpy(file, &sim_flash_data[AREA], sizeof(file));
	CHECK(!codeplug_kv_keep(AREA, file));
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_ARS_SERVER));
	memcpy(file, &sim_flash_data[AREA], sizeof(file));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1));
	CHECK(!codeplug_kv_keep(AREA, file));
	// A newer file area over a valid one: kept (we can't read it, the radio's keys stay)
	memcpy(file, &sim_flash_data[AREA], sizeof(file));
	file[4] = 2;
	CHECK(codeplug_kv_keep(AREA, file));
	// The radio's area newer: kept whatever comes
	raw_area(d, len, 2, 16, false);
	memset(file, 0xFF, sizeof(file));
	CHECK(codeplug_kv_keep(AREA, file));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1) == false);
	raw_area(d, len, 1, 16, false);
	memcpy(file, &sim_flash_data[AREA], sizeof(file));
	raw_area(d, len, 2, 16, false);
	CHECK(codeplug_kv_keep(AREA, file));
	// A damaged radio area: the file's bytes go in, whatever they are
	raw_area(d, len, 1, 16, true);
	memset(file, 0xFF, sizeof(file));
	CHECK(!codeplug_kv_keep(AREA, file));
}

// A scalar is 1 to 8 bytes, zero-extended; what a u32 reader can't hold reads as absent (spec 3.1)
static void test_scalar(void)
{
	uint32_t id;
	int32_t x;
	fresh();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "\x39\x30", 2));
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 12345);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "\x39\x30\0\0\0\0\0\0", 8));	// a later version's width
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 12345);
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "\x39\x30\0\0\0\0\0\0\0", 9));	// not a scalar
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "\x39\x30\0\0\x01", 5));	// past 32 bits
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "", 0));
	CHECK(!codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id));
	// A scalar set replaces the whole value: the width it was stored in doesn't stay
	CHECK(codeplug_kv_set(CODEPLUG_KEY_ARS_SERVER, "\x39\x30\0\0\0\0\0\0", 8) && codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 7));
	uint8_t back[8];
	CHECK(codeplug_kv_get(CODEPLUG_KEY_ARS_SERVER, back, sizeof(back)) == 4);
	// An int sign-extends from its stored length
	CHECK(codeplug_kv_int((const uint8_t *)"\xFE", 1, &x) && x == -2);
	CHECK(codeplug_kv_int((const uint8_t *)"\xFE\x00", 2, &x) && x == 254);
	CHECK(codeplug_kv_int((const uint8_t *)"\x00\x00\x00\x80\xFF\xFF\xFF\xFF", 8, &x) && x == INT32_MIN);
	CHECK(!codeplug_kv_int((const uint8_t *)"\x00\x00\x00\x80\x00", 5, &x));	// +2^31
	CHECK(!codeplug_kv_int((const uint8_t *)"\xFF\xFF\xFF\x7F\xFF", 5, &x));	// below -2^31
	CHECK(!codeplug_kv_int((const uint8_t *)"", 0, &x));
}

// A record's fields set from the front (CODEPLUG_KV_HEAD): a writer that knows fewer fields than the value holds
// keeps the later ones (spec 4)
static void test_head(void)
{
	uint8_t back[8];
	fresh();
	// Absent: the fields become the value
	CHECK(codeplug_kv_set(0x7001, "\x01\x02", 2 | CODEPLUG_KV_HEAD));
	CHECK(codeplug_kv_get(0x7001, back, sizeof(back)) == 2 && memcmp(back, "\x01\x02", 2) == 0);
	// A longer stored value (a later version's): its first bytes set, the rest kept, the length too
	CHECK(codeplug_kv_set(0x7001, "\x01\x02\x03\x04\x05", 5));
	CHECK(codeplug_kv_set(0x7002, "\xAA", 1));
	uint32_t w = sector_writes();
	CHECK(codeplug_kv_set(0x7001, "\x09\x08", 2 | CODEPLUG_KV_HEAD));
	CHECK(codeplug_kv_get(0x7001, back, sizeof(back)) == 5 && memcmp(back, "\x09\x08\x03\x04\x05", 5) == 0);
	CHECK(codeplug_kv_get(0x7002, back, sizeof(back)) == 1 && back[0] == 0xAA && sector_writes() == w + 1);
	// The same fields again: nothing written
	uint8_t serial = codeplug_kv_serial();
	CHECK(codeplug_kv_set(0x7001, "\x09\x08", 2 | CODEPLUG_KV_HEAD) && sector_writes() == w + 1 &&
	      codeplug_kv_serial() == serial);
	// A writer that knows more fields than are stored: the value grows
	CHECK(codeplug_kv_set(0x7001, "\x01\x02\x03\x04\x05\x06", 6 | CODEPLUG_KV_HEAD));
	CHECK(codeplug_kv_get(0x7001, back, sizeof(back)) == 6 && back[5] == 6);
	// Without the flag the value is replaced whole
	CHECK(codeplug_kv_set(0x7001, "\x01", 1) && codeplug_kv_get(0x7001, back, sizeof(back)) == 1);
	uint16_t l, n;
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 2);
}

// The serial moves whenever the keys may read differently: a key written, and every change of the codeplug (a raw
// write's reload, another firmware's codeplug judged again). The commit of a raw sector follows codeplug_kv_keep
static void test_serial_commit(void)
{
	static uint8_t file[STORAGE_SECTOR];
	uint32_t id;
	fresh();
	uint8_t serial = codeplug_kv_serial();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 1) && codeplug_kv_serial() != serial);
	serial = codeplug_kv_serial();
	codeplug_reload();
	CHECK(codeplug_kv_serial() != serial);
	// A file without the area: acknowledged, the radio's sector stays
	memset(file, 0xFF, sizeof(file));
	uint32_t w = sector_writes();
	CHECK(codeplug_kv_commit(AREA, file) && sector_writes() == w);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	// A valid area in the file goes in; so does any other sector
	memcpy(file, &sim_flash_data[AREA], sizeof(file));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 2));
	w = sector_writes();
	CHECK(codeplug_kv_commit(AREA, file) && sector_writes() == w + 1);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	memset(file, 0x12, sizeof(file));
	CHECK(codeplug_kv_commit(AREA + STORAGE_SECTOR, file) && sector_writes() == w + 2);
}

// A rewrite keeps the header as it found it (spec 2.4): its length, the continuation in bytes 12-15 and a later
// version's fields after them
static void test_header_kept(void)
{
	fresh();
	uint8_t d[16], *s = &sim_flash_data[AREA];
	uint16_t len = entry(d, CODEPLUG_KEY_ARS_SERVER, (const uint8_t[]){ 1, 0, 0, 0 }, 4);
	raw_area(d, len, CODEPLUG_KV_VERSION, 24, false);
	put32(&s[12], 0x04030201u);
	memset(&s[16], 0x5A, 8);
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 7));
	CHECK(s[5] == 24);
	CHECK(s[12] == 1 && s[13] == 2 && s[14] == 3 && s[15] == 4);
	CHECK(s[16] == 0x5A && s[23] == 0x5A);
	uint32_t id;
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_IP_GATEWAY, &id) && id == 7);
}

// A power cut anywhere in a write leaves the old area or the new one (the journal finishes it at the next boot)
static void test_power_cut(void)
{
	fresh();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 111));
	uint32_t start = sim_flash_units();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 222));
	uint32_t total = sim_flash_units() - start;
	CHECK(total > 0);
	unsigned o = 0, nw = 0;
	for (uint32_t cut = 1; cut <= total; cut += total > 400 ? 37u : 1u) {
		fresh();
		CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 111));
		sim_flash_cut_after(cut);
		codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 222);
		sim_flash_power_on();
		storage_init();
		codeplug_init();
		uint32_t id = 0;
		bool ok = codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id);
		if (ok && id == 222) {
			nw++;
		} else if (ok && id == 111) {
			o++;
		} else {
			printf("FAIL cut after %u of %u units: %s %u\n", cut, total, ok ? "read" : "unreadable", id);
			failures++;
		}
	}
	CHECK(o > 0 && nw > 0);
}

#if CONFIG_KEY_PIN
// The key PIN's guard (docs/spec/key-pin.md 10): what a cable reads of the secrets, and what it may write over them
static const uint8_t tkey[5 + 32] = { 1, 1, 0x34, 0x12, 0, 'T', 'R', 'A', 'F', 'F', 'I', 'C', '-', 'K', 'E', 'Y', '-', '0',
				      '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h',
				      'i', 'j' };
static const uint8_t skey[19] = "SYSTEM-SECRET-XYZ1";

static bool zeros(const uint8_t *p, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		if (p[i] != 0) {
			return false;
		}
	}
	return true;
}

// The value of key in an area held in RAM (the first entry), its length or -1
static int value_in(const uint8_t *s, uint16_t key, const uint8_t **v)
{
	uint16_t len = (uint16_t)(s[6] | s[7] << 8);
	const uint8_t *d = &s[s[5]];
	for (uint32_t at = 0; at < len; ) {
		uint16_t k = (uint16_t)(d[at] | d[at + 1] << 8), n = (uint16_t)(d[at + 2] | d[at + 3] << 8);
		if (k == key) {
			*v = &d[at + 4];
			return n;
		}
		at += 4u + n;
	}
	return -1;
}

static void test_keypin(void)
{
	static uint8_t view[STORAGE_SECTOR], part[STORAGE_SECTOR], file[STORAGE_SECTOR];
	fresh();
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, skey, sizeof(skey)));
	CHECK(codeplug_kv_secret(CODEPLUG_KEY_TRAFFIC) && codeplug_kv_secret(CODEPLUG_KEY_ZONE_TAG - 1u) &&
	      codeplug_kv_secret(CODEPLUG_KEY_SYS_KEY + 0xFFu) && !codeplug_kv_secret(CODEPLUG_KEY_ZONE_TAG) &&
	      !codeplug_kv_secret(CODEPLUG_KEY_CH_TAG) && !codeplug_kv_secret(CODEPLUG_KEY_SYSTEM));
	// No PIN, or a PIN set and unlocked: the cable reads the keys as stored
	memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);
	keypin_note(true);
	keypin_unlock();
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);
	// Locked: the secrets' values read 0, a traffic key's metadata kept, the rest and the layout as stored, the CRC the
	// view's own, so the area still checks
	keypin_lock();
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(codeplug_kv_check(view) == CODEPLUG_KV_VALID);
	CHECK(memcmp(view, &sim_flash_data[AREA], 8) == 0);	// magic, version, header length, data length
	const uint8_t *v;
	CHECK(value_in(view, CODEPLUG_KEY_TRAFFIC + 3u, &v) == (int)sizeof(tkey) && memcmp(v, tkey, 5) == 0 &&
	      zeros(v + 5, sizeof(tkey) - 5u));
	CHECK(value_in(view, CODEPLUG_KEY_SYS_KEY + 1u, &v) == (int)sizeof(skey) && zeros(v, sizeof(skey)));
	CHECK(value_in(view, CODEPLUG_KEY_ARS_SERVER, &v) == 4 && v[0] == 0x47 && v[1] == 0x51 && v[2] == 0x2F);
	CHECK(memmem(view, STORAGE_SECTOR, &tkey[5], 8) == NULL && memmem(view, STORAGE_SECTOR, skey, 8) == NULL);
	CHECK(memmem(&sim_flash_data[AREA], STORAGE_SECTOR, &tkey[5], 8) != NULL);	// the radio keeps them
	// Read in pieces of any size and offset (the CPS shim reads a few bytes at a time): the same view
	for (uint32_t step = 1; step <= 61; step += 12) {
		memcpy(part, &sim_flash_data[AREA], STORAGE_SECTOR);
		for (uint32_t o = 0; o < STORAGE_SECTOR; o += step) {
			uint32_t n = STORAGE_SECTOR - o < step ? STORAGE_SECTOR - o : step;
			codeplug_kv_redact(AREA + o, part + o, n);
		}
		CHECK(memcmp(part, view, STORAGE_SECTOR) == 0);
	}
	// A read across the sector's start: the sector's bytes only
	uint8_t edge[32];
	memcpy(edge, &sim_flash_data[AREA - 16u], sizeof(edge));
	codeplug_kv_redact(AREA - 16u, edge, sizeof(edge));
	CHECK(memcmp(edge, &sim_flash_data[AREA - 16u], 16) == 0 && memcmp(edge + 16, view, 16) == 0);
	// The hidden view written back while locked: every key as it was
	memcpy(file, view, STORAGE_SECTOR);
	CHECK(codeplug_kv_commit(AREA, file));
	uint8_t got[64];
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
	      memcmp(got, skey, sizeof(skey)) == 0);
	// A file with a new ARS server, a new value for the traffic key, a new key, and no system secret: the ARS server
	// taken, the stored keys kept, the new key not loaded
	uint8_t data[160], nkey[sizeof(tkey)];
	memcpy(nkey, tkey, sizeof(nkey));
	memset(nkey + 5, 0x5A, sizeof(nkey) - 5u);
	uint8_t ars[4] = { 1, 0, 0, 0 };
	uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, nkey, sizeof(nkey));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, nkey, sizeof(nkey)));
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
	CHECK(codeplug_kv_commit(AREA, file));
	uint32_t id;
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
	      memcmp(got, skey, sizeof(skey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 5u, got, sizeof(got)) == -1);
	// A damaged area reads erased while locked: its keys can't be told apart from the rest
	uint8_t raw[4 + sizeof(tkey)];
	uint16_t rl = entry(raw, CODEPLUG_KEY_TRAFFIC, tkey, sizeof(tkey));
	raw_area(raw, rl, CODEPLUG_KV_VERSION, CODEPLUG_KV_HDR, true);
	memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
	codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
	CHECK(view[0] == 0xFF && view[100] == 0xFF && memmem(view, STORAGE_SECTOR, &tkey[5], 8) == NULL);
	// Unlocked by the PIN: a file loads keys as before
	fresh();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	keypin_unlock();
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
	CHECK(codeplug_kv_commit(AREA, file));
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(nkey) &&
	      memcmp(got, nkey, sizeof(nkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 5u, got, sizeof(got)) == (int)sizeof(nkey));
	keypin_lock();
	keypin_note(false);
}

// A whole area sector in file from len bytes of entries, as a tool writes it
static void area_file(uint8_t *file, const uint8_t *data, uint16_t len)
{
	memset(file, 0xFF, STORAGE_SECTOR);
	put32(&file[0], CODEPLUG_KV_MAGIC);
	file[4] = CODEPLUG_KV_VERSION;
	file[5] = CODEPLUG_KV_HDR;
	put16(&file[6], len);
	put32(&file[8], storage_crc32(0, data, len));
	memset(&file[12], 0, 4);
	memcpy(&file[16], data, len);
}

// The guarded records (key-pin.md 10.2): who gets the keys (the OTAR roster) and which channels use them (the tags).
// No secret, so a locked cable reads them; it can't change, add or remove one, and a channel that has a tag keeps its
// record and its in-use bit, since a record rewritten under a tag leaves a plain channel that talks in the clear
static void test_guarded(void)
{
	static uint8_t view[STORAGE_SECTOR], file[STORAGE_SECTOR], sec[STORAGE_SECTOR];
	uint8_t member[37], evil[37], got[64], data[300];
	static const uint8_t tag[8] = { 5, 0, 0x34, 0x12, 1, 0x25, 7, 1 };	// AES, system 0, TX, key ID 7, encrypted only
	static const uint8_t clear[8] = { 5, 0, 0x34, 0x12, 1, 0, 0, 0 };	// the same channel with no key picked
	static const uint8_t ztag[2] = { 9, 9 };
	uint8_t ars[4] = { 1, 0, 0, 0 };
	memset(member, 0x11, sizeof(member));
	memset(evil, 0xEE, sizeof(evil));
	CHECK(codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER) && codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER + 63u) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_OTAR_ROSTER + 64u) && codeplug_kv_guarded(CODEPLUG_KEY_CH_TAG) &&
	      codeplug_kv_guarded(CODEPLUG_KEY_CH_TAG + 1023u) && !codeplug_kv_guarded(CODEPLUG_KEY_T3_POLL) &&
	      codeplug_kv_guarded(CODEPLUG_KEY_ZONE_TAG) && codeplug_kv_guarded(CODEPLUG_KEY_ZONE_TAG + 255u));
	CHECK(!codeplug_kv_guarded(CODEPLUG_KEY_SYSTEM) && !codeplug_kv_guarded(CODEPLUG_KEY_SYS_CHAN) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_SYS_KEY) && !codeplug_kv_guarded(CODEPLUG_KEY_MODE_SET) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_TARGET) && !codeplug_kv_guarded(CODEPLUG_KEY_TLIST) &&
	      !codeplug_kv_guarded(CODEPLUG_KEY_TRAFFIC) && !codeplug_kv_guarded(CODEPLUG_KEY_ARS_SERVER));
	CHECK(codeplug_kv_locked(CODEPLUG_KEY_TRAFFIC) && codeplug_kv_locked(CODEPLUG_KEY_OTAR_ROSTER) &&
	      !codeplug_kv_locked(CODEPLUG_KEY_SYSTEM));

	// The attacker's file: its own radio over a member and as a new one, the channel's key reference gone, a tag on
	// another channel, the zone tag deleted; and a plain setting changed
	uint16_t len = entry(data, CODEPLUG_KEY_OTAR_ROSTER + 2u, evil, sizeof(evil));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_OTAR_ROSTER + 5u, evil, sizeof(evil)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_CH_TAG + 2u, clear, sizeof(clear)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_CH_TAG + 9u, tag, sizeof(tag)));

	for (int locked = 1; locked >= 0; locked--) {
		fresh();
		keypin_note(false);
		CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 2u, member, sizeof(member)));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, tag, sizeof(tag)));		// channel 3
		CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 193u, tag, sizeof(tag)));	// channel 194
		CHECK(codeplug_kv_set(CODEPLUG_KEY_ZONE_TAG + 1u, ztag, sizeof(ztag)));
		keypin_note(true);
		if (locked) {
			keypin_lock();
		} else {
			keypin_unlock();
		}
		// Read: nothing of them hidden, locked or not (public keys, no secret)
		memcpy(view, &sim_flash_data[AREA], STORAGE_SECTOR);
		codeplug_kv_redact(AREA, view, STORAGE_SECTOR);
		CHECK(memcmp(view, &sim_flash_data[AREA], STORAGE_SECTOR) == 0);

		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		uint32_t id;
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);	// every other key as the file has it
		int n = codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 2u, got, sizeof(got));
		CHECK(n == (int)sizeof(member) && memcmp(got, locked ? member : evil, sizeof(member)) == 0);
		CHECK((codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 5u, got, sizeof(got)) == -1) == (locked != 0));
		n = codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 2u, got, sizeof(got));
		CHECK(n == (int)sizeof(tag) && memcmp(got, locked ? tag : clear, sizeof(tag)) == 0);
		CHECK((codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 9u, got, sizeof(got)) == -1) == (locked != 0));
		CHECK((codeplug_kv_get(CODEPLUG_KEY_ZONE_TAG + 1u, got, sizeof(got)) == (int)sizeof(ztag)) == (locked != 0));
		CHECK((codeplug_kv_get(CODEPLUG_KEY_CH_TAG + 193u, got, sizeof(got)) == (int)sizeof(tag)) == (locked != 0));
		if (!locked) {
			CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, tag, sizeof(tag)));	// for the records below
			CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 193u, tag, sizeof(tag)));
		}

		// The channels' own sectors. Channel 3 has a tag, channel 4 none: a write that rewrites both records and
		// drops both from the in-use bitmap changes channel 4 only
		uint32_t rec3, rec4, used3, used4, s0;
		uint8_t bit3, bit4;
		codeplug_channel_where(3, &rec3, &used3, &bit3);
		codeplug_channel_where(4, &rec4, &used4, &bit4);
		s0 = rec3 & ~(STORAGE_SECTOR - 1u);
		CHECK(used3 == used4 && bit3 == 0x04 && bit4 == 0x08 && rec4 == rec3 + CODEPLUG_OPENFW_CHANNEL_SIZE &&
		      used3 >= s0 && rec4 + CODEPLUG_OPENFW_CHANNEL_SIZE <= s0 + STORAGE_SECTOR);
		memset(&sim_flash_data[rec3], 0xA3, CODEPLUG_OPENFW_CHANNEL_SIZE);
		memset(&sim_flash_data[rec4], 0xA4, CODEPLUG_OPENFW_CHANNEL_SIZE);
		sim_flash_data[used3] = 0x0C;
		memcpy(sec, &sim_flash_data[s0], STORAGE_SECTOR);
		memset(&sec[rec3 - s0], 0xB3, CODEPLUG_OPENFW_CHANNEL_SIZE);
		memset(&sec[rec4 - s0], 0xB4, CODEPLUG_OPENFW_CHANNEL_SIZE);
		sec[used3 - s0] = 0x00;
		CHECK(codeplug_kv_commit(s0, sec));
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			if (sim_flash_data[rec3 + i] != (locked ? 0xA3 : 0xB3) || sim_flash_data[rec4 + i] != 0xB4) {
				CHECK(!"channel 3 kept while locked, channel 4 written");
				break;
			}
		}
		CHECK(sim_flash_data[used3] == (locked ? 0x04 : 0x00));

		// Channel 194's record lies across two sectors of the flash image: each write keeps its part
		uint32_t rec, used, s1;
		uint8_t bit;
		codeplug_channel_where(194, &rec, &used, &bit);
		s1 = rec & ~(STORAGE_SECTOR - 1u);
		CHECK(rec >= FL && rec + CODEPLUG_OPENFW_CHANNEL_SIZE > s1 + STORAGE_SECTOR);
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			sim_flash_data[rec + i] = (uint8_t)(0x40u + i);
		}
		for (uint32_t s = s1; s <= s1 + STORAGE_SECTOR; s += STORAGE_SECTOR) {
			memset(sec, 0xD1, STORAGE_SECTOR);
			CHECK(codeplug_kv_commit(s, sec));
		}
		bool kept = true;
		for (unsigned i = 0; i < CODEPLUG_OPENFW_CHANNEL_SIZE; i++) {
			kept = kept && sim_flash_data[rec + i] == (locked ? (uint8_t)(0x40u + i) : 0xD1);
		}
		CHECK(kept);
		CHECK(sim_flash_data[rec - 1u] == 0xD1 && sim_flash_data[rec + CODEPLUG_OPENFW_CHANNEL_SIZE] == 0xD1);
	}
	keypin_lock();
	keypin_note(false);
}

// Hidden keys (key-pin.md 10.5): what a locked radio showed a cable, all-zero key octets, never replaces a key, is never
// stored and never read as a key, with the radio unlocked or without a PIN too
static void test_hidden(void)
{
	static uint8_t view[STORAGE_SECTOR], file[STORAGE_SECTOR];
	uint8_t got[64], data[240], nkey[sizeof(tkey)], zkey[sizeof(tkey)], zsys[16] = { 0 }, ars[4] = { 1, 0, 0, 0 };
	const uint8_t *v;
	uint32_t id;
	memcpy(nkey, tkey, sizeof(nkey));
	memset(nkey + 5, 0x5A, sizeof(nkey) - 5u);
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	// A read from the locked radio written back once it is unlocked (pin 1), or to a radio without a PIN (pin 0): every
	// key as it was
	for (int pin = 1; pin >= 0; pin--) {
		fresh();
		CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 3100999));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
		CHECK(codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, skey, sizeof(skey)));
		keypin_note(true);
		keypin_lock();
		CHECK(codeplug_kv_read(AREA, view, STORAGE_SECTOR));
		CHECK(value_in(view, CODEPLUG_KEY_TRAFFIC + 3u, &v) == (int)sizeof(tkey) && zeros(v + 5, sizeof(tkey) - 5u));
		CHECK(value_in(view, CODEPLUG_KEY_SYS_KEY + 1u, &v) == (int)sizeof(skey) && zeros(v, sizeof(skey)));
		if (pin) {
			keypin_unlock();
		} else {
			keypin_note(false);
		}
		memcpy(file, view, STORAGE_SECTOR);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
		      memcmp(got, tkey, sizeof(tkey)) == 0);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == (int)sizeof(skey) &&
		      memcmp(got, skey, sizeof(skey)) == 0);
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 3100999);
		// An edited file: the hidden key under other metadata keeps the radio's value whole; a hidden key and a
		// hidden system secret the radio doesn't hold are dropped, a later entry of the key with them; a real new
		// key is loaded and a setting taken, as any unlocked write
		zkey[4] = 0x80;
		uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey));
		zkey[4] = 0;
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, zkey, sizeof(zkey)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_SYS_KEY + 2u, zsys, sizeof(zsys)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 6u, nkey, sizeof(nkey)));
		len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 5u, nkey, sizeof(nkey)));
		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
		      memcmp(got, tkey, sizeof(tkey)) == 0);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 6u, got, sizeof(got)) == (int)sizeof(nkey) &&
		      memcmp(got, nkey, sizeof(nkey)) == 0);
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 5u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 2u, &v) == -1);
		// The system secret the file left out is gone, as any unlocked write deletes
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 1u, &v) == -1);
		// A radio without an area: the hidden keys bring nothing, the rest is written
		fresh();
		area_file(file, data, len);
		CHECK(codeplug_kv_commit(AREA, file));
		CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
		CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 3u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 5u, &v) == -1 &&
		      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 2u, &v) == -1);
		CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 6u, got, sizeof(got)) == (int)sizeof(nkey));
		CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 1);
	}
	keypin_lock();
	keypin_note(false);
}

// No writer stores an all-zero key (codeplug_kv_write): the batch fails whole
static void test_zero_key_set(void)
{
	uint8_t got[64], zkey[sizeof(tkey)], zsys[16] = { 0 };
	uint32_t id;
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	CHECK(codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, zkey, sizeof(zkey)) && !codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, zsys, sizeof(zsys)) && !codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, skey, sizeof(skey)));
	CHECK(!codeplug_kv_hidden(CODEPLUG_KEY_TRAFFIC, zkey, 5) && !codeplug_kv_hidden(CODEPLUG_KEY_SYS_KEY, zsys, 0));
	CHECK(!codeplug_kv_hidden(CODEPLUG_KEY_ARS_SERVER, zsys, 4) && !codeplug_kv_hidden(CODEPLUG_KEY_CH_TAG, zsys, 8));
	fresh();
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 7));
	uint32_t writes = sector_writes();
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 4u, zkey, sizeof(zkey)));	// a new key
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey)));	// over a stored one
	CHECK(!codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, zsys, sizeof(zsys)));
	uint8_t five[4] = { 5, 0, 0, 0 };
	codeplug_kv_op_t ops[2] = { { CODEPLUG_KEY_ARS_SERVER, 4, five }, { CODEPLUG_KEY_TRAFFIC + 4u, sizeof(zkey), zkey } };
	CHECK(!codeplug_kv_write(ops, 2));
	CHECK(sector_writes() == writes);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 7);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == (int)sizeof(tkey) &&
	      memcmp(got, tkey, sizeof(tkey)) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 4u, NULL, 0) == -1 && codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, NULL, 0) == -1);
	// Not a key: a traffic key's metadata alone, an empty secret, zeros in any other record
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 4u, zkey, 5) && codeplug_kv_set(CODEPLUG_KEY_SYS_KEY + 1u, zsys, 0));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_CH_TAG + 2u, zsys, 8) && codeplug_kv_set_u32(CODEPLUG_KEY_ARS_SERVER, 0));
}

// An all-zero key already in the flash (stored by a firmware before this rule) is no key to any reader, and a later
// entry of its key doesn't take its place
static void test_zero_key_read(void)
{
	uint8_t got[64], data[160], zkey[sizeof(tkey)], ars[4] = { 9, 0, 0, 0 };
	uint16_t k;
	uint32_t id;
	memcpy(zkey, tkey, sizeof(zkey));
	memset(zkey + 5, 0, sizeof(zkey) - 5u);
	fresh();
	uint16_t len = entry(data, CODEPLUG_KEY_TRAFFIC + 3u, zkey, sizeof(zkey));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_ARS_SERVER, ars, 4));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 3u, tkey, sizeof(tkey)));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_SYS_KEY + 1u, zkey + 5, 16));
	len = (uint16_t)(len + entry(data + len, CODEPLUG_KEY_TRAFFIC + 4u, tkey, sizeof(tkey)));
	raw_area(data, len, CODEPLUG_KV_VERSION, CODEPLUG_KV_HDR, false);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 3u, got, sizeof(got)) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_SYS_KEY + 1u, got, sizeof(got)) == -1);
	CHECK(codeplug_kv_get_id(CODEPLUG_KEY_ARS_SERVER, &id) && id == 9);
	codeplug_kv_cursor_t c;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, CODEPLUG_KEY_ZONE_TAG - 1u);
	CHECK(codeplug_kv_next(&c, &k, got, sizeof(got)) == (int)sizeof(tkey) && k == CODEPLUG_KEY_TRAFFIC + 4u);
	CHECK(codeplug_kv_next(&c, &k, got, sizeof(got)) == -1);
	// Written back as read (a cable sees the stored bytes): the zero key goes, with the later entry of its key
	static uint8_t file[STORAGE_SECTOR];
	const uint8_t *v;
	CHECK(codeplug_kv_read(AREA, file, STORAGE_SECTOR));
	CHECK(codeplug_kv_commit(AREA, file));
	CHECK(codeplug_kv_check(&sim_flash_data[AREA]) == CODEPLUG_KV_VALID);
	CHECK(value_in(&sim_flash_data[AREA], CODEPLUG_KEY_TRAFFIC + 3u, &v) == -1 &&
	      value_in(&sim_flash_data[AREA], CODEPLUG_KEY_SYS_KEY + 1u, &v) == -1);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 4u, got, sizeof(got)) == (int)sizeof(tkey));
}
#endif

// A secret stored with all-zero key octets by an older build: no reader sees it, a remove doesn't find it, and the
// next rewrite of the area drops it with a later entry of its key (codeplug-settings.md 4)
static void test_zero_secret_dropped(void)
{
	uint8_t d[200], zk[5 + 32] = { 0, 1, 9, 0, 0 }, real[5 + 32] = { 0, 1, 9, 0, 0 }, other[5 + 32] = { 0, 1, 4, 0, 0 };
	uint8_t got[5 + 32];
	uint16_t len = 0, l, n;
	uint32_t ars = 3100999;
	memset(&real[5], 0x5A, 32);
	memset(&other[5], 0x33, 32);
	fresh();
	len += entry(&d[len], CODEPLUG_KEY_ARS_SERVER, &ars, 4);
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 2u, zk, sizeof(zk));
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 1u, other, sizeof(other));
	len += entry(&d[len], CODEPLUG_KEY_TRAFFIC + 2u, real, sizeof(real));	// behind the all-zero one: absent too
	raw_area(d, len, 1, 16, false);
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 4);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 2u, got, sizeof(got)) == -1);
	codeplug_kv_cursor_t c;
	uint16_t k;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC + 2u, CODEPLUG_KEY_TRAFFIC + 2u);
	CHECK(codeplug_kv_next(&c, &k, NULL, 0) < 0);	// a walk doesn't find it: an OTAR erase has no record to remove
	// Any write of the area takes both entries out
	CHECK(codeplug_kv_set_u32(CODEPLUG_KEY_IP_GATEWAY, 3100001));
	CHECK(codeplug_kv_info(&l, &n) == CODEPLUG_KV_VALID && n == 3);
	CHECK(memmem(&sim_flash_data[AREA], STORAGE_SECTOR, zk, sizeof(zk)) == NULL &&
	      memmem(&sim_flash_data[AREA], STORAGE_SECTOR, &real[5], 32) == NULL);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_TRAFFIC + 1u, got, sizeof(got)) == (int)sizeof(other) &&
	      memcmp(got, other, sizeof(other)) == 0);
}

int main(void)
{
	test_zero_secret_dropped();
	test_blank();
	test_edits();
	test_foreign();
	test_invalid();
	test_check();
	test_full();
	test_header_kept();
	test_batch();
	test_remove();
	test_walk();
	test_keep();
	test_scalar();
	test_head();
	test_serial_commit();
	test_power_cut();
#if CONFIG_KEY_PIN
	test_keypin();
	test_guarded();
	test_hidden();
	test_zero_key_set();
	test_zero_key_read();
#endif
	sim_flash_free();
	if (failures) {
		printf("codeplugKvTest: %d failure(s)\n", failures);
		return 1;
	}
	printf("codeplugKvTest: all passed\n");
	return 0;
}
