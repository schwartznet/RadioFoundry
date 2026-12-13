// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// An OTAR net's roster and joining: see otar_net.h
#include "config.h"
#if CONFIG_OTAR
#include <string.h>
#include "otar/otar_net.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "support/hkdf.h"	// crypto_equal, crypto_wipe
#include "support/sha256.h"

#define ROSTER_LO	CODEPLUG_KEY_OTAR_ROSTER
#define ROSTER_HI	((uint16_t)(CODEPLUG_KEY_OTAR_ROSTER + OTAR_ROSTER_MAX - 1u))
#define NAME_LO		CODEPLUG_KEY_OTAR_NAME
#define NAME_HI		((uint16_t)(CODEPLUG_KEY_OTAR_NAME + OTAR_ROSTER_MAX - 1u))

void otar_member_pack(const otar_member_t *m, uint8_t rec[OTAR_REC_LEN])
{
	rec[0] = (uint8_t)(m->id >> 16);
	rec[1] = (uint8_t)(m->id >> 8);
	rec[2] = (uint8_t)m->id;
	rec[3] = m->rank;
	rec[4] = m->flags;
	memcpy(&rec[5], m->pub, X25519_LEN);
}

bool otar_member_unpack(const uint8_t *rec, int len, otar_member_t *m)
{
	if (len != (int)OTAR_REC_LEN)
		return false;
	m->id = ((uint32_t)rec[0] << 16) | ((uint32_t)rec[1] << 8) | rec[2];
	m->rank = rec[3];
	m->flags = rec[4];
	memcpy(m->pub, &rec[5], X25519_LEN);
	return m->id != 0 && m->id <= CODEPLUG_DMR_ID_MAX && m->rank <= OTAR_RANK_MAX;
}

// The roster's keys before 2026-12-13 (0x1E00-0x1E3F), upstream's Bluetooth paired list since bt-core: each member
// record there moved to its slot of the roster's keys, the new key set and the old removed in one journaled write.
// A paired device's record has its first octet's top bit set (core/bt BT_PEER_REC_FLAGS), a member's never (a DMR ID
// below 0x800000), and a member record's length only by chance: both checked, so a pairing stays. How many moved;
// housekeeping task, once after the start
#define ROSTER_OLD	0x1E00u
unsigned otar_roster_migrate(void)
{
	uint8_t rec[OTAR_REC_LEN];
	uint64_t move = 0;
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len;
	codeplug_kv_begin(&c, ROSTER_OLD, (uint16_t)(ROSTER_OLD + OTAR_ROSTER_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		otar_member_t m;
		if ((rec[0] & 0x80u) == 0u && otar_member_unpack(rec, len, &m))
			move |= (uint64_t)1u << (k - ROSTER_OLD);
	}
	unsigned moved = 0;
	for (uint16_t i = 0; i < OTAR_ROSTER_MAX; i++) {
		if (((move >> i) & 1u) == 0u || codeplug_kv_get((uint16_t)(ROSTER_OLD + i), rec, sizeof rec) != (int)OTAR_REC_LEN)
			continue;
		// A slot already taken in the new keys (a move cut short): the old copy goes, the new one stays
		bool taken = codeplug_kv_get((uint16_t)(ROSTER_LO + i), NULL, 0) >= 0;
		codeplug_kv_op_t ops[2] = {
			{ (uint16_t)(ROSTER_LO + i), OTAR_REC_LEN, rec },
			{ (uint16_t)(ROSTER_OLD + i), CODEPLUG_KV_REMOVE, NULL },
		};
		moved += codeplug_kv_write(taken ? &ops[1] : ops, taken ? 1u : 2u) ? 1u : 0u;
	}
	return moved;
}

uint16_t otar_roster_window(uint16_t first, otar_member_t *out, uint16_t max, uint16_t *total)
{
	uint8_t rec[OTAR_REC_LEN];
	codeplug_kv_cursor_t c;
	uint16_t k, at = 0, filled = 0;
	int len;
	codeplug_kv_begin(&c, ROSTER_LO, ROSTER_HI);
	while ((len = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		otar_member_t m;
		if (!otar_member_unpack(rec, len, &m))
			continue;
		uint16_t n = at++;
		if (n >= first && filled < max)
			out[filled++] = m;
	}
	*total = at;
	return filled;
}

uint16_t otar_roster_each(bool (*fn)(const otar_member_t *m, void *ctx), void *ctx)
{
	uint8_t rec[OTAR_REC_LEN];
	codeplug_kv_cursor_t c;
	uint16_t k, n = 0;
	int len;
	codeplug_kv_begin(&c, ROSTER_LO, ROSTER_HI);
	while ((len = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		otar_member_t m;
		if (!otar_member_unpack(rec, len, &m))
			continue;
		n++;
		if (!fn(&m, ctx))
			break;
	}
	return n;
}

// The record key of this DMR ID, else 0; *free_key the first key without a record (0: none)
static uint16_t key_of(uint32_t id, uint16_t *free_key, otar_member_t *found)
{
	uint8_t rec[OTAR_REC_LEN];
	bool used[OTAR_ROSTER_MAX];
	codeplug_kv_cursor_t c;
	uint16_t k, hit = 0;
	int len;
	memset(used, 0, sizeof used);
	codeplug_kv_begin(&c, ROSTER_LO, ROSTER_HI);
	while ((len = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		used[k - ROSTER_LO] = true;
		otar_member_t m;
		if (hit == 0 && otar_member_unpack(rec, len, &m) && m.id == id) {
			hit = k;
			if (found != NULL)
				*found = m;
		}
	}
	if (free_key != NULL) {
		*free_key = 0;
		for (uint16_t i = 0; i < OTAR_ROSTER_MAX && *free_key == 0; i++)
			if (!used[i])
				*free_key = (uint16_t)(ROSTER_LO + i);
	}
	return hit;
}

bool otar_roster_find(uint32_t id, otar_member_t *m)
{
	return key_of(id, NULL, m) != 0;
}

bool otar_roster_put(const otar_member_t *m)
{
	uint16_t free_key, k = key_of(m->id, &free_key, NULL);
	if (k == 0)
		k = free_key;
	if (k == 0)
		return false;
	uint8_t rec[OTAR_REC_LEN];
	otar_member_pack(m, rec);
	return codeplug_kv_set(k, rec, sizeof rec);
}

// Every record in lo..hi removed, one at a time: a roster is at most 64 small records
static bool clear_range(uint16_t lo, uint16_t hi)
{
	codeplug_kv_cursor_t c;
	uint16_t k;
	for (;;) {
		codeplug_kv_begin(&c, lo, hi);
		if (codeplug_kv_next(&c, &k, NULL, 0) < 0)
			return true;
		if (!codeplug_kv_remove(k))
			return false;
	}
}

bool otar_roster_clear(void)
{
	// The names go with the roster they name (otar.md 45): a next net's member of the same DMR ID starts unnamed. The
	// policy and its PIN too (58): a new net starts from the default, and a forgotten PIN ends with its net
	return clear_range(ROSTER_LO, ROSTER_HI) && clear_range(NAME_LO, NAME_HI) &&
	       clear_range(CODEPLUG_KEY_OTAR_POLICY, CODEPLUG_KEY_OTAR_POLICY);
}

void otar_policy_default(otar_policy_t *p)
{
	memset(p, 0, sizeof *p);
}

void otar_policy_pack(const otar_policy_t *p, uint8_t rec[OTAR_POLICY_REC])
{
	uint8_t w = p->wrong > OTAR_PIN_WRONG_MAX ? OTAR_PIN_WRONG_MAX : p->wrong;
	rec[0] = OTAR_POLICY_FORMAT;
	rec[1] = (uint8_t)(p->flags & OTAR_POL_FLAGS);
	rec[2] = p->co < OTAR_POL_CO_N ? p->co : 0u;
	rec[3] = p->xp;
	rec[4] = (uint8_t)((p->pin_set ? OTAR_PIN_SET : 0u) | (w << OTAR_PIN_WRONG_SHIFT));
	memcpy(&rec[5], p->salt, OTAR_PIN_SALT_LEN);
	memcpy(&rec[5 + OTAR_PIN_SALT_LEN], p->hash, OTAR_PIN_HASH_LEN);
}

bool otar_policy_unpack(const uint8_t *rec, int len, otar_policy_t *p)
{
	otar_policy_default(p);
	if (len != (int)OTAR_POLICY_REC || rec[0] != OTAR_POLICY_FORMAT)
		return false;
	p->flags = (uint8_t)(rec[1] & OTAR_POL_FLAGS);
	p->co = rec[2] < OTAR_POL_CO_N ? rec[2] : 0u;
	p->xp = rec[3];
	p->pin_set = (rec[4] & OTAR_PIN_SET) != 0;
	p->wrong = (uint8_t)(rec[4] >> OTAR_PIN_WRONG_SHIFT);
	memcpy(p->salt, &rec[5], OTAR_PIN_SALT_LEN);
	memcpy(p->hash, &rec[5 + OTAR_PIN_SALT_LEN], OTAR_PIN_HASH_LEN);
	return true;
}

bool otar_policy_get(otar_policy_t *p)
{
	uint8_t rec[OTAR_POLICY_REC + 1];
	codeplug_kv_cursor_t c;
	uint16_t k;
	codeplug_kv_begin(&c, CODEPLUG_KEY_OTAR_POLICY, CODEPLUG_KEY_OTAR_POLICY);
	int n = codeplug_kv_next(&c, &k, rec, sizeof rec);
	return otar_policy_unpack(rec, n, p);	// none, or a record this build can't read: the default
}

bool otar_policy_put(const otar_policy_t *p)
{
	uint8_t rec[OTAR_POLICY_REC];
	otar_policy_pack(p, rec);
	return codeplug_kv_set(CODEPLUG_KEY_OTAR_POLICY, rec, sizeof rec);
}

// noinline: the SHA-256 state stays out of its callers' frames on the UI task
__attribute__((noinline)) void otar_pin_hash(const uint8_t salt[OTAR_PIN_SALT_LEN], const char *pin,
					     uint8_t out[OTAR_PIN_HASH_LEN])
{
	static const char label[5] = { 'R', 'F', 'N', 'P', '1' };
	sha256_t h;
	uint8_t d[SHA256_LEN];
	sha256_init(&h);
	sha256_update(&h, label, sizeof label);
	sha256_update(&h, salt, OTAR_PIN_SALT_LEN);
	sha256_update(&h, pin, OTAR_PIN_LEN);
	sha256_final(&h, d);
	memcpy(out, d, OTAR_PIN_HASH_LEN);
	crypto_wipe(&h, sizeof h);	// the PIN was in its block
	crypto_wipe(d, sizeof d);
}

bool otar_pin_check(const otar_policy_t *p, const char *pin, uint8_t len)
{
	if (!p->pin_set || !otar_pin_valid(pin, len))
		return false;
	uint8_t h[OTAR_PIN_HASH_LEN];
	otar_pin_hash(p->salt, pin, h);
	bool ok = crypto_equal(h, p->hash, OTAR_PIN_HASH_LEN);
	crypto_wipe(h, sizeof h);
	return ok;
}

bool otar_name_ok(const char *name)
{
	size_t n = strlen(name);
	if (n > OTAR_NAME_LEN || (n != 0 && (name[0] == ' ' || name[n - 1] == ' ')))
		return false;
	for (size_t i = 0; i < n; i++)
		if (!otar_name_char((uint8_t)name[i]))
			return false;
	return true;
}

// The name record of this DMR ID (its key, else 0, and its name into out when out isn't NULL); *free_key the first
// key without a record (0: none)
static uint16_t name_key_of(uint32_t id, uint16_t *free_key, char *out, int *len)
{
	uint8_t rec[OTAR_NAME_REC_MAX];
	bool used[OTAR_ROSTER_MAX];
	codeplug_kv_cursor_t c;
	uint16_t k, hit = 0;
	int n;
	memset(used, 0, sizeof used);
	codeplug_kv_begin(&c, NAME_LO, NAME_HI);
	while ((n = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		used[k - NAME_LO] = true;
		if (hit != 0 || n < 3 || n > (int)OTAR_NAME_REC_MAX)
			continue;
		uint32_t rid = ((uint32_t)rec[0] << 16) | ((uint32_t)rec[1] << 8) | rec[2];
		if (rid != id)
			continue;
		hit = k;
		if (out != NULL) {
			memcpy(out, &rec[3], (size_t)(n - 3));
			out[n - 3] = 0;
			if (!otar_name_ok(out))	// a damaged or foreign record: no name, the DMR ID shown
				out[0] = 0;
			*len = (int)strlen(out);
		}
	}
	if (free_key != NULL) {
		*free_key = 0;
		for (uint16_t i = 0; i < OTAR_ROSTER_MAX && *free_key == 0; i++)
			if (!used[i])
				*free_key = (uint16_t)(NAME_LO + i);
	}
	return hit;
}

// A record in the names' keys that isn't a name record (otar.md 45, 56.1): removed. Builds of 2026-12-04/05 kept the
// net zones' owed list, the net log, tracking, the area and the duress PIN at 0x7E00-0x7E04, over names slots 0-4: a
// name there was overwritten, and the slot stayed taken. How many were removed; housekeeping task
unsigned otar_names_clean(void)
{
	uint8_t rec[OTAR_NAME_REC_MAX];
	uint16_t bad[8];
	unsigned nbad = 0, removed = 0;
	codeplug_kv_cursor_t c;
	uint16_t k;
	int n;
	codeplug_kv_begin(&c, NAME_LO, NAME_HI);
	while ((n = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		if (k == NAME_LO && n > 64)
			continue;	// the net zones' owed list (otar.md 47.4): nz_migrate_job moves it, not lost here
		bool ok = n >= 3 && n <= (int)OTAR_NAME_REC_MAX;
		uint32_t rid = ok ? ((uint32_t)rec[0] << 16) | ((uint32_t)rec[1] << 8) | rec[2] : 0u;
		ok = ok && rid != 0 && rid <= CODEPLUG_DMR_ID_MAX;
		for (int i = 3; ok && i < n; i++)
			ok = otar_name_char(rec[i]);
		if (!ok && nbad < sizeof bad / sizeof bad[0])
			bad[nbad++] = k;
	}
	// ... and the builds of 2026-12-05 that moved them to 0x7E40-0x7E44, now the key names' (key-check.md 6): a record
	// there that isn't a key name (system, algorithm, key ID, then 1 to 10 name characters)
	codeplug_kv_begin(&c, 0x7E40u, 0x7E44u);
	uint8_t kr[16];
	while ((n = codeplug_kv_next(&c, &k, kr, sizeof kr)) >= 0) {
		bool ok = n >= 5 && n <= 14 && kr[4] != ' ' && kr[n - 1] != ' ';
		for (int i = 4; ok && i < n; i++)
			ok = otar_name_char(kr[i]);
		if (!ok && nbad < sizeof bad / sizeof bad[0])
			bad[nbad++] = k;
	}
	for (unsigned i = 0; i < nbad; i++)
		removed += codeplug_kv_remove(bad[i]) ? 1u : 0u;
	return removed;
}

int otar_name_get(uint32_t id, char out[OTAR_NAME_LEN + 1])
{
	int len = -1;
	out[0] = 0;
	if (name_key_of(id, NULL, out, &len) == 0)
		return -1;
	return len;
}

bool otar_name_put(uint32_t id, const char *name)
{
	if (id == 0 || id > CODEPLUG_DMR_ID_MAX || !otar_name_ok(name))
		return false;
	uint16_t free_key, k = name_key_of(id, &free_key, NULL, NULL);
	if (k == 0)
		k = free_key;
	if (k == 0)
		return false;
	uint8_t rec[OTAR_NAME_REC_MAX];
	size_t n = strlen(name);
	rec[0] = (uint8_t)(id >> 16);
	rec[1] = (uint8_t)(id >> 8);
	rec[2] = (uint8_t)id;
	memcpy(&rec[3], name, n);
	return codeplug_kv_set(k, rec, (uint16_t)(3u + n));
}

#if CONFIG_DMR
// Name record key k: its DMR ID and name (0 when it isn't one with a name)
static uint32_t name_at(uint16_t k, char out[OTAR_NAME_LEN + 1])
{
	uint8_t rec[OTAR_NAME_REC_MAX];
	int n = codeplug_kv_get(k, rec, sizeof rec);
	if (n < 4 || n > (int)OTAR_NAME_REC_MAX)
		return 0;
	uint32_t id = ((uint32_t)rec[0] << 16) | ((uint32_t)rec[1] << 8) | rec[2];
	memcpy(out, &rec[3], (size_t)(n - 3));
	out[n - 3] = 0;
	return id != 0 && id <= CODEPLUG_DMR_ID_MAX && otar_name_ok(out) ? id : 0u;
}

static bool free_one(uint16_t index, const contact_t *c, void *ctx)
{
	if (c != NULL)
		return true;
	*(uint16_t *)ctx = index;
	return false;
}

unsigned otar_names_contacts(uint32_t own)
{
	unsigned wrote = 0;
	char name[OTAR_NAME_LEN + 1];
	// Key by key, not a cursor: a contact write between two records reads nothing stale
	for (uint16_t k = NAME_LO; k <= NAME_HI; k++) {
		uint32_t id = name_at(k, name);
		if (id == 0 || id == own)
			continue;
		contact_t c;
		uint16_t slot = codeplug_contact_find_index(id, false, &c);
		if (slot != 0 && strcmp(c.name, name) == 0)
			continue;	// already right: nothing written
		if (slot == 0) {
			if (!codeplug_contacts_each(free_one, &slot) || slot == 0)
				break;	// the contact list full (or unread): the rest stay their DMR IDs
			memset(&c, 0, sizeof c);
			c.id = id;
			c.type = CONTACT_PRIVATE;
		}
		memset(c.name, 0, sizeof c.name);
		memcpy(c.name, name, strlen(name));
		if (codeplug_set_contact(slot, &c))
			wrote++;
	}
	return wrote;
}

bool otar_name_contact_drop(uint32_t id)
{
	char name[OTAR_NAME_LEN + 1];
	contact_t c;
	if (otar_name_get(id, name) <= 0)
		return true;	// no name held: no contact of the net's
	uint16_t slot = codeplug_contact_find_index(id, false, &c);
	if (slot == 0 || strcmp(c.name, name) != 0)
		return true;
	return codeplug_delete_contact(slot);
}

void otar_names_contacts_drop(void)
{
	char name[OTAR_NAME_LEN + 1];
	for (uint16_t k = NAME_LO; k <= NAME_HI; k++) {
		uint32_t id = name_at(k, name);
		if (id != 0)
			(void)otar_name_contact_drop(id);
	}
}
#endif

bool otar_roster_join(const otar_member_t *nc)
{
	// The clear first, and nothing stored unless it was whole. The net itself goes into the settings only after this
	// returns true, so a power cut on the way leaves the radio in no new net with an emptied (or part emptied) roster,
	// which gives nobody a say; never the new net with a net control of the old one still listed
	return otar_roster_clear() && otar_roster_put(nc);
}

int otar_join_build(uint16_t net_id, uint8_t rank, uint8_t *out, int cap)
{
	if (cap < (int)OTAR_JOIN_LEN || net_id == 0 || rank == 0 || rank > OTAR_RANK_MAX)
		return 0;
	out[0] = KF_CLASS_NET;
	out[1] = (uint8_t)(net_id >> 8);
	out[2] = (uint8_t)net_id;
	out[3] = rank;
	out[4] = 0;
	return (int)OTAR_JOIN_LEN;
}

bool otar_join_parse(const uint8_t *p, int len, uint16_t *net_id, uint8_t *rank)
{
	if (p == NULL || len != (int)OTAR_JOIN_LEN || p[0] != KF_CLASS_NET || p[4] != 0)
		return false;
	*net_id = (uint16_t)((p[1] << 8) | p[2]);
	*rank = p[3];
	return *net_id != 0 && *rank >= 1 && *rank <= OTAR_RANK_MAX;
}
#endif
