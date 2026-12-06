// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Secure emergency and duress (docs/spec/otar.md 54). Part of ui_svc_otar.c, which #includes this file at its end, so
// it shares the engine's state and helpers; compiled on its own it is empty.
//   a member      the emergency key (as the clear DMR emergency, which still goes) also sends EMERGENCY to its net
//                 control under the pair's keys with its fix, every EM_GAP_MS until an ACK, at most EM_TRIES; its
//                 cancel the same way. The duress PIN (ui_svc_keypin) sends it silent: nothing on this radio says so,
//                 and with Zeroize the net's keys are erased quietly (as key expiry does) first
//   a net control EMERGENCY from a member on the roster, fresh: ACK STORED, the alarm (held) with where it is from
//                 here, logged; a cancel ends it
#ifdef UI_SVC_OTAR_PART

#define EM_TRIES	30u
#define EM_GAP_MS	10000u

static struct {
	bool on;		// an EMERGENCY (or its cancel) going out until answered
	uint8_t flags;		// OTAR_EM_*
	uint8_t tries;
	uint32_t to, num, due;
	bool told;		// the net control answered (the member's screen says so once)
	// The net control: the last alarm, so a member's next tries of the same one aren't alarms of their own
	uint32_t a_src, a_at;
	uint8_t a_flags;
} em;

#define EM_SAME_MS	120000u		// the same member's same emergency again within this: not said again

// The net control: member src's emergency (or its cancel), said and logged. Its own frame (the event, the text)
static __attribute__((noinline)) void em_alarm(uint32_t src, uint8_t flags, int32_t lat, int32_t lon, uint32_t now)
{
	flags &= (uint8_t)(OTAR_EM_SILENT | OTAR_EM_CANCEL | OTAR_EM_FIX);
	if (src == em.a_src && (flags & ~OTAR_EM_FIX) == (em.a_flags & ~OTAR_EM_FIX) && em.a_at != 0 &&
	    (uint32_t)(now - em.a_at) < EM_SAME_MS)
		return;
	em.a_src = src;
	em.a_flags = flags;
	em.a_at = now != 0 ? now : 1u;
	nl_add(UI_NL_EMERG, src, flags);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_EMERG;
	ev.id = src;
	ev.index = (flags & OTAR_EM_CANCEL) ? 2u : (flags & OTAR_EM_SILENT) ? 1u : 0u;
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(src, nm);
	memcpy(ev.name, nm, sizeof nm < sizeof ev.name ? sizeof nm : sizeof ev.name - 1u);
#if CONFIG_POSITION
	position_fix_t f;
	if ((flags & OTAR_EM_FIX) && position_fix(&f, now) != POSITION_SRC_NONE) {
		uint32_t d;
		uint16_t brg;
		dmr_gps_range(f.lat, f.lon, lat, lon, &d, &brg);
		ev.ms = d + 1u;			// from here to it (0: unknown); the banner words it
		ev.ok = true;
		ev.text[0] = (char)(brg >> 8);
		ev.text[1] = (char)brg;
	}
#else
	(void)lat;
	(void)lon;
#endif
	(void)ui_notify(&ev);
}

// The member side starts: on (cancel false) or its cancel; silent from the duress PIN
static void em_start(bool cancel, bool silent)
{
	em.on = true;
	em.flags = (uint8_t)((cancel ? OTAR_EM_CANCEL : 0u) | (silent ? OTAR_EM_SILENT : 0u));
	em.tries = 0;
	em.told = false;
	em.due = hal_millis();
}

bool ui_svc_net_emergency(bool on)
{
	otar_net_t n;
	net_read(&n);
	bool in = (n.flags & OTAR_NET_IN) && !(n.flags & OTAR_NET_REMOVED);
	crypto_wipe(&n, sizeof n);
	if (!in)
		return false;
	em_start(!on, false);
	return true;
}

// The duress PIN was typed (ui_svc_keypin_try): a silent emergency, and with wipe the net's keys erased quietly
void ui_svc_net_duress(bool wipe)
{
	otar_net_t n;
	net_read(&n);
	bool in = (n.flags & OTAR_NET_IN) && !(n.flags & OTAR_NET_REMOVED);
	crypto_wipe(&n, sizeof n);
	if (!in)
		return;
	em_start(false, true);
	if (wipe) {
		radio_req_otar(RADIO_OTAR_FORGET, 0);	// as key expiry erases them (46): the radio otherwise as it was
		eng_scrub();
	}
}

// Once per tick: the member's EMERGENCY, a try every EM_GAP_MS (radio silence or not: its user started it)
static __attribute__((noinline)) bool em_step(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if (!em.on || (int32_t)(now - em.due) < 0 || eng.out_len != 0 || eng.sending || !msgnum_ready())
		return false;
	if (em.tries >= EM_TRIES) {
		em.on = false;	// unanswered: the clear DMR emergency (when it went) is all there is
		return true;
	}
	uint32_t to = authority();
	if (to == 0 || to == v->dmr.own_id) {
		em.on = false;	// the net control itself: nobody to tell
		return false;
	}
	if (!pair_fresh(to)) {
		eng.pair_ok = pair_keys(v->dmr.own_id, to, n->net_id, eng.ukek, eng.kmac);
		eng.pair_id = to;
		eng.pair_serial = codeplug_kv_serial();
	}
	if (!eng.pair_ok)
		return false;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->on = em.flags;
#if CONFIG_POSITION
	position_fix_t f;
	if (position_fix(&f, now) != POSITION_SRC_NONE) {
		m->on |= OTAR_EM_FIX;
		m->lat = f.lat;
		m->lon = f.lon;
	}
#endif
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, otar_emergency_build(eng.out, &a, eng.kmac, m));
	if (eng.out_len != 0)
		em.num = m->msgnum;	// the answer echoes this try
	crypto_wipe(m, sizeof *m);
	em.to = to;
	em.tries++;
	em.due = now + EM_GAP_MS;
	return true;
}

// The member: the net control's ACK of its EMERGENCY. True: it was (taken)
static __attribute__((noinline)) bool em_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					     const otar_net_t *n, uint32_t now)
{
	if (!em.on || src != em.to)
		return false;
	uint8_t k[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	otar_addr_t a = { src, v->dmr.own_id };
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->type == OTAR_ACK && m->echo == em.num;
	crypto_wipe(k, sizeof k);
	if (!ok)
		return false;
	em.on = false;
	if (!(em.flags & (OTAR_EM_SILENT | OTAR_EM_CANCEL))) {
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_NET_EMERG;
		ev.id = src;
		ev.index = 3;	// the net control has it
		(void)ui_notify(&ev);
	}
	return true;
}

// The net control: EMERGENCY from a member on the roster, fresh: answered, the alarm
static __attribute__((noinline)) void on_emergency(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	otar_member_t e;
	if (!otar_roster_find(src, &e) || (e.flags & OTAR_M_REVOKED))
		return;
	uint8_t k[OTAR_KEY_LEN];
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->net_id == n->net_id && take_msgnum(src, m->msgnum, now);
	if (!ok) {
		crypto_wipe(k, sizeof k);
		return;
	}
	uint8_t flags = m->on;
	int32_t lat = m->lat, lon = m->lon;
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = OTAR_ACK_STORED;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	if (eng.out_len == 0)
		out_set(src, false, otar_ack_build(eng.out, &back, k, m));	// none free: the next try is answered
	crypto_wipe(k, sizeof k);
	crypto_wipe(m, sizeof *m);
	em_alarm(src, flags, lat, lon, now);
}

#endif
