// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Storing a key from key fill (core/codeplug/key_store.c key_store_put, docs/spec/key-fill.md 8) on a simulated NOR
// flash with an in-memory settings record: a privacy slot and its check value, the radio core told only for the slot
// in use with privacy on; traffic keys into the system that matches by type and identity (empty identity: the type's
// only system), a record of that system, algorithm and key ID replaced, else a new one; and the refusals (no system,
// ambiguous, bad lengths, an unsupported class, a full area). Every stored key read back through the key list
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codeplug/key_store.h"
#include "codeplug/key_name.h"
#include "otar/otar_net.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "settings/settings.h"
#include "dmr/dmrPrivacy.h"
#include "radio/radio.h"
#include "storage/storage.h"
#include "support/kcv.h"
#include "hal_time.h"
#include "sim/sim_flash.h"

#if !KEY_STORE || !CONFIG_DMR_PRIVACY || !CODEPLUG_MODE_RECORDS
#error "keyStoreTest needs CONFIG_KEY_CHECK, CONFIG_DMR_PRIVACY and CODEPLUG_MODE_RECORDS"
#endif

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

// The firmware's pieces this test stands in for: the storage lock, the clock, the settings record, the radio core
void storage_lock(void) {}
void storage_unlock(void) {}
uint32_t hal_millis(void) { return 1000u; }

static settings_t settings;
static int settings_ends;
void settings_read(settings_t *out) { *out = settings; }
uint32_t settings_read_field(size_t offset, size_t size)	// as settings.c: one 1, 2 or 4-byte field
{
	uint32_t v = 0;
	if ((size != 1 && size != 2 && size != 4) || offset > sizeof settings || size > sizeof settings - offset)
		return 0;
	if (size == 1) {
		v = ((const uint8_t *)&settings)[offset];
	} else if (size == 2) {
		uint16_t h;
		memcpy(&h, (const uint8_t *)&settings + offset, sizeof h);
		v = h;
	} else {
		memcpy(&v, (const uint8_t *)&settings + offset, sizeof v);
	}
	return v;
}
settings_t *settings_begin(void) { return &settings; }
void settings_end(uint32_t now_ms) { (void)now_ms; settings_ends++; }

static bool view_privacy;
static int privacy_reqs;
static uint8_t req_type;
static uint16_t req_key;
bool radio_dmr_privacy_on(void)
{
	return view_privacy;
}
void radio_req_dmr_privacy(uint8_t type, uint16_t key)
{
	privacy_reqs++;
	req_type = type;
	req_key = key;
}

#define FLASH_SIZE	0x200000u
static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0x000000u, .openfw_flash = 0x020000u, .openfw_end = FLASH_SIZE,
	.calibration_addr = 0x10000u, .calibration_size = 0x200u,
};
static band_t bands[] = { { 136000000, 174000000, true }, { 400000000, 480000000, true } };
const board_t board = { .name = "test", .bands = bands, .band_count = 2, .power_count = 9, .flash = &sim_flash };

#define TYPE_A	0x80u	// a system type with no AES algorithm: hashed check values
#define TYPE_B	0x81u
#define ALG	0x84u

static void fresh(void)
{
	sim_flash_create(FLASH_SIZE, &map);
	CHECK(storage_init());
	codeplug_init();
	memset(&settings, 0, sizeof settings);
	settings_ends = privacy_reqs = 0;
	view_privacy = false;
}

// System n of type, its block starting with the identity
static void put_system(uint8_t n, uint8_t type, const char *name, const uint8_t *identity, uint8_t id_len)
{
	uint8_t v[CODEPLUG_SYS_HDR + 12];
	memset(v, 0, sizeof v);
	v[0] = type;
	v[3] = id_len;
	memset(&v[12], 0xFF, CODEPLUG_NAME_LEN);
	memcpy(&v[12], name, strlen(name));
	if (id_len != 0)
		memcpy(&v[CODEPLUG_SYS_HDR], identity, id_len);
	memset(&v[CODEPLUG_SYS_HDR + id_len], 0x5A, 4);		// the type's own fields after the identity
	CHECK(codeplug_kv_set((uint16_t)(CODEPLUG_KEY_SYSTEM + n), v, (uint16_t)(CODEPLUG_SYS_HDR + id_len + 4u)));
}

static key_put_t traffic(uint8_t type, const uint8_t *identity, uint8_t id_len, uint16_t key_id, const uint8_t *key,
			 uint8_t key_len)
{
	key_put_t p;
	memset(&p, 0, sizeof p);
	p.cls = KCV_CLASS_TRAFFIC;
	p.type = type;
	p.alg = ALG;
	p.key_id = key_id;
	p.flags = 0x11;		// 0x01 is CODEPLUG_TRAFFIC_F_OTAR: never stored from a key filled (otar.md 39)
	p.id_len = id_len;
	if (id_len != 0)
		memcpy(p.identity, identity, id_len);
	p.key_len = key_len;
	p.key = key;
	return p;
}

static int traffic_count(void)
{
	codeplug_kv_cursor_t c;
	uint16_t k;
	int n = 0;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + 0x3FFu));
	while (codeplug_kv_next(&c, &k, NULL, 0) >= 0)
		n++;
	return n;
}

// The key list's entry for record key k, or false
static bool entry_of(uint16_t k, key_entry_t *e, uint8_t *key)
{
	for (uint16_t i = 0; key_store_get(i, e, key); i++)
		if (e->cls == KCV_CLASS_TRAFFIC && e->record == k)
			return true;
	return false;
}

static void test_privacy(void)
{
	fresh();
	uint8_t kcv[KCV_LEN], want[KCV_LEN];
	const uint8_t value[4] = { 0x00, 0x00, 0x12, 0x34 };
	key_put_t p = { .cls = KCV_CLASS_PRIVACY, .type = DMR_PRIVACY_ANYTONE_BP, .slot = 3, .key_len = 4, .key = value };
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED);
	CHECK(settings.privacy_type[2] == DMR_PRIVACY_ANYTONE_BP && settings.privacy_key[2] == 0x1234u);
	CHECK(settings.privacy_type[0] == 0 && settings.privacy_active == 0 && settings_ends == 1);
	CHECK(kcv_privacy(DMR_PRIVACY_ANYTONE_BP, 0x1234u, want) && memcmp(kcv, want, KCV_LEN) == 0);
	CHECK(privacy_reqs == 0);	// privacy off: nothing loaded
	// The list shows it with the same check value
	key_entry_t e;
	uint8_t key[KEY_STORE_MAX_LEN];
	CHECK(key_store_count() == 1 && key_store_get(0, &e, key));
	CHECK(e.cls == KCV_CLASS_PRIVACY && e.slot == 3 && e.kcv_ok && memcmp(e.kcv, kcv, KCV_LEN) == 0);
	CHECK(memcmp(key, value, 4) == 0);

	// Slot 3 is in use but privacy is off: stored, not loaded
	settings.privacy_active = 3;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && privacy_reqs == 0);
	// On: the radio core takes it at once
	view_privacy = true;
	const uint8_t v2[4] = { 0x00, 0x00, 0xBE, 0xEF };
	p.key = v2;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && privacy_reqs == 1 && req_type == DMR_PRIVACY_ANYTONE_BP &&
	      req_key == 0xBEEFu && settings.privacy_key[2] == 0xBEEFu);
	// Another slot than the one in use: not loaded
	p.slot = 2;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && privacy_reqs == 1 && settings.privacy_key[1] == 0xBEEFu);
	// No slot saved in use yet while on: the radio core's slot 1
	settings.privacy_active = 0;
	const uint8_t v3[4] = { 0x00, 0x00, 0x00, 0x2A };
	key_store_put(&(key_put_t){ .cls = KCV_CLASS_PRIVACY, .type = DMR_PRIVACY_MOTOROLA_BP, .slot = 1, .key_len = 4,
				    .key = v3 }, kcv);
	CHECK(privacy_reqs == 2 && req_type == DMR_PRIVACY_MOTOROLA_BP && req_key == 42 && settings.privacy_key[0] == 42);
	CHECK(kcv_privacy(DMR_PRIVACY_MOTOROLA_BP, 42, want) && memcmp(kcv, want, KCV_LEN) == 0);

	// Refused: a slot out of range, a length not 4, type off or unknown, a key the type doesn't take, past 16 bits
	int ends = settings_ends;
	p.key = value;
	p.slot = 0;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p.slot = SETTINGS_PRIVACY_KEYS + 1;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p.slot = 1;
	p.key_len = 3;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p.key_len = 4;
	p.type = DMR_PRIVACY_OFF;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p.type = DMR_PRIVACY_NUM_TYPES;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p.type = DMR_PRIVACY_MOTOROLA_BP;	// 1..255 only
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	const uint8_t wide[4] = { 0x00, 0x01, 0x00, 0x01 };
	p.type = DMR_PRIVACY_ANYTONE_BP;
	p.key = wide;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	CHECK(settings_ends == ends && settings.privacy_key[0] == 42);
	const uint8_t zero[KCV_LEN] = { 0 };
	CHECK(memcmp(kcv, zero, KCV_LEN) == 0);	// nothing stored: zeros
}

static void test_identity(void)
{
	fresh();
	const uint8_t id[5] = { 0x01, 0x23, 0x0B, 0x45, 0x03 };
	put_system(3, TYPE_A, "Wide", id, 5);
	put_system(4, TYPE_A, "Plain", NULL, 0);
	uint8_t out[8];
	CHECK(key_store_identity(3, out, sizeof out) == 5 && memcmp(out, id, 5) == 0);
	CHECK(key_store_identity(3, out, 4) == -1);	// longer than cap
	CHECK(key_store_identity(4, out, sizeof out) == 0);
	CHECK(key_store_identity(5, out, sizeof out) == -1);	// gone
	CHECK(key_store_identity(0xFF, out, sizeof out) == -1);
}

static void test_traffic(void)
{
	fresh();
	const uint8_t id3[5] = { 0x01, 0x23, 0x0B, 0x45, 0x03 }, id6[5] = { 0x01, 0x23, 0x0B, 0x45, 0x04 };
	put_system(3, TYPE_A, "Wide", id3, 5);
	put_system(6, TYPE_A, "Other", id6, 5);
	put_system(9, TYPE_B, "Bee", NULL, 0);
	uint8_t kcv[KCV_LEN], want[KCV_LEN];
	const uint8_t k1[16] = { 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF };
	const uint8_t k2[8] = { 0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7 };
	// A record of another system already at the first key: the new one goes after it
	const uint8_t other[5 + 2] = { 6, ALG, 0x01, 0x00, 0, 0xC1, 0xC2 };
	CHECK(codeplug_kv_set(CODEPLUG_KEY_TRAFFIC + 0, other, sizeof other));

	// New: matched by type and identity (system 3, not 6)
	key_put_t p = traffic(TYPE_A, id3, 5, 0x0001, k1, sizeof k1);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED);
	CHECK(kcv_traffic(TYPE_A, ALG, k1, sizeof k1, want) && memcmp(kcv, want, KCV_LEN) == 0);
	uint8_t key[KEY_STORE_MAX_LEN];
	CHECK(codeplug_traffic_key(3, ALG, 0x0001, key, sizeof key) == 16 && memcmp(key, k1, 16) == 0);
	key_entry_t e;
	CHECK(entry_of(CODEPLUG_KEY_TRAFFIC + 1, &e, key) && e.system == 3 && e.key_id == 1 && e.flags == 0x10 &&
	      e.kcv_ok && memcmp(e.kcv, kcv, KCV_LEN) == 0 && strcmp(e.name, "Wide") == 0);
	CHECK(traffic_count() == 2);

	// The same system, algorithm and key ID: replaced in place, even with another length
	p = traffic(TYPE_A, id3, 5, 0x0001, k2, sizeof k2);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && traffic_count() == 2);
	CHECK(codeplug_traffic_key(3, ALG, 0x0001, key, sizeof key) == 8 && memcmp(key, k2, 8) == 0);
	CHECK(kcv_traffic(TYPE_A, ALG, k2, sizeof k2, want) && memcmp(kcv, want, KCV_LEN) == 0);
	CHECK(entry_of(CODEPLUG_KEY_TRAFFIC + 1, &e, NULL) && e.len == 8);

	// Another key ID: a new record at the next free key; system 6's record is untouched
	p = traffic(TYPE_A, id3, 5, 0x0102, k1, sizeof k1);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && traffic_count() == 3);
	CHECK(entry_of(CODEPLUG_KEY_TRAFFIC + 2, &e, NULL) && e.system == 3 && e.key_id == 0x0102);
	CHECK(codeplug_traffic_key(6, ALG, 0x0001, key, sizeof key) == 2 && key[0] == 0xC1);
	// The other system by its identity, same algorithm and key ID as system 3's first: its own record replaced
	p = traffic(TYPE_A, id6, 5, 0x0001, k2, 4);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && traffic_count() == 3);
	CHECK(codeplug_traffic_key(6, ALG, 0x0001, key, sizeof key) == 4 && key[0] == 0xB0);
	CHECK(codeplug_traffic_key(3, ALG, 0x0001, key, sizeof key) == 8);

	// A gap fills first: remove record 1, the next new key lands there
	CHECK(codeplug_kv_remove(CODEPLUG_KEY_TRAFFIC + 1));
	p = traffic(TYPE_A, id3, 5, 0x0003, k1, 1);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && entry_of(CODEPLUG_KEY_TRAFFIC + 1, &e, NULL) && e.key_id == 3);

	// Empty identity: the type's only system (type B's 9)
	p = traffic(TYPE_B, NULL, 0, 0x0007, k1, KEY_STORE_MAX_LEN > 16 ? 16 : KEY_STORE_MAX_LEN);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && codeplug_traffic_key(9, ALG, 7, key, sizeof key) == 16);
	// ... ambiguous for type A, which has two
	uint8_t zero[KCV_LEN] = { 0 };
	int before = traffic_count();
	p = traffic(TYPE_A, NULL, 0, 0x0009, k1, 16);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_AMBIGUOUS && memcmp(kcv, zero, KCV_LEN) == 0);
	// No system: an identity no system has, a type no system has, an identity the system has but a type it hasn't
	const uint8_t idx[5] = { 9, 9, 9, 9, 9 };
	p = traffic(TYPE_A, idx, 5, 1, k1, 16);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_NO_SYSTEM);
	p = traffic(0x82, NULL, 0, 1, k1, 16);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_NO_SYSTEM);
	p = traffic(TYPE_B, id3, 5, 1, k1, 16);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_NO_SYSTEM);
	// A prefix of the identity is not the identity
	p = traffic(TYPE_A, id3, 4, 1, k1, 16);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_NO_SYSTEM);
	// Bad lengths: no key, past the longest, an identity past 8
	p = traffic(TYPE_A, id3, 5, 1, k1, 0);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	uint8_t big[KEY_STORE_MAX_LEN + 1];
	memset(big, 0x11, sizeof big);
	p = traffic(TYPE_A, id3, 5, 1, big, KEY_STORE_MAX_LEN + 1);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	p = traffic(TYPE_A, id3, 5, 1, big, KEY_STORE_MAX_LEN);
	p.id_len = 9;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_BAD);
	CHECK(traffic_count() == before);
	// The longest key is taken
	p = traffic(TYPE_A, id3, 5, 0x0010, big, KEY_STORE_MAX_LEN);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_STORED && traffic_count() == before + 1);
	CHECK(kcv_traffic(TYPE_A, ALG, big, KEY_STORE_MAX_LEN, want) && memcmp(kcv, want, KCV_LEN) == 0);

	// A page of entries from one walk is what key_store_get gives one by one, the count too, at every start and size
	uint16_t total = 0, n = key_store_count();
	key_entry_t page[4], one;
	CHECK(n >= 5);
	for (uint16_t first = 0; first <= n; first++) {
		for (uint16_t max = 0; max <= 4; max++) {
			uint16_t got = key_store_window(first, page, max, &total);
			CHECK(total == n && got == (uint16_t)(first + max <= n ? max : n - first));
			for (uint16_t i = 0; i < got; i++) {
				CHECK(key_store_get((uint16_t)(first + i), &one, NULL));
				CHECK(memcmp(&one, &page[i], sizeof one) == 0);
			}
		}
	}
	// ... and an entry by its record, with its key
	CHECK(key_store_get(1, &one, NULL) && one.cls == KCV_CLASS_TRAFFIC);
	uint8_t k_a[KEY_STORE_MAX_LEN], k_b[KEY_STORE_MAX_LEN];
	key_entry_t two;
	CHECK(key_store_get(1, &one, k_a) && key_store_get_record(one.record, &two, k_b));
	CHECK(memcmp(&one, &two, sizeof one) == 0 && memcmp(k_a, k_b, one.len) == 0);
	CHECK(!key_store_get_record(CODEPLUG_KEY_TRAFFIC + 0x3FF, &two, NULL) && !key_store_get_record(0, &two, NULL));
}

static void test_unsupported(void)
{
	fresh();
	uint8_t kcv[KCV_LEN];
	const uint8_t value[4] = { 0, 0, 0, 1 };
	key_put_t p = { .cls = 0, .key_len = 4, .key = value };
	CHECK(key_store_put(&p, kcv) == KEY_PUT_UNSUPPORTED);
	p.cls = 3;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_UNSUPPORTED);
	p.cls = 0xFF;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_UNSUPPORTED);
}

// The area full: the write fails, nothing changes
static void test_full(void)
{
	fresh();
	const uint8_t id[2] = { 0x77, 0x01 };
	put_system(1, TYPE_A, "Full", id, 2);
	uint8_t filler[256];
	memset(filler, 0xEE, sizeof filler);
	uint16_t k = CODEPLUG_KEY_TARGET;
	// Big values until one doesn't fit, then smaller ones, until not even one octet does
	for (uint16_t len = sizeof filler; len >= 1; len = (uint16_t)(len / 2u))
		while (k < CODEPLUG_KEY_TARGET + 0x7FFu && codeplug_kv_set(k, filler, len))
			k++;
	CHECK(!codeplug_kv_set(k, filler, 1));
	uint8_t kcv[KCV_LEN];
	const uint8_t key[16] = { 1 };
	key_put_t p = traffic(TYPE_A, id, 2, 1, key, sizeof key);
	CHECK(key_store_put(&p, kcv) == KEY_PUT_WRITE_FAILED && traffic_count() == 0);
	uint8_t zero[KCV_LEN] = { 0 };
	CHECK(memcmp(kcv, zero, KCV_LEN) == 0);
}

// An OTAR net's roster (otar_net.c, otar.md 5): records in, found by DMR ID, replaced in place, a page of them, the
// roster full, cleared; the join payload built and parsed, strict
static void test_roster(void)
{
	fresh();
	otar_member_t m, got, page[4];
	uint16_t total;
	memset(&m, 0, sizeof m);
	CHECK(otar_roster_window(0, page, 4, &total) == 0 && total == 0 && !otar_roster_find(4678512, &got));
	for (uint32_t i = 0; i < 5; i++) {
		m.id = 4678512u + i;
		m.rank = i == 0 ? 1 : 0;
		memset(m.pub, (int)(0x30 + i), sizeof m.pub);
		CHECK(otar_roster_put(&m));
	}
	CHECK(otar_roster_window(0, page, 4, &total) == 4 && total == 5 && page[0].id == 4678512u && page[0].rank == 1);
	CHECK(otar_roster_window(3, page, 4, &total) == 2 && page[1].id == 4678516u && page[1].pub[0] == 0x34);
	CHECK(otar_roster_find(4678514, &got) && got.rank == 0 && got.pub[31] == 0x32);
	// The same DMR ID again: replaced, not added
	m.id = 4678514u;
	m.rank = 2;
	memset(m.pub, 0x77, sizeof m.pub);
	CHECK(otar_roster_put(&m));
	CHECK(otar_roster_window(0, NULL, 0, &total) == 0 && total == 5);
	CHECK(otar_roster_find(4678514, &got) && got.rank == 2 && got.pub[0] == 0x77);
	// A record that doesn't unpack is skipped: a bad rank, a short one
	uint8_t bad[OTAR_REC_LEN];
	otar_member_pack(&m, bad);
	bad[3] = 9;
	CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 60u, bad, sizeof bad));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 61u, bad, 5));
	CHECK(otar_roster_window(0, NULL, 0, &total) == 0 && total == 5);
	// Full at 64 records (the two bad ones hold their slots until cleared)
	for (uint32_t i = 5; i < 70; i++) {
		m.id = 4679000u + i;
		bool ok = otar_roster_put(&m);
		CHECK(ok == (i < 5u + 57u));
	}
	CHECK(otar_roster_clear());
	CHECK(otar_roster_window(0, NULL, 0, &total) == 0 && total == 0);
	uint16_t k;
	codeplug_kv_cursor_t c;
	codeplug_kv_begin(&c, CODEPLUG_KEY_OTAR_ROSTER, CODEPLUG_KEY_OTAR_ROSTER + 63u);
	CHECK(codeplug_kv_next(&c, &k, NULL, 0) < 0);

	// The join payload
	uint8_t p[8];
	uint16_t net;
	uint8_t rank;
	CHECK(otar_join_build(0x1A2B, 1, p, sizeof p) == (int)OTAR_JOIN_LEN);
	CHECK(otar_join_parse(p, OTAR_JOIN_LEN, &net, &rank) && net == 0x1A2B && rank == 1);
	CHECK(!otar_join_parse(p, OTAR_JOIN_LEN - 1, &net, &rank) && !otar_join_parse(NULL, 5, &net, &rank));
	p[4] = 1;
	CHECK(!otar_join_parse(p, OTAR_JOIN_LEN, &net, &rank));
	p[4] = 0;
	p[0] = 2;
	CHECK(!otar_join_parse(p, OTAR_JOIN_LEN, &net, &rank));
	CHECK(otar_join_build(0, 1, p, sizeof p) == 0 && otar_join_build(1, 0, p, sizeof p) == 0 &&
	      otar_join_build(1, 5, p, sizeof p) == 0 && otar_join_build(1, 1, p, 4) == 0);
}

// Traffic key record n as the Codeplug Editor writes it: system, algorithm ALG, key ID, flags 0x01, the key
static void put_record(uint16_t n, uint8_t system, uint16_t key_id, const uint8_t *key, uint8_t len)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR + 64];
	v[0] = system;
	v[1] = ALG;
	v[2] = (uint8_t)key_id;
	v[3] = (uint8_t)(key_id >> 8);
	v[4] = 0x01;
	memcpy(&v[CODEPLUG_TRAFFIC_HDR], key, len);
	CHECK(codeplug_kv_set((uint16_t)(CODEPLUG_KEY_TRAFFIC + n), v, (uint16_t)(CODEPLUG_TRAFFIC_HDR + len)));
}

// A page from one walk (key_store_window) is what key_store_get gives one entry at a time, the count too, at every
// start and size (from #1077's keyStoreTest)
static void test_window(void)
{
	fresh();
	put_system(3, TYPE_A, "Wide", NULL, 0);
	const uint8_t k[6] = { 1, 2, 3, 4, 5, 6 };	// the longest record's key below
	for (uint16_t i = 0; i < 6; i++)
		put_record((uint16_t)(i * 2u), 3, (uint16_t)(i + 1u), k, (uint8_t)(i + 1u));
	put_record(1, 4, 0x0099, k, 4);	// no system 4: skipped, in the middle
	settings.privacy_type[2] = DMR_PRIVACY_ANYTONE_BP;
	settings.privacy_key[2] = 0x0BEEu;
	settings.privacy_type[3] = DMR_PRIVACY_MOTOROLA_BP;
	settings.privacy_key[3] = 9;
	uint16_t total = 0, n = key_store_count();
	key_entry_t page[4], one;
	CHECK(n == 8);
	for (uint16_t first = 0; first <= n; first++) {
		for (uint16_t max = 0; max <= 4; max++) {
			uint16_t got = key_store_window(first, page, max, &total);
			CHECK(total == n && got == (uint16_t)(first + max <= n ? max : n - first));
			for (uint16_t i = 0; i < got; i++) {
				const key_entry_t *r = &page[i];
				CHECK(key_store_get((uint16_t)(first + i), &one, NULL));
				CHECK(r->cls == one.cls && r->type == one.type && r->kcv_ok == one.kcv_ok &&
				      r->key_id == one.key_id && memcmp(r->kcv, one.kcv, KCV_LEN) == 0 &&
				      r->slot == one.slot && r->system == one.system && r->record == one.record &&
				      r->len == one.len && strcmp(r->name, one.name) == 0);
			}
		}
	}
}

// Privacy > Generate a key's store (key_store_put_to, group-key-fill.md 8.2): into the system named by its number, not
// by identity (two type 6 systems of no identity); a type 5 system's key ID stays unique whatever its algorithm
static void test_put_to(void)
{
	fresh();
	put_system(1, CODEPLUG_SYSTYPE_DMR_KW_SCR, "Priv A", NULL, 0);
	put_system(2, CODEPLUG_SYSTYPE_DMR_KW_SCR, "Priv B", NULL, 0);
	static const uint8_t id5[1] = { 7 };
	put_system(3, CODEPLUG_SYSTYPE_DMR_AES, "AES", id5, 1);
	static const uint8_t kw[2] = { 0x39, 0x30 };	// 12345
	key_put_t p = traffic(CODEPLUG_SYSTYPE_DMR_KW_SCR, NULL, 0, 4, kw, sizeof kw);
	p.alg = 3;
	uint8_t kcv[KCV_LEN], want[KCV_LEN];
	uint16_t rec = 0;
	CHECK(key_store_put(&p, kcv) == KEY_PUT_AMBIGUOUS);	// by identity: which of the two?
	CHECK(key_store_put_to(&p, 2, kcv, &rec) == KEY_PUT_STORED && rec >= CODEPLUG_KEY_TRAFFIC);
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_KW_SCR, 3, kw, sizeof kw, want) && memcmp(kcv, want, KCV_LEN) == 0);
	uint8_t got[4];
	CHECK(codeplug_traffic_key(2, 3, 4, got, sizeof got) == 2 && memcmp(got, kw, 2) == 0);
	CHECK(codeplug_traffic_key(1, 3, 4, got, sizeof got) < 0);
	key_entry_t e;
	CHECK(key_store_get_record(rec, &e, NULL) && e.system == 2 && e.alg == 3 && e.key_id == 4);
	// A system of another type, or none: refused, nothing stored
	int before = traffic_count();
	CHECK(key_store_put_to(&p, 3, kcv, &rec) == KEY_PUT_NO_SYSTEM);
	CHECK(key_store_put_to(&p, 9, kcv, &rec) == KEY_PUT_NO_SYSTEM);
	CHECK(key_store_put_to(&p, 0xFFu, kcv, &rec) == KEY_PUT_NO_SYSTEM && traffic_count() == before);
	// Type 5: an AES-128 key at key ID 9 replaces the AES-256 key there; another system's key ID 9 stays
	static uint8_t k256[32], k128[16];
	memset(k256, 0x11, sizeof k256);
	memset(k128, 0x22, sizeof k128);
	key_put_t a = traffic(CODEPLUG_SYSTYPE_DMR_AES, NULL, 0, 9, k256, sizeof k256);
	a.alg = 0x25;
	CHECK(key_store_put_to(&a, 3, kcv, &rec) == KEY_PUT_STORED);
	p.key_id = 9;
	CHECK(key_store_put_to(&p, 1, kcv, &rec) == KEY_PUT_STORED);
	before = traffic_count();
	key_put_t b = traffic(CODEPLUG_SYSTYPE_DMR_AES, NULL, 0, 9, k128, sizeof k128);
	b.alg = 0x24;
	CHECK(key_store_put_to(&b, 3, kcv, &rec) == KEY_PUT_STORED && traffic_count() == before);
	uint8_t big[32];
	CHECK(codeplug_traffic_key(3, 0x25, 9, big, sizeof big) < 0);
	CHECK(codeplug_traffic_key(3, 0x24, 9, big, sizeof big) == 16 && memcmp(big, k128, 16) == 0);
	CHECK(codeplug_traffic_key(1, 3, 9, got, sizeof got) == 2);
}

// Key names (key_name.h, key-check.md 6): stored, renamed, removed by an empty name; a name belongs to the key slot
// (system, algorithm, key ID), so it stays through a rekey or a reload of that ID and goes with no key's octets; a page
// of entries named from one walk; 32 at most; foreign or damaged records show no name
static void test_names(void)
{
	fresh();
	put_system(1, CODEPLUG_SYSTYPE_DMR_KW_SCR, "Priv", NULL, 0);
	static const uint8_t kw[2] = { 0x01, 0x02 };
	key_put_t p = traffic(CODEPLUG_SYSTYPE_DMR_KW_SCR, NULL, 0, 4, kw, sizeof kw);
	p.alg = 3;
	uint8_t kcv[KCV_LEN];
	uint16_t rec;
	CHECK(key_store_put_to(&p, 1, kcv, &rec) == KEY_PUT_STORED);
	char nm[KEY_NAME_LEN + 1];

	// The rules: letters, digits, spaces, 10 at most, no space first or last
	CHECK(key_name_ok("") && key_name_ok("Ops 1") && key_name_ok("ABCDEFGHIJ"));
	CHECK(!key_name_ok("ABCDEFGHIJK") && !key_name_ok(" Ops") && !key_name_ok("Ops ") && !key_name_ok("Ops-1"));
	CHECK(!key_name_put(1, 3, 4, "Ops-1") && !key_name_put(1, 3, 4, "ABCDEFGHIJK"));

	// None, then stored, then renamed over the same record
	CHECK(key_name_get(1, 3, 4, nm) == 0 && nm[0] == 0);
	CHECK(key_name_put(1, 3, 4, "Ops"));
	CHECK(key_name_get(1, 3, 4, nm) == 3 && strcmp(nm, "Ops") == 0);
	uint8_t raw[KEY_NAME_REC_MAX];
	CHECK(codeplug_kv_get(CODEPLUG_KEY_KEY_NAME, raw, sizeof raw) == 7 && raw[0] == 1 && raw[1] == 3 && raw[2] == 4 &&
	      raw[3] == 0 && memcmp(&raw[4], "Ops", 3) == 0);	// system, algorithm, key ID LE, the name
	CHECK(key_name_put(1, 3, 4, "Tac 2"));
	CHECK(key_name_get(1, 3, 4, nm) == 5 && strcmp(nm, "Tac 2") == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_KEY_NAME + 1u, raw, sizeof raw) < 0);	// the same record, not a second
	// Another slot's name is its own: another algorithm or key ID under the same system
	CHECK(key_name_get(1, 2, 4, nm) == 0 && key_name_get(1, 3, 5, nm) == 0 && key_name_get(2, 3, 4, nm) == 0);

	// A rekey of the same ID (a new key over it), and the key erased then loaded again: the name stays
	static const uint8_t kw2[2] = { 0x55, 0x66 };
	p.key = kw2;
	CHECK(key_store_put_to(&p, 1, kcv, &rec) == KEY_PUT_STORED);
	CHECK(key_name_get(1, 3, 4, nm) == 5 && strcmp(nm, "Tac 2") == 0);
	CHECK(codeplug_kv_remove(rec));
	CHECK(key_name_get(1, 3, 4, nm) == 5);
	CHECK(key_store_put_to(&p, 1, kcv, &rec) == KEY_PUT_STORED && key_name_get(1, 3, 4, nm) == 5);

	// The page's names from one walk: the traffic entry named, a privacy entry and another key not
	key_entry_t page[3];
	memset(page, 0, sizeof page);
	page[0].cls = KCV_CLASS_PRIVACY;
	page[1].cls = KCV_CLASS_TRAFFIC;
	page[1].system = 1;
	page[1].alg = 3;
	page[1].key_id = 4;
	page[2] = page[1];
	page[2].key_id = 6;
	char names[3][KEY_NAME_LEN + 1];
	memset(names, 'x', sizeof names);
	key_name_window(page, 3, names);
	CHECK(names[0][0] == 0 && strcmp(names[1], "Tac 2") == 0 && names[2][0] == 0);

	// An empty name removes the record; removing none is fine
	CHECK(key_name_put(1, 3, 4, ""));
	CHECK(key_name_get(1, 3, 4, nm) == 0 && codeplug_kv_get(CODEPLUG_KEY_KEY_NAME, raw, sizeof raw) < 0);
	CHECK(key_name_put(1, 3, 4, ""));

	// 32 names at most; a 33rd is refused (key_name_room says so first), a rename of one there still goes
	for (uint16_t id = 0; id < KEY_NAME_MAX; id++)
		CHECK(key_name_put(1, 3, (uint16_t)(100u + id), "N"));
	CHECK(!key_name_room(1, 3, 99) && !key_name_put(1, 3, 99, "Late"));
	CHECK(key_name_room(1, 3, 100) && key_name_put(1, 3, 100, "Renamed") && key_name_get(1, 3, 100, nm) == 7);
	CHECK(key_name_put(1, 3, 101, "") && key_name_room(1, 3, 99) && key_name_put(1, 3, 99, "Late"));
	// ... and none of them in OTAR's names' keys (0x7E00-0x7E3F)
	codeplug_kv_cursor_t c;
	uint16_t k;
	int n = 0;
	codeplug_kv_begin(&c, CODEPLUG_KEY_OTAR_NAME, (uint16_t)(CODEPLUG_KEY_OTAR_NAME + OTAR_ROSTER_MAX - 1u));
	while (codeplug_kv_next(&c, &k, NULL, 0) >= 0)
		n++;
	CHECK(n == 0);

	// A damaged record (punctuation) shows no name
	static const uint8_t bad[] = { 1, 3, 7, 0, 'A', '-', 'B' };
	CHECK(codeplug_kv_set(CODEPLUG_KEY_KEY_NAME + 5u, bad, sizeof bad));
	CHECK(key_name_get(1, 3, 7, nm) == 0);
}

int main(void)
{
	test_privacy();
	test_identity();
	test_traffic();
	test_unsupported();
	test_full();
	test_window();
	test_roster();
	test_put_to();
	test_names();
	if (failures != 0) {
		printf("keyStoreTest: %d failure(s)\n", failures);
		return 1;
	}
	printf("keyStoreTest: all passed\n");
	return 0;
}
