// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Remote listen (docs/spec/otar.md 55): a net control hears what is around a member for a few seconds, as commercial
// radios' remote monitor (ambience listening) does. Part of ui_svc_otar.c, which #includes this file at its end, so it
// shares the engine's state and helpers; compiled on its own it is empty.
//   the net control  LISTEN (the seconds) to one member under the pair's keys, LS_TRIES, its ACK awaited
//   a member         LISTEN from a net control on the roster, fresh: ACK, then once it has gone a private call to
//                    that net control for those seconds, its microphone open (radio_req_dmr_target, and PTT through
//                    the input task as the debug link's: radio_req_ptt alone never keyed the radio on the bench), in
//                    overs of at most INPUT_INJECT_MAX_MS, encrypted as the channel is; refused under radio silence and
//                    while stunned. The radio shows its transmission as any other (the DM-32's TX light can't be hidden)
#ifdef UI_SVC_OTAR_PART

#define LS_TRIES	2u
#define LS_GAP_MS	300u		// between two overs of a long listen

static struct {
	// The net control
	uint32_t id, num, due;
	uint8_t secs, tries, state;	// UI_LS_*
	bool send, waiting;
	// A member
	uint32_t m_to, m_next, m_left_ms;	// the next over's start, what is left to send
	uint8_t m_secs;
	bool m_due, m_on;
} ls;

uint8_t ui_svc_net_listen(const radio_view_t *v, uint32_t id, uint8_t secs)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED) || secs == 0 || secs > 60u)
		return UI_NET_NO_MEMBER;
	if (ls.state == UI_LS_ASKING)
		return UI_NET_BUSY;
	memset(&ls, 0, offsetof(__typeof__(ls), m_to));
	ls.id = id;
	ls.secs = secs;
	ls.state = UI_LS_ASKING;
	ls.send = true;
	nl_add(UI_NL_LISTEN, id, secs);
	return UI_NET_OK;
}

uint8_t ui_svc_net_listen_state(uint32_t id)
{
	return id != 0 && id == ls.id ? ls.state : (uint8_t)UI_LS_NONE;
}

// Once per tick: the net control's LISTEN tries; a member's transmission started and ended
static __attribute__((noinline)) bool ls_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air)
{
	bool changed = false;
	// A member: the transmission once its ACK has gone, ended after its seconds
	if (ls.m_due && eng.out_len == 0 && !eng.sending) {
		ls.m_due = false;
#if CONFIG_DMR
		radio_req_dmr_target(ls.m_to, true);
		ls.m_on = true;
		ls.m_left_ms = (uint32_t)ls.m_secs * 1000u;
		ls.m_next = now;
#endif
		changed = true;
	}
	if (ls.m_on && (int32_t)(now - ls.m_next) >= 0) {
#if CONFIG_DMR
		if (ls.m_left_ms == 0) {
			ls.m_on = false;	// the last over has ended by itself (its hold's time-out)
			radio_req_dmr_target_clear();
		} else {
			uint32_t over = ls.m_left_ms < INPUT_INJECT_MAX_MS ? ls.m_left_ms : INPUT_INJECT_MAX_MS;
			if (input_inject_ptt(true, over) == INPUT_INJ_OK) {
				ls.m_left_ms -= over;
				ls.m_next = now + over + LS_GAP_MS;
			} else {
				ls.m_next = now + LS_GAP_MS;	// a key still held: a moment later
			}
		}
#else
		ls.m_on = false;
#endif
		changed = true;
	}
	if (n->rank == 0 || ls.state != UI_LS_ASKING)
		return changed;
	if (ls.waiting && (int32_t)(now - ls.due) >= 0) {
		ls.waiting = false;
		if (ls.tries >= LS_TRIES) {
			ls.state = UI_LS_NO_ANSWER;
			return true;
		}
		ls.send = true;
	}
	if (!ls.send || !air || eng.out_len != 0 || eng.sending || !msgnum_ready())
		return changed;
	ls.send = false;
	if (!pair_fresh(ls.id)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, ls.id, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = ls.id;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok) {
		ls.state = UI_LS_NO_ANSWER;
		return true;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->on = ls.secs;
	otar_addr_t a = { v->dmr.own_id, ls.id };
	out_set(ls.id, false, otar_listen_build(eng.out, &a, eng.kmac, m));
	ls.num = m->msgnum;
	crypto_wipe(m, sizeof *m);
	ls.tries++;
	ls.waiting = true;
	ls.due = now + ACK_WAIT_MS;
	return true;
}

// The net control: the member's ACK of its LISTEN. True: it was
static __attribute__((noinline)) bool ls_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					     const otar_net_t *n, uint32_t now)
{
	if (ls.state != UI_LS_ASKING || src != ls.id)
		return false;
	uint8_t k[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	otar_addr_t a = { src, v->dmr.own_id };
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->type == OTAR_ACK && m->echo == ls.num;
	crypto_wipe(k, sizeof k);
	if (!ok)
		return false;
	ls.waiting = false;
	ls.state = m->result == OTAR_ACK_STORED ? UI_LS_ON : UI_LS_REFUSED;
	crypto_wipe(m, sizeof *m);
	return true;
}

// A member: LISTEN from a net control on the roster, fresh
static __attribute__((noinline)) void on_listen(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!otar_roster_find(src, &nc) || nc.rank == 0 || (nc.flags & OTAR_M_REVOKED) ||
	    (n->rank != 0 && nc.rank >= n->rank))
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
	uint8_t secs = m->on;
	bool may = !radio_silent() && !ui_svc_net_stunned() && !ls.m_on;
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = may ? OTAR_ACK_STORED : OTAR_ACK_REFUSED;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	if (eng.out_len != 0 || radio_silent())
		return;		// silent: nothing goes out (the net control shows no answer)
	out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
	crypto_wipe(m, sizeof *m);
	if (!may)
		return;
	ls.m_to = src;
	ls.m_secs = secs;
	ls.m_due = true;	// once the ACK has gone (ls_step)
}

#endif
