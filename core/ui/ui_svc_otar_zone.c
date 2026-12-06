// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Zones over the air (docs/spec/otar.md 47): the OTAR engine's half. Part of ui_svc_otar.c, which #includes this file
// at its end, so it shares the engine's state and helpers; compiled on its own (the build compiles every .c here) it
// is empty.
//   the net control  a zone to one member or to every member, sealed under each pair's keys, one at a time with its
//                    ACK awaited and NZ_TRIES tries (nz_step); the members not reached are owed it, in the codeplug
//                    (NZ_KEY), and get it once their HELLO is answered (nz_hello)
//   a member         a ZONE received (nz_rx): the authority's imported at once (zone_import_net, a storage job) and
//                    answered; a backup net control's, and any radio's under the group key, offered to the user as a
//                    zone share (zone_share_sealed_offer)
//   any radio        a zone to one radio or the talkgroup under the group key (ui_svc_net_zone_send): an offer there
#ifdef UI_SVC_OTAR_PART

#if CONFIG_ZONE_SHARE
#include "dmr/zone_share_api.h"
#include "codeplug/zone_import.h"
#include "otar/otar_zone.h"

#define NZ_TRIES	3u
#define NZ_ACK_MS	30000u	// a ZONE's ACK, from its last segment sent: four confirmed segments take about 6 s
#define NZ_CATCH_MS	15000u	// a member owed a zone gets it this long after its HELLO is answered (that answer first)
#define NZ_SEEN		4u	// group ZONEs taken lately (sender, number): the same one again is dropped
// The owed list (otar.md 47.4), a fork codeplug record: [0] entries, [1] the next name slot to reuse, [2..] NZ_ZONES
// names of CODEPLUG_NAME_LEN octets (empty: free), then the entries: a member's DMR ID (3) and a bit per name slot
// The fork codeplug keys: 0x7E00-0x7E3F member names (otar.md 45), 0x7E40-0x7E5F key names, 0x7E60-0x7E64 the secure
// net's records (otar.md 56.1); this one past them. It was 0x7E00, member name slot 0: moved by nz_migrate
#define NZ_KEY		0x7E65u
#define NZ_KEY_OLD	0x7E00u
#define NZ_KEY_OLD2	0x7E60u	// feat/otar-secure-net's builds of 2026-12-05 kept it here
#define NZ_ZONES	4u
#define NZ_NAMES	2u
#define NZ_ENT		(NZ_NAMES + NZ_ZONES * CODEPLUG_NAME_LEN)
#define NZ_REC_MAX	(NZ_ENT + OTAR_ROSTER_MAX * 4u)

static struct {
	// The net control's run
	bool on, waiting, sending, catchup;
	uint16_t zone;
	char name[CODEPLUG_NAME_LEN + 1];
	uint32_t only;		// one member, else 0: every member, the roster walked from at
	uint16_t at;
	uint32_t cur;		// the member sent to now (0: the next one to pick)
	uint8_t tries, slot;	// ... and the owed list's name slot of this zone
	uint8_t total, got, owed, refused;
	uint32_t sent_num, ack_by;
	uint8_t *owe;		// the owed list, on the heap while a run goes
	bool owe_dirty;
	uint32_t catch_id, catch_at;	// a member whose HELLO was answered: its owed zones next
	// A member: the authority's ZONE being imported (a storage job), and what it answers
	volatile bool job, job_done;
	volatile uint8_t job_st;
	volatile bool owe_saving;	// the owed list's save posted, not yet written: read again only after it
	bool job_quiet;		// the import outlived the net: no answer, no banner
	bool migrated;		// the owed list looked for at NZ_KEY_OLD since the radio was last out of a net (nz_reap)
	uint32_t from, num;
	uint32_t last_from, last_hash;	// the last zone imported: the same again is answered without a write
	uint8_t rec_sys, own_sys;
	uint16_t rec_len;
	uint32_t key;
	struct {
		uint32_t src, num;
	} seen[NZ_SEEN];
	uint8_t seen_i;
} nz;
static zone_import_result_t nz_res;

static uint32_t nz_fnv(const uint8_t *p, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < n; i++)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

// The import list's key of the net's zone of this name (otar.md 47.5): never 0
static uint32_t nz_key(uint16_t net_id, const uint8_t *rec_name, int len)
{
	uint32_t k = nz_fnv(rec_name, len) ^ ((uint32_t)net_id << 8) ^ 0xFF000000u;
	return k != 0 ? k : 1u;
}

// --- The owed list ---

static uint8_t *owe_load(void)
{
	uint8_t *b = pvPortMalloc(NZ_REC_MAX);
	if (b == NULL)
		return NULL;
	int n = codeplug_kv_get(NZ_KEY, b, NZ_REC_MAX);
	if (n < (int)NZ_ENT || b[0] > OTAR_ROSTER_MAX || n < (int)(NZ_ENT + 4u * b[0]))
		memset(b, 0, NZ_ENT);
	return b;
}

static void owe_job(void *ctx)
{
	uint8_t *b = ctx;
	if (b[0] == 0 && b[NZ_NAMES] == 0)
		(void)codeplug_kv_set(NZ_KEY, b, NZ_ENT);
	else
		(void)codeplug_kv_set(NZ_KEY, b, (uint16_t)(NZ_ENT + 4u * b[0]));
	vPortFree(b);
	nz.owe_saving = false;
}

// Saved and freed when changed; freed otherwise. A storage job busy: kept, saved later (nz_step)
static void owe_put(void)
{
	if (nz.owe == NULL)
		return;
	if (!nz.owe_dirty) {
		vPortFree(nz.owe);
		nz.owe = NULL;
	} else if (!storage_job_busy()) {
		nz.owe_saving = true;
		if (!storage_job_post(owe_job, nz.owe)) {
			nz.owe_saving = false;
			return;
		}
		nz.owe = NULL;
		nz.owe_dirty = false;
	}
}

// The name slot of name (adding it when add, over the slot next in turn): NZ_ZONES none
static uint8_t owe_slot(uint8_t *b, const char *name, bool add)
{
	for (uint8_t s = 0; s < NZ_ZONES; s++)
		if (b[NZ_NAMES + s * CODEPLUG_NAME_LEN] != 0 &&
		    strncmp((const char *)&b[NZ_NAMES + s * CODEPLUG_NAME_LEN], name, CODEPLUG_NAME_LEN) == 0)
			return s;
	if (!add)
		return NZ_ZONES;
	uint8_t s = (uint8_t)(b[1] % NZ_ZONES);
	b[1] = (uint8_t)((s + 1u) % NZ_ZONES);
	memset(&b[NZ_NAMES + s * CODEPLUG_NAME_LEN], 0, CODEPLUG_NAME_LEN);
	strncpy((char *)&b[NZ_NAMES + s * CODEPLUG_NAME_LEN], name, CODEPLUG_NAME_LEN);
	for (uint8_t e = 0; e < b[0]; e++)
		b[NZ_ENT + 4u * e + 3u] &= (uint8_t)~(1u << s);	// the slot's earlier zone owed to nobody now
	return s;
}

// Member id's bits (0: none, or no entry)
static uint8_t owe_get(const uint8_t *b, uint32_t id)
{
	for (uint8_t e = 0; e < b[0]; e++) {
		const uint8_t *p = &b[NZ_ENT + 4u * e];
		if ((((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]) == id)
			return p[3];
	}
	return 0;
}

static void owe_set(uint8_t *b, uint32_t id, uint8_t slot, bool on)
{
	uint8_t e = 0;
	for (; e < b[0]; e++) {
		uint8_t *p = &b[NZ_ENT + 4u * e];
		if ((((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]) == id)
			break;
	}
	if (e == b[0]) {
		if (!on || b[0] >= OTAR_ROSTER_MAX)
			return;
		uint8_t *p = &b[NZ_ENT + 4u * e];
		p[0] = (uint8_t)(id >> 16);
		p[1] = (uint8_t)(id >> 8);
		p[2] = (uint8_t)id;
		p[3] = 0;
		b[0]++;
	}
	uint8_t *p = &b[NZ_ENT + 4u * e];
	uint8_t was = p[3];
	p[3] = on ? (uint8_t)(was | (1u << slot)) : (uint8_t)(was & ~(1u << slot));
	nz.owe_dirty = nz.owe_dirty || p[3] != was;	// (before the last entry moves in: its bits may be the same)
	if (p[3] == 0) {
		// Its entry goes: the last one takes its place
		memmove(p, &b[NZ_ENT + 4u * (b[0] - 1u)], 4);
		b[0]--;
	}
}

// --- The net control ---

// Zone of this name in the codeplug, UI_ZONE_NONE none
static uint16_t nz_find(const char *name)
{
	char zn[CODEPLUG_NAME_LEN + 1];
	uint16_t count = codeplug_zone_count();
	for (uint16_t i = 0; i < count; i++)
		if (codeplug_zone_name(i, zn) && strncmp(zn, name, CODEPLUG_NAME_LEN) == 0)
			return i;
	return UI_ZONE_NONE;
}

// The next member of the run: one member once, or each on the roster but this radio and the revoked
typedef struct {
	uint16_t at, i;
	uint32_t own, id;
} nz_walk_t;

static bool nz_walk(const otar_member_t *m, void *ctx)
{
	nz_walk_t *w = ctx;
	if (w->i++ < w->at)
		return true;
	w->at++;
	if (m->id == w->own || (m->flags & OTAR_M_REVOKED))
		return true;
	w->id = m->id;
	return false;
}

// The members a run to every member goes to: the roster but this radio and the revoked
static bool nz_counter(const otar_member_t *m, void *ctx)
{
	nz_walk_t *w = ctx;
	if (m->id != w->own && !(m->flags & OTAR_M_REVOKED) && w->i < 255u)
		w->i++;
	return true;
}

static uint8_t nz_count(uint32_t own)
{
	nz_walk_t w = { .own = own };
	(void)otar_roster_each(nz_counter, &w);
	return (uint8_t)w.i;
}

static uint32_t nz_next(uint32_t own)
{
	if (nz.only != 0) {
		uint32_t id = nz.at == 0 ? nz.only : 0u;
		nz.at = 1;
		return id;
	}
	nz_walk_t w = { .at = nz.at, .own = own };
	(void)otar_roster_each(nz_walk, &w);
	nz.at = w.at;
	return w.id;
}

static void nz_end(void)
{
	nz.on = false;
	owe_put();
	if (nz.catchup) {
		// Reached: the next zone it is owed, if any, goes now (one that failed waits for its next HELLO)
		nz.catchup = false;
		if (nz.got != 0 && nz.catch_id == 0) {
			nz.catch_id = nz.only;
			nz.catch_at = hal_millis();
		}
		return;
	}
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_ZONE_SENT;
	ev.ok = nz.got == nz.total;
	memcpy(ev.name, nz.name, sizeof ev.name - 1u);
	ev.index = nz.got;
	ev.id = nz.total;
	ev.ms = nz.owed;
	(void)ui_notify(&ev);
}

// One try to nz.cur: the zone exported, sealed under the pair's keys and its segments queued
static void nz_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint8_t k[OTAR_KEY_LEN];
	uint8_t *b = NULL;
	int len = 0;
	nz.tries++;
	if (nc_kmac(v->dmr.own_id, nz.cur, n->net_id, false, now, k) && (b = pvPortMalloc(OTAR_ZONE_MAX)) != NULL) {
		otar_zone_t z;
		memset(&z, 0, sizeof z);
		uint8_t inc = 0;
		int rl = zone_export_net(nz.zone, v->otar.on ? v->otar.system : 0xFFFFu, &b[OTAR_ZONE_PRE],
					 (int)OTAR_ZONE_REC_MAX, &inc, &z.net_sys);
		z.net_id = n->net_id;
		z.rank = n->rank;
		z.flags = OTAR_ZONE_PAIR;
		z.rec_len = (uint16_t)rl;
		z.msgnum = next_msgnum(now);
		otar_addr_t a = { v->dmr.own_id, nz.cur };
		if (rl > 0 && z.msgnum != 0)
			len = otar_zone_seal(b, &a, k, &z);
		nz.sent_num = z.msgnum;
	}
	crypto_wipe(k, sizeof k);
	bool ok = len > 0 && otar_zone_send(nz.cur, false, b, len);
	if (b != NULL)
		vPortFree(b);
	nz.sending = ok;
	nz.waiting = !ok;	// not sent: a try gone, the next one at once
	nz.ack_by = now;
}

// This member is done with: reached (got), owed or refused
static void nz_member_done(uint8_t how)
{
	if (how == 0)
		nz.got++;
	else if (how == 1)
		nz.owed++;
	else
		nz.refused++;
	if (nz.owe != NULL && nz.slot < NZ_ZONES)
		owe_set(nz.owe, nz.cur, nz.slot, how == 1);
	nz.cur = 0;
	nz.waiting = false;
	nz.sending = false;
}

// A catch-up run: the first zone member id is owed, whose zone is still here (one renamed or deleted is owed no more)
static void nz_catch(const radio_view_t *v, uint32_t id)
{
	uint8_t *b = owe_load();
	if (b == NULL)
		return;
	uint8_t bits = owe_get(b, id);
	for (uint8_t s = 0; s < NZ_ZONES && bits != 0; s++) {
		if (!(bits & (1u << s)))
			continue;
		char name[CODEPLUG_NAME_LEN + 1];
		memcpy(name, &b[NZ_NAMES + s * CODEPLUG_NAME_LEN], CODEPLUG_NAME_LEN);
		name[CODEPLUG_NAME_LEN] = 0;
		uint16_t zone = name[0] != 0 ? nz_find(name) : UI_ZONE_NONE;
		nz.owe = b;
		if (zone == UI_ZONE_NONE) {
			owe_set(b, id, s, false);
			bits &= (uint8_t)~(1u << s);
			continue;
		}
		nz.got = nz.owed = nz.refused = 0;
		nz.on = true;
		nz.catchup = true;
		nz.zone = zone;
		strcpy(nz.name, name);
		nz.only = id;
		nz.at = 0;
		nz.cur = 0;
		nz.slot = s;
		nz.total = 1;
		(void)v;
		return;
	}
	nz.owe = b;
	owe_put();	// nothing to send: what changed saved
}

// The net control's run, from the engine's tick (one transmission and one awaited answer at a time)
static __attribute__((noinline)) bool nz_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air)
{
	if (nz.owe != NULL && !nz.on)
		owe_put();	// a save that found the storage busy
	if (!nz.on) {
		// (not while an earlier change to the owed list still waits for the storage: one copy at a time)
		if (nz.catch_id != 0 && nz.owe == NULL && !nz.owe_saving && (int32_t)(now - nz.catch_at) >= 0 && air && eng.out_len == 0 &&
		    !eng.sending) {
			uint32_t id = nz.catch_id;
			nz.catch_id = 0;
			nz_catch(v, id);
		}
		return false;
	}
	if (nz.sending) {
		otar_send_state_t st = otar_zone_send_state();
		if (st == OTAR_SEND_SENDING)
			return false;
		nz.sending = false;
		nz.waiting = true;
		nz.ack_by = st == OTAR_SEND_SENT ? now + NZ_ACK_MS : now;
		return true;
	}
	if (nz.waiting) {
		if ((int32_t)(now - nz.ack_by) < 0)
			return false;
		nz.waiting = false;
		if (nz.tries >= NZ_TRIES) {
			nz_member_done(1);
			return true;
		}
	}
	if (radio_silent() || !air || eng.out_len != 0 || eng.sending)
		return false;
	if (nz.cur == 0) {
		nz.tries = 0;
		nz.cur = nz_next(v->dmr.own_id);
		if (nz.cur == 0) {
			nz_end();
			return true;
		}
	}
	// By its name each try: a zone deleted or moved meanwhile is never sent in its place (members take it unasked)
	nz.zone = nz_find(nz.name);
	if (nz.zone == UI_ZONE_NONE) {
		nz.cur = 0;
		nz_end();
		return true;
	}
	nz_send(v, n, now);
	return true;
}

// The net control: a member's ACK, while a ZONE waits for it. True: it was the ZONE's (taken)
static __attribute__((noinline)) bool nz_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					     const otar_net_t *n, uint32_t now)
{
	if (!nz.on || !nz.waiting || src != nz.cur)
		return false;
	uint8_t k[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	otar_addr_t a = { src, v->dmr.own_id };
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->type == OTAR_ACK && m->ckr == 0 && m->echo == nz.sent_num;
	crypto_wipe(k, sizeof k);
	if (!ok)
		return false;
	kc_checked(src);
	switch (m->result) {
	case OTAR_ACK_STORED:
	case OTAR_ACK_ASKED:
		nz_member_done(0);
		break;
	case OTAR_ACK_MSGNUM:
		// Its numbers ran past this radio's (7.6): skipped past, sent again at once without a try spent
		if (msgnum_skip(m->keyset) && nz.tries > 0)
			nz.tries--;
		nz.waiting = true;
		nz.ack_by = now;
		break;
	case OTAR_ACK_STORE_FAILED:
		nz_member_done(1);	// no room there, a flash error: owed, tried again at its next HELLO
		break;
	default:
		nz_member_done(2);
		break;
	}
	return true;
}

// The net control answered member id's HELLO: what it is owed goes after that answer
static void nz_hello(uint32_t id, uint32_t now)
{
	if (nz.catch_id == 0 && !nz.on) {
		nz.catch_id = id;
		nz.catch_at = now + NZ_CATCH_MS;
	}
}

// --- A member ---

static void nz_job(void *ctx)
{
	(void)ctx;
	uint8_t *buf = zone_share_sealed_buffer();
	// The import list's copy, on the heap while the job runs: the settings aren't held while the codeplug is written
	settings_zs_import_t *imp = pvPortMalloc(sizeof(settings_zs_import_t) * SETTINGS_ZS_IMPORTS);
	if (imp == NULL) {
		nz.job_st = (uint8_t)ZI_FLASH;
		nz.job_done = true;
		return;
	}
	settings_t *s = settings_begin();
	memcpy(imp, s->zs_import, sizeof s->zs_import);
	settings_end(hal_millis());
	zone_import_status_t st = zone_import_net(&buf[OTAR_ZONE_PRE], nz.rec_len, nz.key, nz.rec_sys, nz.own_sys,
						  imp, &nz_res);
	if (st == ZI_OK) {
		s = settings_begin();
		memcpy(s->zs_import, imp, sizeof s->zs_import);
		settings_end(hal_millis());
	}
	vPortFree(imp);
	nz.job_st = (uint8_t)st;
	nz.job_done = true;
}

// The authority's ZONE answered: stored (keyset: channels written; check value: not in band, updated) or not (keyset:
// the import's status)
static void nz_answer(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool ok)
{
	if (!pair_fresh(nz.from) || eng.pair_id != nz.from) {
		eng.pair_ok = pair_keys(v->dmr.own_id, nz.from, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = nz.from;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok || eng.out_len != 0)
		return;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = ok ? OTAR_ACK_STORED : OTAR_ACK_STORE_FAILED;
	m->keyset = ok ? nz_res.channels : nz.job_st;
	m->kcv[0] = ok ? nz_res.out_of_band : 0u;
	m->kcv[1] = ok && nz_res.updated ? 1u : 0u;
	m->echo = nz.num;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, nz.from };
	out_set(nz.from, false, otar_ack_build(eng.out, &back, eng.kmac, m));
}

static void nz_said(bool ok, uint8_t st)
{
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_ZONE;
	ev.ok = ok;
	if (ok) {
		memcpy(ev.name, nz_res.name, sizeof ev.name - 1u);
		ev.index = nz_res.channels;
		ev.id = nz_res.updated ? 1u : 0u;
	} else {
		ev.id = st;
	}
	(void)ui_notify(&ev);
}

// A ZONE whose MAC checked under a key from one of the net's keysets (otar.md 47.3): false when none opens it
static bool nz_open_group(const radio_view_t *v, uint8_t *buf, int len, const otar_addr_t *a, otar_zone_t *z)
{
	uint8_t kids[3], nk = 0;
	if (!v->otar.on)
		return false;
	if (v->otar.has_kid)
		kids[nk++] = v->otar.kid;
	if (v->otar.has_next)
		kids[nk++] = v->otar.next_kid;
	if (v->otar.has_prev)
		kids[nk++] = v->otar.prev_kid;
	bool ok = false;
	for (uint8_t i = 0; i < nk && !ok; i++) {
		uint8_t tek[OTAR_KEY_LEN], k[OTAR_KEY_LEN];
		if (codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, kids[i], tek, sizeof tek) != (int)sizeof tek)
			continue;
		otar_group_mac_key(tek, OTAR_GK_ZS, k);
		crypto_wipe(tek, sizeof tek);
		ok = otar_zone_open(buf, len, a, k, z) && !(z->flags & OTAR_ZONE_PAIR);
		crypto_wipe(k, sizeof k);
	}
	return ok;
}

// A ZONE received (otar.md 47.3), from the engine's tick. True: something changed
static void nz_migrate_job(void *ctx);
static __attribute__((noinline)) bool nz_rx(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if (!nz.migrated && !storage_job_busy())
		nz.migrated = storage_job_post(nz_migrate_job, NULL);
	// The authority's import done: its answer and the banner, then the buffer is free
	if (nz.job) {
		if (!nz.job_done)
			return false;
		bool ok = nz.job_st == ZI_OK;
		if (eng.out_len != 0)
			return false;	// the answer waits for the message ahead of it
		nz.job = false;
		if (ok) {
			nz.last_from = nz.from;
			nz.last_hash = nz_fnv(&zone_share_sealed_buffer()[OTAR_ZONE_PRE], nz.rec_len);
		}
		otar_zone_done(false);
		if (nz.job_quiet) {
			nz.job_quiet = false;	// left and back in meanwhile: the old net's answer isn't sent
			return true;
		}
		nz_answer(v, n, now, ok);
		nz_said(ok, nz.job_st);
		return true;
	}
	int len;
	uint32_t src, dst;
	bool group;
	uint8_t *buf = otar_zone_take(&len, &src, &dst, &group);
	if (buf == NULL)
		return false;
	otar_zone_t z;
	otar_member_t snd;
	if (!otar_zone_peek(buf, len, &z) || z.net_id != n->net_id || src == v->dmr.own_id ||
	    (!group && dst != v->dmr.own_id) || !otar_roster_find(src, &snd) || (snd.flags & OTAR_M_REVOKED) ||
	    (n->flags & OTAR_NET_REMOVED)) {
		otar_zone_done(false);
		return false;
	}
	otar_addr_t a = { src, dst };
	bool pair = false;
	if (!group && snd.rank != 0) {
		if (!pair_fresh(src)) {
			eng.pair_ok = pair_keys(v->dmr.own_id, src, n->net_id, eng.ukek, eng.kmac);
			eng.pair_id = src;
			eng.pair_serial = codeplug_kv_serial();
		}
		pair = eng.pair_ok && otar_zone_open(buf, len, &a, eng.kmac, &z);
		if (pair && !(z.flags & OTAR_ZONE_PAIR)) {
			otar_zone_done(false);	// opened under the pair's keys but says it isn't: refused
			return false;
		}
	}
	if (!pair && !nz_open_group(v, buf, len, &a, &z)) {
		otar_zone_done(false);
		return false;
	}
	if (!pair) {
		// Under the group key: never a counter of the individual messages (7.6); the same one again dropped
		for (unsigned i = 0; i < NZ_SEEN; i++)
			if (nz.seen[i].src == src && nz.seen[i].num == z.msgnum) {
				otar_zone_done(false);
				return false;
			}
		nz.seen[nz.seen_i].src = src;
		nz.seen[nz.seen_i].num = z.msgnum;
		nz.seen_i = (uint8_t)((nz.seen_i + 1u) % NZ_SEEN);
		(void)zone_share_sealed_offer(src, group, OTAR_ZONE_PRE, z.rec_len);
		otar_zone_done(true);	// the buffer the offer's now, or freed by it (Accept zone shares Off, the hourly limit)
		return true;
	}
	if (!fresh_or_tell(v, n, src, z.msgnum, now)) {
		otar_zone_done(false);
		return false;
	}
	nz.from = src;
	nz.num = z.msgnum;
	nz.rec_len = z.rec_len;
	nz.rec_sys = z.net_sys;
	if (src != authority()) {
		// A backup net control's: the user is asked (47.1), as a share is
		bool offered = zone_share_sealed_offer(src, false, OTAR_ZONE_PRE, z.rec_len);
		otar_zone_done(true);
		if (eng.out_len == 0) {
			otar_msg_t *m = &eng.ros_m;
			memset(m, 0, sizeof *m);
			m->net_id = n->net_id;
			m->rank = n->rank;
			m->result = offered ? OTAR_ACK_ASKED : OTAR_ACK_REFUSED;
			m->echo = z.msgnum;
			m->msgnum = next_msgnum(now);
			otar_addr_t back = { v->dmr.own_id, src };
			out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
		}
		return true;
	}
	if (src == nz.last_from && nz_fnv(&buf[OTAR_ZONE_PRE], z.rec_len) == nz.last_hash) {
		// The same zone again (a retry whose answer was lost): answered, nothing written
		otar_zone_done(false);
		nz_res.channels = 0;
		nz_res.out_of_band = 0;
		nz_res.updated = true;
		nz_answer(v, n, now, true);
		return true;
	}
	// The import list's key: the record's name (header: version, length (2), zone ID (4), flags, counts (2), then the
	// name's length and the name); the radio's OTAR system for the net's channels
	const uint8_t *rec = &buf[OTAR_ZONE_PRE];
	int nl = z.rec_len > 11u ? rec[10] : 0;
	if (nl > (int)ZS_NAME_MAX || 11 + nl > (int)z.rec_len)
		nl = 0;
	nz.key = nz_key(n->net_id, &rec[11], nl);
	nz.own_sys = v->otar.on ? v->otar.system : CODEPLUG_SYSTEM_NONE;
	nz.job = true;
	nz.job_done = false;
	if (!storage_job_post(nz_job, NULL)) {
		nz.job = false;
		otar_zone_done(false);	// the storage busy: the net control's next try
	}
	return true;
}

// A ZONE in the air or awaited: the engine's other messages wait (quiet)
static bool nz_busy(void)
{
	return nz.on && (nz.waiting || nz.sending);
}

// Once the radio is in its net, after the start or a join (housekeeping task): an owed list a build before 2026-12-05
// kept at NZ_KEY_OLD, member name slot 0, moved to NZ_KEY (unless one is there already) and removed there. A name record (at most 13 octets) is left
// alone: an owed list is never shorter than NZ_ENT
static void nz_migrate_job(void *ctx)
{
	(void)ctx;
	uint8_t *b = pvPortMalloc(NZ_REC_MAX);
	if (b == NULL)
		return;
	static const uint16_t olds[] = { NZ_KEY_OLD, NZ_KEY_OLD2 };
	for (unsigned i = 0; i < sizeof olds / sizeof olds[0]; i++) {
		int n = codeplug_kv_get(olds[i], b, NZ_REC_MAX);
		if (n >= (int)NZ_ENT && n <= (int)NZ_REC_MAX) {
			uint8_t none;
			if (codeplug_kv_get(NZ_KEY, &none, 1) < 0)
				(void)codeplug_kv_set(NZ_KEY, b, (uint16_t)n);
			(void)codeplug_kv_remove(olds[i]);
		}
	}
	vPortFree(b);
}

// Leaving or starting a net (the roster cleared, the housekeeping task): no zone is owed to anyone
static void nz_forget(void)
{
	uint8_t b[NZ_ENT];
	if (codeplug_kv_get(NZ_KEY, b, sizeof b) > 0) {
		memset(b, 0, sizeof b);
		(void)codeplug_kv_set(NZ_KEY, b, sizeof b);
	}
}

// No longer a net control (demoted) or out of the net: the run and the catch-up end
static void nz_stop(void)
{
	if (!nz.on && nz.owe == NULL && nz.catch_id == 0)
		return;
	nz.on = false;
	nz.waiting = false;
	nz.sending = false;
	nz.catch_id = 0;
	if (nz.owe != NULL)
		vPortFree(nz.owe);
	nz.owe = NULL;
	nz.owe_dirty = false;
}

// Out of the net: the run ends; the ZONE held is let go, or, while its import runs, once that is done (nz_reap: the
// storage task reads the buffer meanwhile), its answer and banner not given
static void nz_left(void)
{
	nz_stop();
	if (nz.job)
		nz.job_quiet = true;
	else
		otar_zone_done(false);
}

// Out of the net, each tick: an import that outlived it done, the buffer free
static void nz_reap(void)
{
	nz.migrated = false;	// out of a net: the owed list's old record looked for again once the radio is in one
	if (nz.job && nz.job_done) {
		nz.job = false;
		nz.job_quiet = false;
		otar_zone_done(false);
	}
}

// --- The UI ---

uint8_t ui_svc_net_zone_send(const radio_view_t *v, uint16_t zone, uint32_t id, uint8_t *total)
{
	otar_net_t n;
	net_read(&n);
	uint16_t net_id = n.net_id;
	uint8_t rank = n.rank;
	bool in = (n.flags & OTAR_NET_IN) && !(n.flags & OTAR_NET_REMOVED);
	crypto_wipe(&n, sizeof n);
	char zname[CODEPLUG_NAME_LEN + 1];
	*total = 0;
	if (!in || v->dmr.own_id == 0)
		return UI_NET_NO_MEMBER;
	if (!codeplug_zone_name(zone, zname))
		return UI_NET_NOT_AES;
	if (v->ch.mode != RADIO_MODE_DMR)
		return UI_NET_NOT_DMR;
	if (rank != 0) {
		// A net control: each member under its pair's keys (47.4)
		if (nz.on || nz.owe != NULL || nz.owe_saving)
			return UI_NET_BUSY;
		// A zone with nothing to send (no channel, or none fits) isn't a run
		uint8_t *r = pvPortMalloc(ZS_RECORD_MAX);
		uint8_t inc = 0, ns = 0;
		int rl = r != NULL ? zone_export_net(zone, v->otar.on ? v->otar.system : 0xFFFFu, r, (int)OTAR_ZONE_REC_MAX,
						     &inc, &ns) : 0;
		if (r != NULL)
			vPortFree(r);
		if (rl <= 0)
			return r == NULL ? UI_NET_BUSY : UI_NET_NOT_AES;
		*total = inc;
		uint8_t *b = owe_load();
		memset(&nz, 0, offsetof(__typeof__(nz), job));
		nz.owe = b;
		nz.slot = b != NULL ? owe_slot(b, zname, true) : NZ_ZONES;
		nz.owe_dirty = b != NULL;
		nz.on = true;
		nz.zone = zone;
		memcpy(nz.name, zname, CODEPLUG_NAME_LEN);
		nz.only = id;
		nz.total = id != 0 ? 1u : nz_count(v->dmr.own_id);
		return UI_NET_OK;
	}
	// A member: under the group key, to one radio or the talkgroup the channel calls (47.1)
	uint32_t dst = id;
	bool group = false;
	if (dst == 0) {
		if (v->dmr.target_private || v->dmr.target_id == 0)
			return UI_NET_NO_TG;
		dst = v->dmr.target_id;
		group = true;
	}
	if (!v->otar.on || !v->otar.has_kid)
		return UI_NET_NOT_MANAGED;
	if (otar_zone_send_state() == OTAR_SEND_SENDING)
		return UI_NET_BUSY;
	uint8_t tek[OTAR_KEY_LEN], k[OTAR_KEY_LEN];
	if (codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, v->otar.kid, tek, sizeof tek) != (int)sizeof tek)
		return UI_NET_NOT_MANAGED;
	otar_group_mac_key(tek, OTAR_GK_ZS, k);
	crypto_wipe(tek, sizeof tek);
	uint8_t *b = pvPortMalloc(OTAR_ZONE_MAX);
	int len = 0;
	if (b != NULL) {
		otar_zone_t oz;
		memset(&oz, 0, sizeof oz);
		uint8_t inc = 0;
		int rl = zone_export_zone(zone, &b[OTAR_ZONE_PRE], (int)OTAR_ZONE_REC_MAX, &inc);
		oz.net_id = net_id;
		oz.rank = rank;
		oz.rec_len = (uint16_t)rl;
		oz.msgnum = next_msgnum(hal_millis());
		otar_addr_t a = { v->dmr.own_id, dst };
		if (rl > 0 && oz.msgnum != 0)
			len = otar_zone_seal(b, &a, k, &oz);
		*total = inc;
	}
	crypto_wipe(k, sizeof k);
	bool ok = len > 0 && otar_zone_send(dst, group, b, len);
	if (b != NULL)
		vPortFree(b);
	return ok ? UI_NET_OK : UI_NET_BUSY;
}

bool ui_svc_net_zone_sending(void)
{
	return nz.on && !nz.catchup;
}

void ui_svc_net_zone_view(ui_nz_view_t *r)
{
	memset(r, 0, sizeof *r);
	r->on = nz.on && !nz.catchup;
	if (!r->on)
		return;
	memcpy(r->name, nz.name, sizeof r->name - 1u);
	r->total = nz.total;
	r->got = nz.got;
	r->owed = nz.owed;
	r->done = (uint8_t)(nz.got + nz.owed + nz.refused);
}
#endif	// CONFIG_ZONE_SHARE

#endif	// UI_SVC_OTAR_PART
