// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key pair rotation (docs/spec/otar.md 56): a member's X25519 key pair changed every KP_ROTATE_MS of running (and on
// demand), so a radio captured later can't open what was sent to it before. Part of ui_svc_otar.c, which #includes this
// file at its end, so it shares the engine's state and helpers; compiled on its own it is empty.
//   a member         a new key pair made in RAM; its public key sent to the authority (KEYPAIR) under the pair keys
//                    of the old one, KP_TRIES; on the ACK STORED the new private key goes into the settings, the old
//                    one is gone (the ring's older copies scrubbed, as at Leave) and every key worked out from it
//                    forgotten. Not answered: the old key pair stays, tried again KP_RETRY_MS later
//   the authority    KEYPAIR from a member on the roster, its MAC under the old pair keys, fresh: the member's entry
//                    takes the new public key and goes to the net (put_and_tell, as a rank does), then ACK STORED
//                    under the old keys. Busy (a rekey run, a roster write): no answer, the member tries again
#ifdef UI_SVC_OTAR_PART

#define KP_ROTATE_MS	(24u * 3600u * 1000u)
#define KP_RETRY_MS	(3600u * 1000u)
#define KP_TRIES	3u

static struct {
	bool on, waiting, asked;	// asked: by the user (Keys > New key pair), said when done
	bool want;			// waiting for the randomness pool (the receiver's noise wanted, pool_wanted)
	uint8_t tries;
	uint32_t to, num, due;
	uint32_t next;			// the next rotation by itself (hal_millis); 0: not set yet
	uint8_t priv[X25519_LEN], pub[X25519_LEN];
} kp;

static void kp_drop(void)
{
	crypto_wipe(kp.priv, sizeof kp.priv);
	crypto_wipe(kp.pub, sizeof kp.pub);
	kp.on = kp.waiting = false;
}

static void kp_said(uint8_t index)
{
	if (!kp.asked)
		return;
	kp.asked = false;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_KEYPAIR;
	ev.index = index;	// 1 in use, 2 no answer
	(void)ui_notify(&ev);
}

// A new key pair, now (the user) or by the schedule
static uint8_t kp_start(bool asked)
{
	otar_net_t n;
	net_read(&n);
	bool member = (n.flags & OTAR_NET_IN) && !(n.flags & OTAR_NET_REMOVED) && n.rank == 0 && has_key(&n);
	crypto_wipe(&n, sizeof n);
	if (!member)
		return UI_NET_NOT_MANAGED;
	if (kp.on || kp.want)
		return UI_NET_BUSY;
	if (entropy_bits() < ENTROPY_FULL) {
		kp.want = true;		// the receiver's noise gathered first (pool_wanted), then it starts by itself
		kp.asked = asked;
		return UI_NET_NO_KID;
	}
	entropy_take(kp.priv, sizeof kp.priv);
	x25519_public(kp.pub, kp.priv, &x_ws);
	kp.on = true;
	kp.asked = asked;
	kp.waiting = false;
	kp.tries = 0;
	kp.due = hal_millis();
	return UI_NET_OK;
}

uint8_t ui_svc_net_keypair_new(void) { return kp_start(true); }

static bool kp_wants(void) { return kp.want; }

// Once per tick: the schedule, and the member's KEYPAIR tries
static __attribute__((noinline)) bool kp_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air)
{
	if (n->rank != 0)
		return false;
	if (kp.next == 0)
		kp.next = now + KP_ROTATE_MS;
	if (kp.want && entropy_bits() >= ENTROPY_FULL) {
		kp.want = false;
		(void)kp_start(kp.asked);
	}
	if (!kp.on && (int32_t)(now - kp.next) >= 0) {
		kp.next = now + (kp_start(false) == UI_NET_OK ? KP_ROTATE_MS : KP_RETRY_MS);
	}
	if (!kp.on)
		return false;
	if (kp.waiting && (int32_t)(now - kp.due) >= 0) {
		kp.waiting = false;
		if (kp.tries >= KP_TRIES) {
			kp_drop();	// unanswered: the old key pair stays
			kp.next = now + KP_RETRY_MS;
			kp_said(2);
			return true;
		}
	}
	if (kp.waiting || !air || eng.out_len != 0 || eng.sending || !msgnum_ready() || radio_silent())
		return false;
	uint32_t to = authority();
	if (to == 0 || to == v->dmr.own_id) {
		kp_drop();
		return false;
	}
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	if (!pair_keys(v->dmr.own_id, to, n->net_id, ukek, kmac)) {	// the old key pair's
		kp_drop();
		return false;
	}
	crypto_wipe(ukek, sizeof ukek);
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	memcpy(m->rec, kp.pub, sizeof kp.pub);
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, otar_keypair_build(eng.out, &a, kmac, m));
	if (eng.out_len != 0)
		kp.num = m->msgnum;
	crypto_wipe(m, sizeof *m);
	crypto_wipe(kmac, sizeof kmac);
	kp.to = to;
	kp.tries++;
	kp.waiting = true;
	kp.due = now + ACK_WAIT_MS;
	return true;
}

// The member: the authority's ACK of its KEYPAIR. STORED: the new key pair in use. True: it was
static __attribute__((noinline)) bool kp_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					     const otar_net_t *n, uint32_t now)
{
	if (!kp.on || !kp.waiting || src != kp.to)
		return false;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	otar_addr_t a = { src, v->dmr.own_id };
	bool ok = pair_keys(v->dmr.own_id, src, n->net_id, ukek, kmac) && otar_open(msg, len, &a, NULL, kmac, m) &&
		  m->type == OTAR_ACK && m->echo == kp.num;
	crypto_wipe(ukek, sizeof ukek);
	crypto_wipe(kmac, sizeof kmac);
	if (!ok)
		return false;
	bool stored = m->result == OTAR_ACK_STORED;
	crypto_wipe(m, sizeof *m);
	kp.waiting = false;
	if (!stored) {
		kp_drop();
		kp.next = now + KP_RETRY_MS;
		kp_said(2);
		return true;
	}
	// The new private key in the settings; the old one's copies in the ring scrubbed (as at Leave); every key worked
	// out from the old one forgotten (eng_scrub: the pair keys, the MAC keys kept per net control, the fingerprint)
	settings_t *st = settings_begin();
	memcpy(st->otar_net.priv, kp.priv, X25519_LEN);
	st->otar_net.flags |= OTAR_NET_SCRUB;
	settings_end(now);
	net.want_scrub = SCRUB_TRIES;
	net.scrub_at = now;
	if (!eng.tek_due)
		eng_scrub();
	else
		eng.pair_ok = false;
	kp_drop();
	kp.next = now + KP_ROTATE_MS;
	nl_add(UI_NL_KEYPAIR, src, 0);
	kp_said(1);
	return true;
}

// The authority: KEYPAIR from a member on the roster, under the old pair keys, fresh: its new public key stored and
// told to the net, then answered under the old keys
static __attribute__((noinline)) void on_keypair(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						 const otar_net_t *n, uint32_t now)
{
	otar_member_t e;
	if (authority() != v->dmr.own_id || !otar_roster_find(src, &e) || (e.flags & OTAR_M_REVOKED) || e.rank != 0 ||
	    net_busy() || eng.out_len != 0)
		return;		// busy: no answer, the member tries again
	uint8_t k[OTAR_KEY_LEN];
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = nc_kmac(v->dmr.own_id, src, n->net_id, false, now, k) && otar_open(msg, len, &a, NULL, k, m) &&
		  m->net_id == n->net_id && take_msgnum(src, m->msgnum, now) && !crypto_equal(m->rec, e.pub, X25519_LEN);
	if (!ok) {
		crypto_wipe(k, sizeof k);
		return;
	}
	memcpy(e.pub, m->rec, X25519_LEN);
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = OTAR_ACK_STORED;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	out_set(src, false, otar_ack_build(eng.out, &back, k, m));	// under the old keys: the member checks with them
	crypto_wipe(k, sizeof k);
	crypto_wipe(m, sizeof *m);
	put_and_tell(&e, false);	// stored, and the net told (its backups work out their pair keys from it)
	nl_add(UI_NL_KEYPAIR, src, 1);
}

#endif
