// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Readers of the mode-scoped record families and the systems (codeplug_records.h, docs/spec/channel-modes.md 5, 7)
#include <string.h>
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/codeplug_kv.h"

#if CODEPLUG_MODE_RECORDS

#define TARGETS_MAX	0x0800u
#define TLISTS_MAX	0x0100u
#define TRAFFIC_MAX	0x0400u

static uint16_t rec_rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

codeplug_ref_t codeplug_ref_at(const uint8_t *p)
{
	codeplug_ref_t r = { rec_rd16(p), rec_rd16(p + 2) };
	return r;
}

int codeplug_mode_settings(uint8_t kind, uint8_t *buf, uint16_t cap)
{
	if (kind == CODEPLUG_KIND_NONE || kind == 0xFFu) {
		return -1;
	}
	return codeplug_kv_get((uint16_t)(CODEPLUG_KEY_MODE_SET + kind), buf, cap);
}

// The record at base + ref.index - 1, read whole into buf (cap + CODEPLUG_REC_HDR octets): its header into *h and
// the rest moved to buf's start (at most cap octets). The rest's stored length, -1 when ref doesn't resolve to a record
// of kind
static int record(uint16_t base, uint16_t count, codeplug_ref_t ref, uint8_t kind, codeplug_rec_head_t *h,
		  uint8_t *buf, uint16_t cap)
{
	if (ref.index == 0u || ref.index > count) {
		return -1;
	}
	int len = codeplug_kv_get((uint16_t)(base + ref.index - 1u), buf, (uint16_t)(cap + CODEPLUG_REC_HDR));
	if (len < (int)CODEPLUG_REC_HDR || buf[0] != kind || codeplug_name_check((const char *)&buf[2]) != ref.check) {
		return -1;
	}
	h->kind = buf[0];
	h->flags = buf[1];
	unsigned n = 0;
	while (n < CODEPLUG_NAME_LEN && buf[2 + n] != 0u && buf[2 + n] != 0xFFu) {
		h->name[n] = (char)buf[2 + n];
		n++;
	}
	h->name[n] = '\0';
	int rest = len - (int)CODEPLUG_REC_HDR;
	memmove(buf, buf + CODEPLUG_REC_HDR, (size_t)(rest < (int)cap ? rest : (int)cap));
	return rest;
}

int codeplug_target(codeplug_ref_t ref, uint8_t kind, codeplug_rec_head_t *h, uint8_t *addr, uint16_t cap)
{
	return record(CODEPLUG_KEY_TARGET, TARGETS_MAX, ref, kind, h, addr, cap);
}

int codeplug_target_list(codeplug_ref_t ref, uint8_t kind, codeplug_rec_head_t *h, codeplug_ref_t *refs, uint16_t max)
{
	// The value whole on the stack: a list longer than this reader holds is cut to max (its count still says how many)
	uint8_t buf[CODEPLUG_REC_HDR + 64u * CODEPLUG_REF_LEN];
	uint16_t cap = (uint16_t)(sizeof buf - CODEPLUG_REC_HDR);
	int len = record(CODEPLUG_KEY_TLIST, TLISTS_MAX, ref, kind, h, buf, cap);
	if (len < 0) {
		return -1;
	}
	int count = len / (int)CODEPLUG_REF_LEN;
	for (int i = 0; i < count && i < (int)max && (i + 1) * (int)CODEPLUG_REF_LEN <= (int)cap; i++) {
		refs[i] = codeplug_ref_at(&buf[i * CODEPLUG_REF_LEN]);
	}
	return count;
}

int codeplug_system(uint8_t n, codeplug_system_t *s, uint8_t *block, uint16_t cap)
{
	if (n == CODEPLUG_SYSTEM_NONE) {
		return -1;
	}
	int len = codeplug_kv_get((uint16_t)(CODEPLUG_KEY_SYSTEM + n), block, (uint16_t)(cap + CODEPLUG_SYS_HDR));
	if (len < (int)CODEPLUG_SYS_HDR || block[0] == 0u || block[0] == 0xFFu) {
		return -1;
	}
	s->type = block[0];
	s->flags = block[1];
	s->sharing = block[2];
	s->id_len = block[3];
	s->own_id = (uint32_t)rec_rd16(&block[4]) | ((uint32_t)rec_rd16(&block[6]) << 16);
	s->fb_chan = rec_rd16(&block[8]);
	s->fb_check = rec_rd16(&block[10]);
	unsigned i = 0;
	while (i < CODEPLUG_NAME_LEN && block[12 + i] != 0u && block[12 + i] != 0xFFu) {
		s->name[i] = (char)block[12 + i];
		i++;
	}
	s->name[i] = '\0';
	int rest = len - (int)CODEPLUG_SYS_HDR;
	memmove(block, block + CODEPLUG_SYS_HDR, (size_t)(rest < (int)cap ? rest : (int)cap));
	return rest;
}

int codeplug_sys_entry_next(int *at, uint8_t system, uint8_t cls, codeplug_sys_entry_t *e, uint8_t *body,
			    uint16_t cap)
{
	uint8_t v[CODEPLUG_SYS_ENTRY_HDR + 64u];
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len, best = -1;
	if (*at >= 0xFF) {
		return -1;
	}
	// The area holds entries in no order: the lowest matching number after *at. Entries are few and read when a
	// system starts
	codeplug_kv_begin(&c, (uint16_t)(CODEPLUG_KEY_SYS_CHAN + *at + 1), (uint16_t)(CODEPLUG_KEY_SYS_CHAN + 0xFFu));
	while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
		int n = k - CODEPLUG_KEY_SYS_CHAN;
		if (len < (int)CODEPLUG_SYS_ENTRY_HDR || v[0] != system || v[1] != cls || (best >= 0 && n > best)) {
			continue;
		}
		best = n;
		e->system = v[0];
		e->cls = v[1];
		e->group = v[2];
		e->flags = v[3];
		e->len = (uint16_t)(len - (int)CODEPLUG_SYS_ENTRY_HDR);
		int fit = len > (int)sizeof v ? (int)sizeof v - (int)CODEPLUG_SYS_ENTRY_HDR : (int)e->len;
		memcpy(body, &v[CODEPLUG_SYS_ENTRY_HDR], (size_t)(fit < (int)cap ? fit : (int)cap));
	}
	if (best >= 0) {
		*at = best;
	}
	return best;
}

int codeplug_system_secret(uint8_t n, uint8_t *buf, uint16_t cap)
{
	return n == CODEPLUG_SYSTEM_NONE ? -1 : codeplug_kv_get((uint16_t)(CODEPLUG_KEY_SYS_KEY + n), buf, cap);
}

// Key octets read onto the stack: overwritten through a volatile pointer, a wipe the compiler can't drop
static void wipe(void *p, unsigned n)
{
	volatile uint8_t *v = (volatile uint8_t *)p;
	while (n--) {
		*v++ = 0;
	}
}

int codeplug_traffic_key(uint8_t system, uint8_t alg, uint16_t key_id, uint8_t *key, uint16_t cap)
{
	// A walk over the family: keys are few, and only a call that needs one looks
	uint8_t v[CODEPLUG_TRAFFIC_HDR + 64u];
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len, found = -1;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
		if (len >= (int)CODEPLUG_TRAFFIC_HDR && v[0] == system && v[1] == alg && rec_rd16(&v[2]) == key_id) {
			int n = len - (int)CODEPLUG_TRAFFIC_HDR;
			int fit = n < (int)(sizeof v - CODEPLUG_TRAFFIC_HDR) ? n : (int)(sizeof v - CODEPLUG_TRAFFIC_HDR);
			memcpy(key, &v[CODEPLUG_TRAFFIC_HDR], (size_t)(fit < (int)cap ? fit : (int)cap));
			found = n;
			break;
		}
	}
	wipe(v, sizeof v);
	return found;
}

int codeplug_traffic_keys(uint8_t system, uint8_t alg, codeplug_traffic_fn fn, void *ctx)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR + 64u];
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len, seen = 0;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
		if (len < (int)CODEPLUG_TRAFFIC_HDR || v[0] != system || v[1] != alg) {
			continue;
		}
		seen++;
		if (!fn(rec_rd16(&v[2]), &v[CODEPLUG_TRAFFIC_HDR], len - (int)CODEPLUG_TRAFFIC_HDR, ctx)) {
			break;
		}
	}
	wipe(v, sizeof v);
	return seen;
}

// Keys owed an erase: asked of their owner at each store (codeplug_traffic_owed) and removed in its sector rewrite
static codeplug_traffic_owed_fn owed_fn;
static volatile uint8_t owed_done;
static uint8_t last_sys = 0xFFu;	// the key codeplug_traffic_key_set stored last (codeplug_traffic_sweep keeps it)
static uint16_t last_id = 0xFFFFu;

void codeplug_traffic_owed(codeplug_traffic_owed_fn fn)
{
	owed_fn = fn;
}

bool codeplug_traffic_owed_done(void)
{
	bool done = owed_done != 0;
	owed_done = 0;
	return done;
}

bool codeplug_traffic_key_set(uint8_t system, uint8_t alg, uint16_t key_id, const uint8_t *key, uint8_t len)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR + 64u];
	codeplug_kv_cursor_t c;
	uint16_t k, hit = 0, top = 0;
	int n;
	codeplug_kv_op_t ops[CODEPLUG_TRAFFIC_OWED + CODEPLUG_TRAFFIC_SWEEP + 1u];
	uint8_t nops = 0, owed[CODEPLUG_TRAFFIC_OWED], keep[CODEPLUG_TRAFFIC_KEEP], nkeep = 0xFFu;
	if (len == 0 || len > 64u)
		return false;
	uint8_t drop = owed_fn != NULL ? owed_fn(system, alg, owed, keep, &nkeep) : 0;
	drop = drop > CODEPLUG_TRAFFIC_OWED ? CODEPLUG_TRAFFIC_OWED : drop;
	// The record of this key if there is one, and the highest record in use. The area keeps its entries in the order
	// they were written, not sorted (codeplug-settings.md 5), so a jump in the keys walked is no gap: a new key goes
	// above the highest, and only when that is the last one a gap is looked for record by record
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while ((n = codeplug_kv_next(&c, &k, v, CODEPLUG_TRAFFIC_HDR)) >= 0) {
		top = k > top ? k : top;
		if (n < (int)CODEPLUG_TRAFFIC_HDR || v[0] != system || v[1] != alg)
			continue;
		uint16_t id = rec_rd16(&v[2]);
		if (id == key_id) {
			hit = hit == 0 ? k : hit;
			continue;	// written over
		}
		// A key owed an erase goes in this rewrite; so does one OTAR stored that its keysets don't name, but the one
		// stored last (its keyset may not name it yet: a request held over an over), otar.md 39
		// Only a key OTAR stored: one loaded by hand (keyset 1's, the channel's own key a join started on) is the
		// user's, kept when its overlap ends
		bool gone = false;
		for (uint8_t i = 0; i < drop; i++)
			gone |= id == owed[i] && (v[4] & CODEPLUG_TRAFFIC_F_OTAR);
		bool sweep = nkeep != 0xFFu && (v[4] & CODEPLUG_TRAFFIC_F_OTAR) && !(system == last_sys && id == last_id);
		for (uint8_t i = 0; sweep && i < nkeep && i < CODEPLUG_TRAFFIC_KEEP; i++)
			sweep = keep[i] != id;
		if ((gone && nops < CODEPLUG_TRAFFIC_OWED) || (sweep && nops < CODEPLUG_TRAFFIC_OWED + CODEPLUG_TRAFFIC_SWEEP)) {
			ops[nops].key = k;
			ops[nops].len = CODEPLUG_KV_REMOVE;
			ops[nops].value = NULL;
			nops++;
		}
	}
	uint16_t at = hit;
	if (at == 0 && top == 0)
		at = CODEPLUG_KEY_TRAFFIC;
	else if (at == 0 && top + 1u < CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX)
		at = (uint16_t)(top + 1u);
	for (uint16_t cand = CODEPLUG_KEY_TRAFFIC; at == 0 && cand < CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX; cand++) {
		bool used = false;
		codeplug_kv_begin(&c, cand, cand);
		used = codeplug_kv_next(&c, &k, NULL, 0) >= 0;
		if (!used)
			at = cand;
	}
	if (at == 0)
		return false;
	v[0] = system;
	v[1] = alg;
	v[2] = (uint8_t)key_id;
	v[3] = (uint8_t)(key_id >> 8);
	v[4] = CODEPLUG_TRAFFIC_F_OTAR;	// flags: OTAR's (its only caller), erased by it once no keyset names it
	memcpy(&v[CODEPLUG_TRAFFIC_HDR], key, len);
	ops[nops].key = at;
	ops[nops].len = (uint16_t)(CODEPLUG_TRAFFIC_HDR + len);
	ops[nops].value = v;
	bool ok = codeplug_kv_write(ops, (uint8_t)(nops + 1u));
	memset(v, 0, sizeof v);
	if (ok) {
		last_sys = system;
		last_id = key_id;
	}
	if (ok && drop != 0)
		owed_done = 1;	// erased (or not there): their owner clears its mark
	return ok;
}

int codeplug_traffic_sweep(uint8_t system, uint8_t alg, const uint8_t *keep, uint8_t nkeep)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR];
	codeplug_kv_cursor_t c;
	codeplug_kv_op_t ops[CODEPLUG_TRAFFIC_SWEEP];
	uint8_t n = 0;
	uint16_t k;
	int len;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while (n < CODEPLUG_TRAFFIC_SWEEP && (len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0) {
		if (len < (int)CODEPLUG_TRAFFIC_HDR || v[0] != system || v[1] != alg || !(v[4] & CODEPLUG_TRAFFIC_F_OTAR))
			continue;
		uint16_t id = rec_rd16(&v[2]);
		bool kept = keep != NULL && system == last_sys && id == last_id;
		for (uint8_t i = 0; keep != NULL && i < nkeep; i++)
			kept |= keep[i] == id;
		if (kept)
			continue;
		ops[n].key = k;
		ops[n].len = CODEPLUG_KV_REMOVE;
		ops[n].value = NULL;
		n++;
	}
	return n == 0 ? 0 : codeplug_kv_write(ops, n) ? (int)n : -1;
}

bool codeplug_traffic_key_otar(uint8_t system, uint8_t alg, uint16_t key_id)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR];
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while ((len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0)
		if (len >= (int)CODEPLUG_TRAFFIC_HDR && v[0] == system && v[1] == alg && rec_rd16(&v[2]) == key_id)
			return (v[4] & CODEPLUG_TRAFFIC_F_OTAR) != 0;
	return false;
}

bool codeplug_traffic_key_remove(uint8_t system, uint8_t alg, uint16_t key_id)
{
	uint8_t v[CODEPLUG_TRAFFIC_HDR];	// the header is enough: longer values are cut, not read
	codeplug_kv_cursor_t c;
	uint16_t k, found = 0;
	int len;
	codeplug_kv_begin(&c, CODEPLUG_KEY_TRAFFIC, (uint16_t)(CODEPLUG_KEY_TRAFFIC + TRAFFIC_MAX - 1u));
	while (found == 0 && (len = codeplug_kv_next(&c, &k, v, sizeof v)) >= 0)
		if (len >= (int)CODEPLUG_TRAFFIC_HDR && v[0] == system && v[1] == alg && rec_rd16(&v[2]) == key_id)
			found = k;
	return found != 0 && codeplug_kv_remove(found);
}
#endif
