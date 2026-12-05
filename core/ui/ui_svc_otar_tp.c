// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Two-person rule (docs/spec/otar.md 51): the actions that can't be undone, Sanitize of one radio and Sanitize or
// Zeroize the net, need a second net control's yes when the net has one. Part of ui_svc_otar.c, which #includes this
// file at its end, so it shares the engine's state and helpers; compiled on its own it is empty.
//   the asker   its action, taken (Hold OK) while another net control is on the roster, asks that one first (CONSENT,
//               TP_TRIES, TP_ACK_MS each until it says it has the question: ACK HELD; then TP_KEEP_MS for its user):
//               its ACK STORED is a yes, kept TP_KEEP_MS, in which the same action taken again goes; REFUSED a no;
//               nothing an end ("No answer")
//   the other   CONSENT from a net control of a better rank: ACK HELD at once, said (UI_EV_NET_TP_ASK), rows on its
//               Net screen; its user's Agree (Hold OK) or Refuse is the second ACK. The same question again (a try
//               whose HELD was lost): HELD again, not asked twice. Unanswered for TP_KEEP_MS: nothing more is sent
//   On the bench (2026-12-05) the asker tried three times in 90 s and gave up while the other's user was reading
//   the third copy of the question: hence HELD
#ifdef UI_SVC_OTAR_PART

_Static_assert((int)UI_TPA_SANITIZE == (int)OTAR_TP_SANITIZE && (int)UI_TPA_SANITIZE_NET == (int)OTAR_TP_SANITIZE_NET &&
	       (int)UI_TPA_ZEROIZE_NET == (int)OTAR_TP_ZEROIZE_NET, "the UI's action numbers are the message's");

#define TP_TRIES	3u
#define TP_ACK_MS	30000u		// the backup's answer, a person's: the request is said, then read
#define TP_KEEP_MS	120000u		// a yes, and a question, live this long

static struct {
	// The asker
	uint8_t st;			// UI_TP_*
	uint8_t action;			// OTAR_TP_*
	uint8_t tries;
	bool send, waiting;
	uint32_t target, to, num, due, until;
	// The other: a question waiting for this radio's user
	bool asked;
	uint8_t q_action;
	uint32_t q_from, q_target, q_echo, q_at;
} tp;

// The best-ranked other net control on the roster, not revoked (0: none)
typedef struct {
	uint32_t own, best;
	uint8_t rank;
} tp_find_t;
static bool tp_find_fn(const otar_member_t *m, void *ctx)
{
	tp_find_t *f = ctx;
	if (m->id != f->own && m->rank != 0 && !(m->flags & OTAR_M_REVOKED) && (f->best == 0 || m->rank < f->rank)) {
		f->best = m->id;
		f->rank = m->rank;
	}
	return true;
}
static __attribute__((noinline)) uint32_t tp_other(uint32_t own)
{
	tp_find_t f = { own, 0, 0 };
	(void)otar_roster_each(tp_find_fn, &f);
	return f.best;
}

// An action that can't be undone: UI_NET_OK to go now; UI_NET_ASKING while the other net control is asked
static uint8_t tp_gate(const radio_view_t *v, uint8_t action, uint32_t target)
{
	uint32_t now = hal_millis();
	if (tp.st == UI_TP_AGREED && tp.action == action && tp.target == target && (int32_t)(now - tp.until) < 0) {
		tp.st = UI_TP_NONE;	// a yes is for one action
		return UI_NET_OK;
	}
	if (tp.st == UI_TP_ASKING)
		return UI_NET_ASKING;
	uint32_t other = tp_other(v->dmr.own_id);
	if (other == 0)
		return UI_NET_OK;	// a net with one net control: the rule can't apply (said in the spec)
	memset(&tp, 0, offsetof(__typeof__(tp), asked));
	tp.st = UI_TP_ASKING;
	tp.action = action;
	tp.target = target;
	tp.to = other;
	tp.send = true;
	tp.due = now;
	nl_add(UI_NL_TP_ASK, other, action);
	return UI_NET_ASKING;
}

static void tp_end(uint8_t st, uint32_t now)
{
	tp.st = st;
	tp.send = tp.waiting = false;
	tp.until = now + TP_KEEP_MS;
	nl_add(st == UI_TP_AGREED ? UI_NL_TP_YES : st == UI_TP_REFUSED ? UI_NL_TP_NO : UI_NL_TP_NONE, tp.to, tp.action);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_TP;
	ev.ok = st == UI_TP_AGREED;
	ev.index = st;
	ev.id = tp.to;
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(tp.to, nm);
	memcpy(ev.name, nm, sizeof nm < sizeof ev.name ? sizeof nm : sizeof ev.name - 1u);
	(void)ui_notify(&ev);
}

// The asker, once per tick with the air free: a CONSENT sent, or its answer given up
static __attribute__((noinline)) bool tp_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air)
{
	if (tp.st == UI_TP_AGREED && (int32_t)(now - tp.until) >= 0)
		tp.st = UI_TP_NONE;	// a yes not used in time
	if (tp.asked && (uint32_t)(now - tp.q_at) >= TP_KEEP_MS)
		tp.asked = false;	// a question left: no answer goes
	if (tp.st != UI_TP_ASKING)
		return false;
	if (tp.waiting && (int32_t)(now - tp.due) >= 0) {
		tp.waiting = false;
		if (tp.tries >= TP_TRIES) {
			tp_end(UI_TP_NO_ANSWER, now);
			return true;
		}
		tp.send = true;
	}
	if (!tp.send || !air || eng.out_len != 0 || eng.sending || !msgnum_ready())
		return false;
	tp.send = false;
	if (!pair_fresh(tp.to)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, tp.to, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = tp.to;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok) {
		tp_end(UI_TP_NO_ANSWER, now);
		return true;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->on = tp.action;
	m->target = tp.target;
	otar_addr_t a = { v->dmr.own_id, tp.to };
	out_set(tp.to, false, otar_consent_build(eng.out, &a, eng.kmac, m));
	tp.num = m->msgnum;
	tp.tries++;
	tp.waiting = true;
	tp.due = now + TP_ACK_MS;
	return true;
}

// The asker: the other net control's ACK. True: it was the CONSENT's (taken)
static __attribute__((noinline)) bool tp_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					     const otar_net_t *n, uint32_t now)
{
	if (tp.st != UI_TP_ASKING || !tp.waiting || src != tp.to)
		return false;
	uint8_t k[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	otar_addr_t a = { src, v->dmr.own_id };
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->type == OTAR_ACK && m->ckr == 0 && m->echo == tp.num;
	crypto_wipe(k, sizeof k);
	if (!ok)
		return false;
	if (m->result == OTAR_ACK_MSGNUM) {
		if (msgnum_skip(m->keyset) && tp.tries > 0)
			tp.tries--;
		tp.due = now;	// sent again at once
		return true;
	}
	if (m->result == OTAR_ACK_HELD) {
		// It has the question and asks its user: no more tries, its user's time to answer
		tp.tries = TP_TRIES;
		tp.due = now + TP_KEEP_MS;
		return true;
	}
	tp_end(m->result == OTAR_ACK_STORED ? UI_TP_AGREED : UI_TP_REFUSED, now);
	return true;
}

// The other net control: CONSENT from a better-ranked net control on the roster, fresh. Held for this radio's user
static __attribute__((noinline)) void tp_on_consent(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						    const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (n->rank == 0 || !otar_roster_find(src, &nc) || nc.rank == 0 || nc.rank >= n->rank ||
	    (nc.flags & OTAR_M_REVOKED))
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
	// Said held at once: the asker stops trying and waits for this radio's user
	bool again = tp.asked && tp.q_from == src && tp.q_action == m->on && tp.q_target == m->target;
	uint32_t echo = m->msgnum;
	uint8_t action = m->on;
	uint32_t target = m->target;
	if (eng.out_len == 0) {
		memset(m, 0, sizeof *m);
		m->net_id = n->net_id;
		m->rank = n->rank;
		m->result = OTAR_ACK_HELD;
		m->echo = echo;
		m->msgnum = next_msgnum(now);
		otar_addr_t back = { v->dmr.own_id, src };
		out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
	}
	tp.q_echo = echo;	// the answer echoes the latest try
	if (again)
		return;
	m->on = action;
	m->target = target;
	tp.asked = true;
	tp.q_from = src;
	tp.q_action = m->on;
	tp.q_target = m->target;
	tp.q_at = now;
	nl_add(UI_NL_TP_ASKED, src, m->on);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_TP_ASK;
	ev.id = src;
	ev.index = m->on;
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(m->target != 0 ? m->target : src, nm);
	memcpy(ev.name, nm, sizeof nm < sizeof ev.name ? sizeof nm : sizeof ev.name - 1u);
	(void)ui_notify(&ev);
}

bool ui_svc_net_tp_question(ui_tp_view_t *q)
{
	memset(q, 0, sizeof *q);
	if (!tp.asked)
		return false;
	q->from = tp.q_from;
	q->target = tp.q_target;
	q->action = tp.q_action;
	return true;
}

// This radio's user answered the question: the ACK goes (UI_NET_BUSY: the air or the answer's slot is taken)
uint8_t ui_svc_net_tp_answer(const radio_view_t *v, bool yes)
{
	if (!tp.asked)
		return UI_NET_NO_MEMBER;
	if (eng.out_len != 0 || eng.sending || !msgnum_ready())
		return UI_NET_BUSY;
	otar_net_t n;
	net_read(&n);
	uint32_t now = hal_millis();
	uint32_t src = tp.q_from;
	if (!pair_fresh(src)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, src, n.net_id, eng.ukek, eng.kmac);
		eng.pair_id = src;
		eng.pair_serial = codeplug_kv_serial();
	}
	bool ok = eng.pair_ok;
	if (ok) {
		otar_msg_t *m = &eng.ros_m;
		memset(m, 0, sizeof *m);
		m->net_id = n.net_id;
		m->rank = n.rank;
		m->result = yes ? OTAR_ACK_STORED : OTAR_ACK_REFUSED;
		m->echo = tp.q_echo;
		m->msgnum = next_msgnum(now);
		otar_addr_t back = { v->dmr.own_id, src };
		out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
	}
	crypto_wipe(&n, sizeof n);
	if (!ok)
		return UI_NET_NO_MEMBER;
	nl_add(yes ? UI_NL_TP_AGREE : UI_NL_TP_REFUSE, src, tp.q_action);
	tp.asked = false;
	return UI_NET_OK;
}

void ui_svc_net_tp_view(ui_tp_view_t *s)
{
	memset(s, 0, sizeof *s);
	s->state = tp.st;
	s->from = tp.to;
	s->target = tp.target;
	s->action = tp.action;
}

#endif
