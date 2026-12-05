// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Position tracking (docs/spec/otar.md 53): every member's position on its net control's radio every few minutes,
// encrypted under each pair's keys, as commercial location services (LIP, AVL) and not APRS's clear text. Part of
// ui_svc_otar.c, which #includes this file at its end, so it shares the engine's state and helpers; compiled on its
// own it is empty.
//   the net control  Tracking (Keys > Positions): Off, 5, 15 or 60 minutes, kept in the codeplug (TRK_KEY). Set, it
//                    sends TRACK to each member in turn (TRK_TRIES, its POSITION awaited); a member's HELLO answered
//                    gets it again (a member forgets it at a restart). Each member's last POSITION in a table
//   a member         TRACK from a net control on the roster: a POSITION now, then every that many minutes while it
//                    is in the net, not silent (radio silence), Share location on; RAM only
#ifdef UI_SVC_OTAR_PART

#define TRK_KEY		0x7E02u		// the fork codeplug record: the net control's tracking minutes (1 octet)
#define TRK_MAX		12u		// members whose positions are kept
#define TRK_TRIES	2u
#define TRK_WAIT_MS	ACK_WAIT_MS
#define TRK_HELLO_MS	20000u		// after a HELLO's answer, its TRACK

static struct {
	// The net control
	bool loaded;
	uint8_t mins;			// 0 off
	bool run, send, waiting;
	uint16_t next;			// the roster's next entry to send to
	uint8_t tries;
	uint32_t to, num, due;
	uint32_t again_id, again_at;	// a member whose HELLO was answered: its TRACK again
	struct {
		uint32_t id;		// 0: free
		int32_t lat, lon;
		uint32_t got_at;	// ms
		uint16_t age_s;		// the fix's age when it came
		uint8_t state;		// UI_LOC_*
	} pos[TRK_MAX];			// the members' last positions: 20 octets each (a view each was 32)
	// A member
	uint32_t m_to, m_echo, m_due;
	uint8_t m_mins;
	bool m_now;
} trk;

static uint8_t trk_kv;	// the value the storage job writes
static void trk_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(TRK_KEY, &trk_kv, 1);
}

static void trk_load(void)
{
	if (trk.loaded)
		return;
	trk.loaded = true;
	uint8_t b = 0;
	trk.mins = codeplug_kv_get(TRK_KEY, &b, 1) == 1 && b <= 60u ? b : 0u;
}

uint8_t ui_svc_net_track_mins(void)
{
	trk_load();
	return trk.mins;
}

// The net control: tracking every mins minutes (0 off), told to every member in turn
uint8_t ui_svc_net_track_set(uint8_t mins)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (mins > 60u)
		return UI_NET_NO_MEMBER;
	if (storage_job_busy())
		return UI_NET_BUSY;
	trk_load();
	trk.mins = mins;
	trk_kv = mins;
	(void)storage_job_post(trk_job, NULL);
	trk.run = true;
	trk.next = 0;
	trk.tries = 0;
	trk.waiting = false;
	trk.send = true;
	if (mins == 0)
		memset(trk.pos, 0, sizeof trk.pos);
	nl_add(UI_NL_TRACK, 0, mins);
	return UI_NET_OK;
}

// The net control answered member id's HELLO: its TRACK again a little later (after that answer)
static void trk_hello(uint32_t id, uint32_t now)
{
	trk_load();
	if (trk.mins != 0 && !trk.run) {
		trk.again_id = id;
		trk.again_at = now + TRK_HELLO_MS;
	}
}

static void trk_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, uint32_t now)
{
	if (!pair_fresh(to)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, to, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = to;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok)
		return;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->on = trk.mins;
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, otar_track_build(eng.out, &a, eng.kmac, m));
	trk.to = to;
	trk.num = m->msgnum;
}

// Once per tick: the net control's run and a HELLO's TRACK; a member's own POSITIONs
static __attribute__((noinline)) bool trk_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air)
{
	bool free_air = air && eng.out_len == 0 && !eng.sending && msgnum_ready();
	if (n->rank != 0) {
		if (trk.run && trk.waiting && (int32_t)(now - trk.due) >= 0) {
			trk.waiting = false;
			if (trk.tries >= TRK_TRIES) {
				trk.next++;	// no answer: the next member
				trk.tries = 0;
			}
			trk.send = true;
		}
		if (trk.run && trk.send && free_air) {
			otar_member_t e;
			uint16_t total = 0;
			for (;;) {
				if (otar_roster_window(trk.next, &e, 1, &total) == 0 || trk.next >= total) {
					trk.run = trk.send = false;	// every member told
					return true;
				}
				if (e.id != v->dmr.own_id && !(e.flags & OTAR_M_REVOKED))
					break;
				trk.next++;
			}
			trk.send = false;
			trk_send(v, n, e.id, now);
			trk.tries++;
			trk.waiting = true;
			trk.due = now + TRK_WAIT_MS;
			return true;
		}
		if (!trk.run && trk.again_id != 0 && (int32_t)(now - trk.again_at) >= 0 && free_air) {
			trk_send(v, n, trk.again_id, now);
			trk.again_id = 0;
			return true;
		}
		return false;
	}
	// A member: its POSITION when due
	if (trk.m_mins == 0 && !trk.m_now)
		return false;
	if ((!trk.m_now && (int32_t)(now - trk.m_due) < 0) || !free_air || radio_silent())
		return false;
	otar_msg_t *m = &eng.ros_m;
	uint32_t to = trk.m_to;
	if (!pair_fresh(to)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, to, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = to;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok)
		return false;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->echo = trk.m_now ? trk.m_echo : 0u;	// the first answers the TRACK; the rest come by themselves
	m->result = SETTINGS_FIELD(otar_loc_off) != 0u ? OTAR_POS_REFUSED : own_fix(m, now) ? OTAR_POS_OK :
		    OTAR_POS_NO_FIX;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, to };
	out_set(to, false, otar_position_build(eng.out, &back, eng.kmac, m));
	crypto_wipe(m, sizeof *m);
	trk.m_now = false;
	trk.m_due = now + (uint32_t)trk.m_mins * 60000u;
	return true;
}

// A member: TRACK from a net control on the roster, fresh
static __attribute__((noinline)) void on_track(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					       const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (n->rank != 0 || !otar_roster_find(src, &nc) || nc.rank == 0 || (nc.flags & OTAR_M_REVOKED))
		return;
	if (!pair_fresh(src)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, src, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = src;
		eng.pair_serial = codeplug_kv_serial();
		if (!eng.pair_ok)
			return;
	}
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	trk.m_to = src;
	trk.m_mins = m->on;
	trk.m_echo = m->msgnum;
	trk.m_now = true;	// answered at once, whatever it asked (a stop too)
	(void)now;
}

// The net control: a POSITION not a LOCATE's: tracking's. Kept in the table
static __attribute__((noinline)) void trk_position(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	otar_member_t e;
	if (!otar_roster_find(src, &e) || (e.flags & OTAR_M_REVOKED))
		return;
	uint8_t k[OTAR_KEY_LEN];
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->net_id == n->net_id && (m->echo == 0 || m->echo == trk.num) && take_msgnum(src, m->msgnum, now);
	crypto_wipe(k, sizeof k);
	if (!ok)
		return;
	if (trk.run && trk.waiting && src == trk.to && m->echo == trk.num) {
		trk.waiting = false;	// its answer: the next member
		trk.next++;
		trk.tries = 0;
		trk.send = true;
	}
	unsigned slot = TRK_MAX, oldest = 0;
	for (unsigned i = 0; i < TRK_MAX; i++) {
		if (trk.pos[i].id == src) {
			slot = i;
			break;
		}
		if (trk.pos[i].id == 0 && slot == TRK_MAX)
			slot = i;
		if ((int32_t)(trk.pos[i].got_at - trk.pos[oldest].got_at) < 0)
			oldest = i;
	}
	if (slot == TRK_MAX)
		slot = oldest;
	__typeof__(trk.pos[0]) *p = &trk.pos[slot];
	p->id = src;
	p->state = m->result == OTAR_POS_OK ? UI_LOC_GOT : m->result == OTAR_POS_NO_FIX ? UI_LOC_NO_FIX : UI_LOC_REFUSED;
	p->lat = p->state == UI_LOC_GOT ? m->lat : 0;
	p->lon = p->state == UI_LOC_GOT ? m->lon : 0;
	p->age_s = m->age_s;
	p->got_at = now;
	crypto_wipe(m, sizeof *m);
}

static void trk_forget(void)
{
	trk.m_mins = 0;
	trk.m_now = false;
	trk.run = false;
	trk.again_id = 0;
	memset(trk.pos, 0, sizeof trk.pos);
}

// The positions table, as shown: i-th member with one (id 0 past the last); age and range from now
bool ui_svc_net_track_item(uint8_t i, ui_trk_view_t *t)
{
	memset(t, 0, sizeof *t);
	uint8_t k = 0;
	uint32_t now = hal_millis();
	for (unsigned j = 0; j < TRK_MAX; j++) {
		if (trk.pos[j].id == 0)
			continue;
		if (k++ != i)
			continue;
		t->id = trk.pos[j].id;
		t->state = trk.pos[j].state;
		t->lat = trk.pos[j].lat;
		t->lon = trk.pos[j].lon;
		t->age_s = trk.pos[j].age_s + (uint32_t)(now - trk.pos[j].got_at) / 1000u;
#if CONFIG_POSITION
		position_fix_t f;
		if (t->state == UI_LOC_GOT && position_fix(&f, now) != POSITION_SRC_NONE) {
			t->range = true;
			dmr_gps_range(f.lat, f.lon, t->lat, t->lon, &t->dist_m, &t->bearing);
		}
#endif
		return true;
	}
	return false;
}

#endif
