// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Get status (docs/spec/otar.md 57): the OTAR engine's half. Part of ui_svc_otar.c, which #includes this file at its
// end, so it shares the engine's state and helpers; compiled on its own (the build compiles every .c here) it is empty.
//   the net control  STATUS_Q to one member, tried up to GS_TRIES times ACK_WAIT_MS apart until the STATUS echoing
//                    the last try comes (gs_step, gs_on_status); one at a time
//   a member         a roster net control's STATUS_Q, not revoked, with a fresh number: STATUS back under the pair's
//                    keys (gs_on_query), at most once per GS_GAP_MS per net control, never under radio silence. Allow
//                    locating doesn't cover it: it carries no position (57.3)
//   any radio        what the answer needs and the radio core doesn't keep: when the user last transmitted, when the
//                    radio last received, and the battery's voltage over the last 5 minutes (gs_track)
#ifdef UI_SVC_OTAR_PART

#define GS_TRIES	3u
#define GS_GAP_MS	10000u	// a member answers one net control at most this often (as LOCATE, 7.7)
#define GS_MV_N		6u	// battery samples a minute apart: the trend spans 5 minutes
#define GS_MV_MS	60000u
#define GS_MV_QUIET_MS	30000u	// no sample this soon after a transmission ended: its load pulled the voltage down
#define GS_MV_STALE_MS	(3u * GS_MV_MS)	// no trend when the newest sample is older (transmitting all the time)
#define GS_RX_SELF_MS	5000u	// a reception that ended this recently is the question itself: the one before is said

static struct {
	// The net control's question
	uint32_t id;		// the member (0 none)
	uint8_t state;		// UI_GS_*
	bool send, waiting;
	uint8_t tries;
	uint32_t sent_num, ans_by, got_at;
	uint8_t stat[OTAR_STAT_BODY];	// GOT: the answer's body after the echo
	// A member: the net controls it answered last, and when
	struct {
		uint32_t id, at;
	} ans[4];
	// Any radio: the user's last transmission and the last reception (seen going on, 0 none), any transmission
	// (the radio's own data too: its load is the same), the battery samples
	uint32_t ptt_at, rx_at, tx_at;
	uint32_t rx_prev;	// the reception before the last (or the one going on): its last tick, 0 none
	bool rx_in;		// a reception is going on (gs_track saw RS_RX at its last tick)
	uint32_t mv_at;		// the newest sample's time
	uint16_t mv[GS_MV_N];	// oldest first
	uint8_t mv_n;
} gs;

// Every engine tick, in a net or not: a transmission the user keyed (not the radio's own data, an ACK or a beacon),
// a reception, a battery sample a minute after the last, never within GS_MV_QUIET_MS of the end of a transmission.
// From its end, not its start (radio_view_t.last_tx_ms): a long one would otherwise be sampled as it ends
// Its own frame, not engine_tick's: engine_tick is on the UI task's deepest path (on_member > pair_keys)
static __attribute__((noinline)) void gs_track(const radio_view_t *v, uint32_t now)
{
	uint32_t t = now != 0 ? now : 1u;
	if (v->state == RS_TX) {
		gs.tx_at = t;
		if (!v->tx_auto && !v->aprs_tx)
			gs.ptt_at = t;
	} else if (v->state == RS_RX) {
		if (!gs.rx_in)
			gs.rx_prev = gs.rx_at;	// a new reception: the last one's end kept
		gs.rx_at = t;
	}
	gs.rx_in = v->state == RS_RX;
	if (v->battery_mv == 0 || v->state == RS_TX || (gs.mv_n != 0 && (uint32_t)(now - gs.mv_at) < GS_MV_MS) ||
	    (gs.tx_at != 0 && (uint32_t)(now - gs.tx_at) < GS_MV_QUIET_MS))
		return;
	if (gs.mv_n == GS_MV_N) {
		memmove(&gs.mv[0], &gs.mv[1], (GS_MV_N - 1u) * sizeof gs.mv[0]);
		gs.mv_n--;
	}
	gs.mv[gs.mv_n++] = v->battery_mv;
	gs.mv_at = now;
}

static uint32_t gs_since(uint32_t at, uint32_t now)
{
	return at == 0 ? OTAR_STS_NONE : (uint32_t)(now - at) / 1000u;
}

// The member's status into m->stat (otar_status_pack). Apart from gs_on_query: its locals aren't on the stack under
// the pair keys' X25519
static __attribute__((noinline)) void gs_fill(const radio_view_t *v, otar_msg_t *m, uint32_t now)
{
	otar_status_t s;
	memset(&s, 0, sizeof s);
	bool dirty;
	s.build = otar_build_id(&dirty);
	if (dirty)
		s.flags |= OTAR_STS_DIRTY;
	s.bat_mv = v->battery_mv;
	s.bat_pct = v->battery_mv != 0 ? v->battery_pct : (uint8_t)OTAR_STS_PCT_NONE;
	if (gs.mv_n == GS_MV_N && (uint32_t)(now - gs.mv_at) < GS_MV_STALE_MS) {
		int32_t d = ((int32_t)gs.mv[GS_MV_N - 1u] - (int32_t)gs.mv[0]) / 10;
		s.trend_10mv = (int8_t)(d > 127 ? 127 : d < -127 ? -127 : d);
		s.flags |= OTAR_STS_TREND;
	}
	s.ptt_s = gs_since(gs.ptt_at, now);
	// The question was a reception too, just ended (found on the bench, 2026-12-05: "Last heard 0s ago" every time):
	// the reception before it is said
	s.rx_s = gs_since(gs.rx_at != 0 && (uint32_t)(now - gs.rx_at) < GS_RX_SELF_MS ? gs.rx_prev : gs.rx_at, now);
	// The request as heard: its data burst's level, else the receiver's now
	int16_t r = v->dmr.rssi_dbm != 0 ? v->dmr.rssi_dbm : v->rssi_dbm;
	s.rssi_dbm = (int8_t)(r < -127 ? -127 : r > 0 ? 0 : r);
	s.up_s = now / 1000u;
	if (v->otar.on) {
		s.keyset = v->otar.keyset;
		s.kid = v->otar.has_kid ? v->otar.kid : 0u;
		if (v->otar.has_next)
			s.flags |= OTAR_STS_NEXT;
	}
	if (v->otar.clock_ok) {
		s.flags |= OTAR_STS_CLOCK;
		s.clock_src = v->otar.clock_src;
	}
	if (may_locate())	// in a net, its policy's (otar.md 58.2)
		s.flags |= OTAR_STS_LOC;
	if (may_zeroize())
		s.flags |= OTAR_STS_WIPE;
#if CONFIG_POSITION
	// Whether there is a fix and how old, never where: Allow locating is LOCATE's (57.3)
	position_fix_t f;
	uint8_t src = position_fix(&f, now);
	if (src != POSITION_SRC_NONE) {
		s.flags |= OTAR_STS_FIX;
		s.pos_src = src;
		uint32_t age = (int32_t)(now - f.ms) < 0 ? 0u : (uint32_t)(now - f.ms) / 1000u;
		s.fix_age_s = age > 0xFFFFu ? (uint16_t)0xFFFFu : (uint16_t)age;
	}
	crypto_wipe(&f, sizeof f);
#endif
	otar_status_pack(&s, m->stat);
}

// A member: the slot of gs.ans for answering net control src now, -1 when it answered it less than GS_GAP_MS ago (or
// the four slots all did, each that recently)
static int gs_slot(uint32_t src, uint32_t now)
{
	const unsigned n = sizeof gs.ans / sizeof gs.ans[0];
	for (unsigned i = 0; i < n; i++)
		if (gs.ans[i].id == src)
			return (uint32_t)(now - gs.ans[i].at) >= GS_GAP_MS ? (int)i : -1;
	for (unsigned i = 0; i < n; i++)
		if (gs.ans[i].id == 0 || (uint32_t)(now - gs.ans[i].at) >= GS_GAP_MS)
			return (int)i;
	return -1;
}

// STATUS_Q (57) from a net control on the roster, not revoked, its number fresh: STATUS back to it under the pair's
// keys, its body encrypted, echoing the question. Never under radio silence; Allow locating doesn't matter
static __attribute__((noinline)) void gs_on_query(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (radio_silent() || !otar_roster_find(src, &nc) || nc.rank == 0 || (nc.flags & OTAR_M_REVOKED) ||
	    eng.out_len != 0 || eng.tek_due || eng.ros_due)
		return;
	int slot = gs_slot(src, now);
	if (slot < 0)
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
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->echo = echo;
	gs_fill(v, m, now);
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	out_set(src, false, otar_status_build(eng.out, &back, eng.kmac, m));
	crypto_wipe(m, sizeof *m);
	if (eng.out_len != 0) {
		gs.ans[slot].id = src;
		gs.ans[slot].at = now;
	}
}

// A net control: a try of the question, once the transport is free; its STATUS within ACK_WAIT_MS, else another try
static __attribute__((noinline)) void gs_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = gs.id;
	gs.send = false;
	if (!pair_fresh(to)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, to, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = to;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok) {
		gs.state = UI_GS_NO_ANSWER;
		gs.got_at = now;
		return;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, otar_status_q_build(eng.out, &a, eng.kmac, m));
	gs.sent_num = m->msgnum;
	gs.waiting = true;
	gs.tries++;
	gs.ans_by = now + ACK_WAIT_MS;
}

// A net control: the STATUS it waits for, from the member it asked, echoing its last try. Anything else is dropped
// before the X25519 its MAC needs
static __attribute__((noinline)) void gs_on_status(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						    const otar_net_t *n, uint32_t now)
{
	if (!gs.waiting || src != gs.id)
		return;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	if (!pair_keys(v->dmr.own_id, src, n->net_id, ukek, kmac))
		return;
	crypto_wipe(ukek, sizeof ukek);
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = otar_open(msg, len, &a, NULL, kmac, m) && m->net_id == n->net_id && m->echo == gs.sent_num;
	crypto_wipe(kmac, sizeof kmac);
	if (ok) {
		gs.waiting = false;
		gs.state = UI_GS_GOT;
		memcpy(gs.stat, m->stat, sizeof gs.stat);
		gs.got_at = now;
		if (src == eng.oos_id)
			eng.oos_id = 0;		// it answers again
	}
	crypto_wipe(m, sizeof *m);
}

// A net control's question in the engine tick: a try timed out, the next try once the air is free
static __attribute__((noinline)) bool gs_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool go)
{
	bool changed = false;
	if (gs.waiting && (int32_t)(now - gs.ans_by) >= 0) {
		gs.waiting = false;
		if (gs.tries < GS_TRIES) {
			gs.send = true;
		} else {
			gs.state = UI_GS_NO_ANSWER;
			gs.got_at = now;
		}
		changed = true;
	}
	if (gs.send && n->rank != 0 && go) {
		gs_send(v, n, now);
		changed = true;
	}
	return changed;
}

// The waits the engine's other paths look at: a STATUS awaited (quiet), from src (the ACKs worth an X25519), echoing
static bool gs_busy(void) { return gs.waiting; }
static bool gs_waits(uint32_t src) { return gs.waiting && gs.id == src; }
static bool gs_waits_num(uint32_t src, uint32_t echo) { return gs_waits(src) && gs.sent_num == echo; }

// The member said "old message number" to the question (oos_got): skipped past it, the next try at once; else no answer
static void gs_oos(bool skipped, uint32_t now)
{
	if (skipped) {
		gs.ans_by = now;
	} else {
		gs.waiting = false;
		gs.state = UI_GS_NO_ANSWER;
		gs.got_at = now;
	}
}

// The question not delivered (the transport's link ACK never came): a try gone
static void gs_send_failed(uint32_t now)
{
	if (gs.waiting)
		gs.ans_by = now;
}

// The net joined or left: the question and the answers given go; what the radio saw stays (gs_track)
static void gs_reset(void)
{
	gs.id = 0;
	gs.state = UI_GS_NONE;
	gs.send = gs.waiting = false;
	memset(gs.ans, 0, sizeof gs.ans);
	crypto_wipe(gs.stat, sizeof gs.stat);
}

// Member id added again: an answer shown from before is cleared
static void gs_forget(uint32_t id)
{
	if (id == gs.id && gs.state != UI_GS_ASKING) {
		gs.id = 0;
		gs.state = UI_GS_NONE;
		crypto_wipe(gs.stat, sizeof gs.stat);
	}
}

uint8_t ui_svc_net_status(const radio_view_t *v, uint32_t id)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (gs.state == UI_GS_ASKING)
		return UI_NET_BUSY;
	gs.id = id;
	gs.state = UI_GS_ASKING;
	gs.send = true;
	gs.waiting = false;
	gs.tries = 0;
	crypto_wipe(gs.stat, sizeof gs.stat);
	return UI_NET_OK;
}

void ui_svc_net_status_view(uint32_t id, ui_gs_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id == 0 || id != gs.id)
		return;
	r->state = gs.state;
	if (r->state != UI_GS_ASKING)
		r->age_s = (uint32_t)(hal_millis() - gs.got_at) / 1000u;
	if (r->state == UI_GS_GOT && !otar_status_unpack(gs.stat, &r->s))
		r->state = UI_GS_NO_ANSWER;	// never: it was checked as it came
}

#endif	// UI_SVC_OTAR_PART
