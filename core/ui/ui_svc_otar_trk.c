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
// The area (geofence, otar.md 53.1): the net control's position and a radius, sent with FENCE through the same run;
// a member keeps it in the codeplug (FEN_KEY), looks at its own fix every FEN_LOOK_MS, and outside (twice in a row,
// past the radius; back inside 90 % of it) says so with a POSITION OUTSIDE, erasing the net's keys first when told
#ifdef UI_SVC_OTAR_PART

#define TRK_KEY		0x7E62u		// the fork codeplug record: the net control's tracking minutes (1 octet)
#define TRK_MAX		12u		// members whose positions are kept
#define TRK_TRIES	2u
#define TRK_WAIT_MS	ACK_WAIT_MS
#define TRK_HELLO_MS	20000u		// after a HELLO's answer, its TRACK
#define TRK_REC		12u		// TRK_KEY: minutes, radius km (2), on (zeroize outside), center lat (4), lon (4)
#define FEN_KEY		0x7E63u		// a member's area: its net control (4), lat (4), lon (4), radius km (2), on (1)
#define FEN_REC		15u
#define FEN_LOOK_MS	30000u
enum { TRK_TRACK = 1, TRK_FENCE = 2 };	// what a run or a HELLO's again sends

static struct {
	// The net control
	bool loaded;
	uint8_t mins;			// 0 off
	bool run, send, waiting;
	uint16_t next;			// the roster's next entry to send to
	uint8_t tries;
	uint32_t to, num, due;
	uint8_t what;			// the run's: TRK_TRACK or TRK_FENCE
	uint32_t again_id, again_at;	// a member whose HELLO was answered: its TRACK and FENCE again
	uint8_t again_what;
	uint16_t fen_km;		// the net control's area (0 none) ...
	uint8_t fen_zero;		// ... outside it erase the keys
	int32_t fen_lat, fen_lon;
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
	uint8_t m_owe;			// a POSITION owed by the area: 1 outside, 2 back inside, 0 none
} trk;

// A member's area
static struct {
	bool loaded;
	uint32_t nc;
	int32_t lat, lon;
	uint16_t km;			// 0: none
	uint8_t zero;
	bool out;
	uint8_t seen;			// looks in a row past the line
	uint32_t look_at;
	uint8_t rec[FEN_REC];		// the storage job's copy
} fen;

static uint8_t trk_kv[TRK_REC];	// the record the storage job writes
static void trk_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(TRK_KEY, trk_kv, TRK_REC);
}
static void fen_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(FEN_KEY, fen.rec, FEN_REC);
}
static int32_t trk_get32(const uint8_t *p)
{
	return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
}
static void trk_put32(uint8_t *p, int32_t v)
{
	p[0] = (uint8_t)((uint32_t)v >> 24);
	p[1] = (uint8_t)((uint32_t)v >> 16);
	p[2] = (uint8_t)((uint32_t)v >> 8);
	p[3] = (uint8_t)v;
}

static void trk_load(void)
{
	if (trk.loaded)
		return;
	trk.loaded = true;
	uint8_t b[TRK_REC];
	memset(b, 0, sizeof b);
	int n = codeplug_kv_get(TRK_KEY, b, TRK_REC);
	trk.mins = n >= 1 && b[0] <= 60u ? b[0] : 0u;
	if (n == (int)TRK_REC) {
		trk.fen_km = (uint16_t)((b[1] << 8) | b[2]);
		trk.fen_zero = b[3] != 0;
		trk.fen_lat = trk_get32(&b[4]);
		trk.fen_lon = trk_get32(&b[8]);
	}
}
static void trk_save(void)
{
	trk_kv[0] = trk.mins;
	trk_kv[1] = (uint8_t)(trk.fen_km >> 8);
	trk_kv[2] = (uint8_t)trk.fen_km;
	trk_kv[3] = trk.fen_zero;
	trk_put32(&trk_kv[4], trk.fen_lat);
	trk_put32(&trk_kv[8], trk.fen_lon);
	(void)storage_job_post(trk_job, NULL);
}
static void fen_load(void)
{
	if (fen.loaded)
		return;
	fen.loaded = true;
	uint8_t b[FEN_REC];
	if (codeplug_kv_get(FEN_KEY, b, FEN_REC) != (int)FEN_REC)
		return;
	fen.nc = (uint32_t)trk_get32(b);
	fen.lat = trk_get32(&b[4]);
	fen.lon = trk_get32(&b[8]);
	fen.km = (uint16_t)((b[12] << 8) | b[13]);
	fen.zero = b[14] != 0;
}

bool ui_svc_net_needs_gps(void)
{
	trk_load();
	fen_load();
	return trk.m_mins != 0 || fen.km != 0;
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
	trk_save();
	trk.what = TRK_TRACK;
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
	uint8_t what = (uint8_t)((trk.mins != 0 ? TRK_TRACK : 0u) | (trk.fen_km != 0 ? TRK_FENCE : 0u));
	if (what != 0 && !trk.run) {
		trk.again_id = id;
		trk.again_what = what;
		trk.again_at = now + TRK_HELLO_MS;
	}
}

// The net control: the area, around this radio's position now (0 km: none), told to every member in turn
uint8_t ui_svc_net_fence_set(uint16_t km, bool wipe)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (storage_job_busy())
		return UI_NET_BUSY;
	trk_load();
	if (km != 0) {
#if CONFIG_POSITION
		position_fix_t f;
		if (position_fix(&f, hal_millis()) == POSITION_SRC_NONE)
			return UI_NET_NO_FIX;
		trk.fen_lat = f.lat;
		trk.fen_lon = f.lon;
#else
		return UI_NET_NO_FIX;
#endif
	}
	trk.fen_km = km;
	trk.fen_zero = wipe ? 1u : 0u;
	trk_save();
	trk.what = TRK_FENCE;
	trk.run = true;
	trk.next = 0;
	trk.tries = 0;
	trk.waiting = false;
	trk.send = true;
	nl_add(UI_NL_FENCE, 0, (uint16_t)(km | (wipe ? 0x8000u : 0u)));
	return UI_NET_OK;
}

void ui_svc_net_fence_view(uint16_t *km, bool *wipe)
{
	trk_load();
	*km = trk.fen_km;
	*wipe = trk.fen_zero != 0;
}

static void trk_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, uint8_t what, uint32_t now)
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
	otar_addr_t a = { v->dmr.own_id, to };
	if (what == TRK_FENCE) {
		m->lat = trk.fen_lat;
		m->lon = trk.fen_lon;
		m->keyset = trk.fen_km;
		m->on = trk.fen_zero;
		out_set(to, false, otar_fence_build(eng.out, &a, eng.kmac, m));
	} else {
		m->on = trk.mins;
		out_set(to, false, otar_track_build(eng.out, &a, eng.kmac, m));
	}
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
			trk_send(v, n, e.id, trk.what, now);
			trk.tries++;
			trk.waiting = true;
			trk.due = now + TRK_WAIT_MS;
			return true;
		}
		if (!trk.run && trk.again_id != 0 && (int32_t)(now - trk.again_at) >= 0 && free_air) {
			uint8_t w = (trk.again_what & TRK_FENCE) ? TRK_FENCE : TRK_TRACK;
			trk_send(v, n, trk.again_id, w, now);
			trk.again_what &= (uint8_t)~w;
			if (trk.again_what == 0)
				trk.again_id = 0;
			else
				trk.again_at = now + TRK_HELLO_MS;	// the other after this one's answer
			return true;
		}
		return false;
	}
	// A member: its area looked at; its POSITION when due
	fen_look(v, now);
	bool owed = trk.m_owe != 0 && fen.nc != 0;
	if (trk.m_mins == 0 && !trk.m_now && !owed)
		return false;
	if ((!trk.m_now && !owed && (int32_t)(now - trk.m_due) < 0) || !free_air || radio_silent())
		return false;
	if (owed && !trk.m_now)
		trk.m_to = fen.nc;	// the area's net control is told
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
	m->result = !may_locate() ? OTAR_POS_REFUSED : own_fix(m, now) ? OTAR_POS_OK :	// the net's policy (58.2)
		    OTAR_POS_NO_FIX;
	if (m->result == OTAR_POS_OK && fen.out)
		m->result = OTAR_POS_OUTSIDE;	// outside its area: said whatever else asked (53.1)
	trk.m_owe = 0;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, to };
	out_set(to, false, otar_position_build(eng.out, &back, eng.kmac, m));
	crypto_wipe(m, sizeof *m);
	trk.m_now = false;
	if (trk.m_mins != 0)
		trk.m_due = now + (uint32_t)trk.m_mins * 60000u;
	return true;
}

// A member: its own fix against its area, every FEN_LOOK_MS
static __attribute__((noinline)) void fen_look(const radio_view_t *v, uint32_t now)
{
	fen_load();
	if (fen.km == 0 || (int32_t)(now - fen.look_at) < 0)
		return;
	fen.look_at = now + FEN_LOOK_MS;
#if CONFIG_POSITION
	position_fix_t f;
	if (position_fix(&f, now) == POSITION_SRC_NONE)
		return;
	uint32_t d;
	uint16_t brg;
	dmr_gps_range(fen.lat, fen.lon, f.lat, f.lon, &d, &brg);
	uint32_t lim = (uint32_t)fen.km * 1000u;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_FENCE;
	ev.id = fen.nc;
	if (!fen.out) {
		fen.seen = d > lim ? (uint8_t)(fen.seen + 1u) : 0u;
		if (fen.seen < 2u)
			return;		// twice in a row: a fix that jumps once isn't a radio gone
		fen.out = true;
		fen.seen = 0;
		trk.m_owe = 1;
		nl_add(UI_NL_OUTSIDE, fen.nc, fen.zero);
		if (fen.zero && v->otar.on) {
			radio_req_otar(RADIO_OTAR_FORGET, 0);	// the net's keys, as key expiry erases them (46)
			eng_scrub();
		}
		ev.index = 1;
		ev.ok = fen.zero != 0;
	} else if (d < lim / 10u * 9u) {
		fen.out = false;
		trk.m_owe = 2;
		nl_add(UI_NL_INSIDE, fen.nc, 0);
		ev.index = 2;
	} else {
		return;
	}
	(void)ui_notify(&ev);
#else
	(void)v;
#endif
}

// A member: FENCE from a net control on the roster, fresh: the area kept, a POSITION answers it
static __attribute__((noinline)) void on_fence(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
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
	fen_load();
	fen.nc = src;
	fen.lat = m->lat;
	fen.lon = m->lon;
	fen.km = (uint16_t)m->keyset;
	fen.zero = m->on;
	fen.out = false;
	fen.seen = 0;
	fen.look_at = now;
	trk_put32(fen.rec, (int32_t)fen.nc);
	trk_put32(&fen.rec[4], fen.lat);
	trk_put32(&fen.rec[8], fen.lon);
	fen.rec[12] = (uint8_t)(fen.km >> 8);
	fen.rec[13] = (uint8_t)fen.km;
	fen.rec[14] = fen.zero;
	(void)storage_job_post(fen_job, NULL);	// busy: kept in RAM, the next FENCE or HELLO's saves it
	trk.m_to = src;
	trk.m_echo = m->msgnum;
	trk.m_now = true;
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

// The net control: member src left its area, or is back (was_out): said at once, and logged. Its own frame: the
// event stays off the POSITION's key derivation (the UI task's deepest path)
static __attribute__((noinline)) void trk_said(uint32_t src, bool was_out)
{
	nl_add(was_out ? UI_NL_INSIDE : UI_NL_OUTSIDE, src, 0);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_FENCE;
	ev.id = src;
	ev.index = was_out ? 2u : 1u;
	ev.ok = true;	// a net control's own (the member's name in name)
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(src, nm);
	memcpy(ev.name, nm, sizeof nm < sizeof ev.name ? sizeof nm : sizeof ev.name - 1u);
	(void)ui_notify(&ev);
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
	bool was_out = p->id == src && p->state == UI_LOC_OUTSIDE;
	p->id = src;
	p->state = m->result == OTAR_POS_OK ? UI_LOC_GOT : m->result == OTAR_POS_NO_FIX ? UI_LOC_NO_FIX :
		   m->result == OTAR_POS_OUTSIDE ? UI_LOC_OUTSIDE : UI_LOC_REFUSED;
	p->lat = p->state == UI_LOC_GOT || p->state == UI_LOC_OUTSIDE ? m->lat : 0;
	p->lon = p->state == UI_LOC_GOT || p->state == UI_LOC_OUTSIDE ? m->lon : 0;
	if (was_out != (p->state == UI_LOC_OUTSIDE) && (was_out || p->state == UI_LOC_OUTSIDE))
		trk_said(src, was_out);	// left its area, or back in it (53.1)
	p->age_s = m->age_s;
	p->got_at = now;
	crypto_wipe(m, sizeof *m);
}

static void trk_forget(void)
{
	fen_load();
	if (fen.km != 0) {	// leaving the net: its area goes too
		memset(fen.rec, 0, sizeof fen.rec);
		(void)storage_job_post(fen_job, NULL);
	}
	fen.km = 0;
	fen.nc = 0;
	fen.out = false;
	trk.m_owe = 0;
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
		if ((t->state == UI_LOC_GOT || t->state == UI_LOC_OUTSIDE) && position_fix(&f, now) != POSITION_SRC_NONE) {
			t->range = true;
			dmr_gps_range(f.lat, f.lon, t->lat, t->lon, &t->dist_m, &t->bearing);
		}
#endif
		return true;
	}
	return false;
}

#endif
