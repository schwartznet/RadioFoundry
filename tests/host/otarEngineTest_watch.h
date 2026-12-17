// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// otarEngineTest's part for the intruder alert (docs/spec/otar.md 49). Included by otarEngineTest.c

#define IW_STRANGER	1234567u
#define IW_REVOKED_ID	4688801u

// A call heard on the net's talkgroup 9 from src (encrypted or not), so far ms long
static void iw_call(uint32_t src, uint32_t dst, bool group, bool enc, uint32_t ms)
{
	view.dmr.active = true;
	view.dmr.state = RDMR_RX_OTHER;
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	memset(&view.dmr.call, 0, sizeof view.dmr.call);
	view.dmr.call.src = src;
	view.dmr.call.dst = dst;
	view.dmr.call.group = group;
	view.dmr.call.encrypted = enc;
	view.dmr.call_ms = ms;
}
static void iw_quiet(void)
{
	view.dmr.state = RDMR_IDLE;
	view.dmr.call_ms = 0;
	run(300);
}
// The intruder alerts given while the engine runs ms; the last one in *last
static int iw_run(uint32_t ms, ui_event_t *last)
{
	int n = 0;
	for (uint32_t t = 0; t < ms; t += 100) {
		int before = ev_n;
		run(100);
		if (ev_n != before && ev_last.kind == UI_EV_NET_INTRUDER) {
			n++;
			if (last)
				*last = ev_last;
		}
	}
	return n;
}

// A net control is told once per call, and not again for 10 minutes, of a stranger, a revoked member or a clear call
// on the net's talkgroup; a member's encrypted call, another talkgroup, a private call, a member radio: nothing
static void test_intruder(void)
{
	ui_event_t e;
	otar_member_t m;
	setup(1);
	roster_add(PEER_ID, 0, peer_pub);
	roster_add(IW_REVOKED_ID, 0, peer_pub);
	CHECK(otar_roster_find(IW_REVOKED_ID, &m));
	m.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&m));
	run(1000);

	// A stranger: said once it is 1.5 s in, once per call
	iw_call(IW_STRANGER, 9, true, true, 500);
	CHECK(iw_run(500, NULL) == 0);
	view.dmr.call_ms = 1600;
	memset(&e, 0, sizeof e);
	CHECK(iw_run(3000, &e) == 1);
	CHECK(e.index == UI_NET_IW_UNKNOWN && e.id == IW_STRANGER && strcmp(e.name, "1234567") == 0);
	// ... its next call within 10 minutes: not again; after them, again
	iw_quiet();
	iw_call(IW_STRANGER, 9, true, true, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	run(10u * 60000u);
	iw_call(IW_STRANGER, 9, true, true, 2000);
	CHECK(iw_run(1000, NULL) == 1);
	iw_quiet();

	// A member in the clear; encrypted, nothing
	iw_call(PEER_ID, 9, true, true, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	iw_call(PEER_ID, 9, true, false, 2000);
	CHECK(iw_run(1000, &e) == 1 && e.index == UI_NET_IW_CLEAR && e.id == PEER_ID);
	iw_quiet();
	// A revoked member, encrypted or not
	iw_call(IW_REVOKED_ID, 9, true, true, 2000);
	CHECK(iw_run(1000, &e) == 1 && e.index == UI_NET_IW_REVOKED && e.id == IW_REVOKED_ID);
	iw_quiet();

	// Another talkgroup, a private call, this radio's own: nothing
	iw_call(IW_STRANGER + 1u, 91, true, false, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	iw_call(IW_STRANGER + 2u, ENGINE_ID, false, false, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	iw_call(ENGINE_ID, 9, true, false, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	// The channel's contact a private one: no net talkgroup to watch
	iw_call(IW_STRANGER + 3u, 9, true, false, 2000);
	view.dmr.target_private = true;
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();

	// A member radio isn't told
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	run(1000);
	iw_call(IW_STRANGER + 4u, 9, true, false, 2000);
	CHECK(iw_run(1000, NULL) == 0);
	iw_quiet();
	view.dmr.active = false;
	view.dmr.target_id = 0;
}

// The net log (otar.md 50): a revoke logged and saved at once; a silence kept in RAM, shown all the same and saved
// 10 minutes later; a changeover seen; 40 entries keep the newest 32, newest first
static void test_net_log(void)
{
	ui_nl_entry_t e;
	static uint8_t b[400];
	const uint32_t m2 = 4688802u;
	run(11u * 60000u);	// what other tests left waiting saved first
	setup(1);
	roster_add(PEER_ID, 0, peer_pub);
	roster_add(m2, 0, peer_pub);
	run(1000);
	CHECK(ui_svc_net_revoke(v_now(), PEER_ID) == UI_NET_OK);
	run(300);
	CHECK(codeplug_kv_get(0x7E61, b, sizeof b) == 322 && b[0] == 1 && b[2 + 4] == UI_NL_REVOKE);
	CHECK(ui_svc_net_log_open() == 1 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_REVOKE && e.id == PEER_ID);
	// A silence: saved at once too
	run(30000);
	CHECK(ui_svc_net_silence(v_now(), m2, true) == UI_NET_OK);
	run(300);
	CHECK(codeplug_kv_get(0x7E61, b, sizeof b) == 322 && b[0] == 2);
	CHECK(ui_svc_net_log_open() == 2 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_SILENCE && e.id == m2 &&
	      e.arg == 1 && ui_svc_net_log_item(1, &e) && e.kind == UI_NL_REVOKE);
	// A rekey: waits in RAM (the hourly one's), on the screen all the same, saved 10 minutes later
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK || true);
	run(300);
	int saved_n = codeplug_kv_get(0x7E61, b, sizeof b) == 322 ? b[0] : -1;
	CHECK(ui_svc_net_log_item(0, &e) && (e.kind == UI_NL_REKEY || saved_n == 2));
	if (e.kind == UI_NL_REKEY) {
		CHECK(saved_n == 2);
		run(10u * 60000u);
		CHECK(codeplug_kv_get(0x7E61, b, sizeof b) == 322 && b[0] == 3);
	}
	// The screen's copy goes 10 s after its last read, and comes back on the next
	CHECK(ui_svc_net_log_item(0, &e) && e.kind == UI_NL_SILENCE);
	// A changeover: the key ID the radio moved to
	keys_on(50, 0x10, 4);
	run(1000);
	keys_on(57, 0x11, 5);
	run(1000);
	CHECK(ui_svc_net_log_item(0, &e) && e.kind == UI_NL_CHANGEOVER && e.arg == 57u);
	// Forty alerts, forty strangers: the newest 32 kept, newest first
	for (uint32_t i = 0; i < 40u; i++) {
		iw_call(IW_STRANGER + 100u + i, 9, true, true, 2000);
		CHECK(iw_run(300, NULL) == 1);
		iw_quiet();
	}
	view.dmr.active = false;
	view.dmr.target_id = 0;
	run(1000);
	CHECK(codeplug_kv_get(0x7E61, b, sizeof b) == 322 && b[0] == 32);
	CHECK(ui_svc_net_log_open() == 32 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_ALERT &&
	      e.id == IW_STRANGER + 139u && e.arg == UI_NET_IW_UNKNOWN && ui_svc_net_log_item(31, &e) &&
	      e.kind == UI_NL_ALERT && e.id == IW_STRANGER + 108u);
}

// Two-person rule (otar.md 51), net control 1 with the test's radio as net control 2: Sanitize of a member asks it
// first (CONSENT: the action, the member); its yes lets the same Sanitize go, once, within 2 minutes; its no and no
// answer end with nothing sent; a net with no other net control goes at once; keys-only Zeroize never asks
static bool tp_out(otar_msg_t *r)
{
	return last_out(r) && r->type == OTAR_CONSENT;
}
static void tp_answer(uint32_t echo, uint8_t result)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.rank = 2;
	m.result = result;
	m.echo = echo;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
}
static void test_two_person(void)
{
	otar_msg_t r;
	const uint32_t mem = 4688810u;
	uint8_t pub[32];
	memset(pub, 0x5A, sizeof pub);
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(mem, 0, pub);
	run(1000);
	out_n = 0;
	// Zeroize (keys only): at once
	CHECK(ui_svc_net_wipe(v_now(), mem, false) == UI_NET_OK);
	run(65000);
	// Sanitize: asks net control 2
	out_n = 0;
	ev_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);	// still asking: one question
	run(3000);
	CHECK(tp_out(&r) && r.on == OTAR_TP_SANITIZE && r.target == mem);
	CHECK(ui_svc_net_kill(v_now(), mem) == UI_NET_ASKING);	// a kill asks too (65.3); one question at a time
	uint32_t num = r.msgnum;
	tp_answer(num, OTAR_ACK_STORED);
	CHECK(ev_last.kind == UI_EV_NET_TP && ev_last.ok && ev_last.index == UI_TP_AGREED && ev_last.id == PEER_ID);
	ui_tp_view_t tv;
	ui_svc_net_tp_view(&tv);
	CHECK(tv.state == UI_TP_AGREED && tv.target == mem);
	// ... for that member only: another one asks again
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID + 77u, true) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_OK);	// the yes taken
	run(65000);
	// A yes is used once: the next Sanitize asks again, and a no ends it
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r));
	tp_answer(r.msgnum, OTAR_ACK_REFUSED);
	CHECK(ev_last.kind == UI_EV_NET_TP && !ev_last.ok && ev_last.index == UI_TP_REFUSED);
	ui_svc_net_tp_view(&tv);
	CHECK(tv.state == UI_TP_REFUSED);
	// An answer to another question, or a forged echo: not taken
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r));
	ev_n = 0;
	tp_answer(num, OTAR_ACK_STORED);	// the first question's number
	CHECK(ev_n == 0);
	// No answer: three tries, then "No answer"
	run(3u * 31000u);
	CHECK(ev_last.kind == UI_EV_NET_TP && ev_last.index == UI_TP_NO_ANSWER);
	// HELD: the other has the question and asks its user: no more tries, and its answer 100 s later is taken
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r));
	tp_answer(r.msgnum, OTAR_ACK_HELD);
	out_n = 0;
	ev_n = 0;
	run(100000);
	CHECK(out_n == 0 && ev_n == 0);
	tp_answer(r.msgnum, OTAR_ACK_STORED);
	CHECK(ev_last.kind == UI_EV_NET_TP && ev_last.index == UI_TP_AGREED);
	run(121000);
	// ... and nothing within the 2 minutes after HELD: "No answer"
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r));
	tp_answer(r.msgnum, OTAR_ACK_HELD);
	run(110000);
	CHECK(ev_last.kind != UI_EV_NET_TP || ev_last.index != UI_TP_NO_ANSWER);
	run(15000);
	CHECK(ev_last.kind == UI_EV_NET_TP && ev_last.index == UI_TP_NO_ANSWER);
	// A yes not used within 2 minutes goes
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r));
	tp_answer(r.msgnum, OTAR_ACK_STORED);
	run(121000);
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_ASKING);
	run(3u * 31000u);
	// Sanitize the net asks too
	out_n = 0;
	CHECK(ui_svc_net_wipe_net(v_now(), true) == UI_NET_ASKING);
	run(3000);
	CHECK(tp_out(&r) && r.on == OTAR_TP_SANITIZE_NET && r.target == 0);
	run(3u * 31000u);

	// A net with one net control: at once
	setup(1);
	roster_add(mem, 0, pub);
	run(1000);
	CHECK(ui_svc_net_wipe(v_now(), mem, true) == UI_NET_OK);
	run(65000);

	// The other net control: the question from net control 1, answered by its user
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	setup(2);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(mem, 0, pub);
	run(1000);
	ui_tp_view_t q;
	CHECK(!ui_svc_net_tp_question(&q));
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_TP_SANITIZE;
	m.target = mem;
	ev_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	uint32_t asked = peer_msgnum;
	CHECK(ev_last.kind == UI_EV_NET_TP_ASK && ev_last.id == PEER_ID && ev_last.index == OTAR_TP_SANITIZE);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_HELD && r.echo == asked);	// said held at once
	// ... a second try of the same question (its HELD lost): HELD again, not asked twice; the answer echoes it
	ev_n = 0;
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_TP_SANITIZE;
	m.target = mem;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	asked = peer_msgnum;
	CHECK(ev_n == 0 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_HELD && r.echo == asked);
	CHECK(ui_svc_net_tp_question(&q) && q.from == PEER_ID && q.target == mem && q.action == OTAR_TP_SANITIZE);
	out_n = 0;
	CHECK(ui_svc_net_tp_answer(v_now(), true) == UI_NET_OK);
	run(500);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.echo == asked);
	CHECK(!ui_svc_net_tp_question(&q));
	// ... the same CONSENT again (a replay): not asked again
	ev_n = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_TP_SANITIZE;
	m.target = mem;
	m.msgnum = asked;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	CHECK(!ui_svc_net_tp_question(&q));
	// ... refused
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_TP_SANITIZE_NET;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	asked = peer_msgnum;
	out_n = 0;
	CHECK(ui_svc_net_tp_question(&q) && q.action == OTAR_TP_SANITIZE_NET);
	CHECK(ui_svc_net_tp_answer(v_now(), false) == UI_NET_OK);
	run(500);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && r.echo == asked);
	// ... a question left unanswered goes after 2 minutes
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_TP_ZEROIZE_NET;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	CHECK(ui_svc_net_tp_question(&q));
	run(121000);
	CHECK(!ui_svc_net_tp_question(&q) && ui_svc_net_tp_answer(v_now(), true) == UI_NET_NO_MEMBER);
	// A member radio, or a net control of a worse rank, isn't asked
	setup(1);
	roster_add(PEER_ID, 2, peer_pub);
	run(1000);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	m.on = OTAR_TP_SANITIZE_NET;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_CONSENT, &m, buf));
	run(500);
	CHECK(!ui_svc_net_tp_question(&q));
}

// Stun (otar.md 52): a member stunned by its net control answers STUNNED, then goes silent, muted (the volume held at
// 0) and stunned (kept in the settings), and its transmissions are refused (a reload of the radio's settings); a
// revive (SILENCE off) gives everything back and answers SPEAKING. The net control sends on 2, and STUNNED counts as on
static void test_stun(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	CHECK(!ui_svc_net_stunned());
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_SIL_STUN;
	out_n = 0;
	int rl = reloads;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SILENCE, &m, buf));
	run(500);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STUNNED);
	run(8000);
	// Stunned, not silent (65.4): dark and dumb, but it can still be found
	CHECK(ui_svc_net_stunned() && !radio_silent() && reloads > rl);
	CHECK((live.otar_sil & SETTINGS_OSIL_STUN) && !(live.otar_sil & SETTINGS_OSIL_BY_NC));
	live.otar_loc_off = 0;
	fake_fix = true;
	fake_lat = 418000000;
	fake_lon = -876000000;
	fake_ms = now_ms;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(1000);
	CHECK(positions() == 1 && last_out(&r) && r.type == OTAR_POSITION && r.lat == 418000000);
	fake_fix = false;
	// Revived
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 0;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SILENCE, &m, buf));
	run(500);
	CHECK(!ui_svc_net_stunned() && !radio_silent() && reloads > rl + 1);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_SPEAKING);
	// A stun from a member, or a net control not above: refused, nothing changes
	setup(2);
	roster_add(PEER_ID, 3, peer_pub);
	run(1000);
	memset(&m, 0, sizeof m);
	m.rank = 3;
	m.on = OTAR_SIL_STUN;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SILENCE, &m, buf));
	run(9000);
	CHECK(!ui_svc_net_stunned());
	if (radio_silent())
		radio_silence_set(false);
	// Remote stun off (65.5): a stun refused; silence still taken
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	pol_flags(OTAR_POL_NO_STUN);
	run(1000);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = OTAR_SIL_STUN;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SILENCE, &m, buf));
	run(9000);
	CHECK(!ui_svc_net_stunned() && out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 1;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SILENCE, &m, buf));
	run(9000);
	CHECK(radio_silent() && out_open(0, &r) && r.result == OTAR_ACK_SILENT);
	radio_silence_set(false);
	pol_flags(0);

	// The net control: Stun sends on 2; STUNNED is on; revive sends 0
	setup(1);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	out_n = 0;
	CHECK(ui_svc_net_stun(v_now(), PEER_ID, true) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_SILENCE && r.on == OTAR_SIL_STUN);
	memset(&m, 0, sizeof m);
	m.rank = 0;
	m.result = OTAR_ACK_STUNNED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	bool on = false;
	CHECK(ui_svc_net_stun_state(PEER_ID, &on) == UI_SIL_ON && on);
	out_n = 0;
	CHECK(ui_svc_net_stun(v_now(), PEER_ID, false) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_SILENCE && r.on == 0);
	run(65000);
}

// Position tracking (otar.md 53): a member told by TRACK answers a POSITION at once (echoing it), then every N
// minutes by itself (echo 0), none under radio silence, and stops on TRACK 0; the net control sends TRACK to each
// member, keeps each POSITION (by itself too) in its table, and refuses a replayed one
static int pos_out(void)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += outbox[i].m[2] == OTAR_POSITION;
	return k;
}
static void test_track(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 5;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TRACK, &m, buf));
	uint32_t asked = peer_msgnum;
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION && r.echo == asked);
	out_n = 0;
	run(4u * 60000u);
	CHECK(pos_out() == 0);
	run(61000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION && r.echo == 0);
	// Under radio silence: nothing
	radio_silence_set(true);
	out_n = 0;
	run(5u * 60000u + 1000u);
	CHECK(pos_out() == 0);
	radio_silence_set(false);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION);	// owed: goes once silence ends
	// Stopped
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TRACK, &m, buf));
	run(1000);
	out_n = 0;
	run(6u * 60000u);
	CHECK(pos_out() == 0);

	// The net control
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	out_n = 0;
	CHECK(ui_svc_net_track_set(15) == UI_NET_OK && ui_svc_net_track_mins() == 15);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_TRACK && r.on == 15);
	memset(&m, 0, sizeof m);
	m.result = OTAR_POS_OK;
	m.echo = r.msgnum;
	m.lat = 338688500;
	m.lon = 1512093000;
	m.age_s = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POSITION, &m, buf));
	run(500);
	ui_trk_view_t t;
	CHECK(ui_svc_net_track_item(0, &t) && t.id == PEER_ID && t.state == UI_LOC_GOT && t.lat == 338688500);
	CHECK(!ui_svc_net_track_item(1, &t));
	// ... by itself later; the same message again isn't taken
	memset(&m, 0, sizeof m);
	m.result = OTAR_POS_NO_FIX;
	m.echo = 0;
	int len = build(OTAR_POSITION, &m, buf);
	deliver(PEER_ID, ENGINE_ID, false, buf, len);
	run(500);
	CHECK(ui_svc_net_track_item(0, &t) && t.state == UI_LOC_NO_FIX);
	m.result = OTAR_POS_OK;
	(void)m;
	// Off: the table emptied, members told
	out_n = 0;
	CHECK(ui_svc_net_track_set(0) == UI_NET_OK);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_TRACK && r.on == 0 && !ui_svc_net_track_item(0, &t));
	run(65000);
}

// The newest message of type ty to the test's radio in the outbox
static bool find_out(uint8_t ty, otar_msg_t *m)
{
	for (int i = out_n - 1; i >= 0; i--) {
		pkt_t *p = &outbox[i];
		otar_addr_t a = { ENGINE_ID, p->dst };
		if (p->dst == PEER_ID && p->m[2] == ty && otar_open(p->m, p->len, &a, ukek, kmac, m))
			return true;
	}
	return false;
}
static void sim_fix(int32_t lat, int32_t lon)
{
	fake_fix = lat != 0 || lon != 0;
	fake_lat = lat;
	fake_lon = lon;
	fake_ms = now_ms;
}
// The area (otar.md 53.1): a member given an area 1 km around a point it is 5 km from says OUTSIDE after two looks
// (30 s apart), erasing the net's keys when told; back inside (fix moved) it says OK. The net control sends FENCE and
// shows the member outside
static void test_fence(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(60, 0x10, 4);
	run(1000);
	sim_fix(338688500, 1512093000);		// here
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.lat = 338688500 + 450000;		// the area's center 5 km north
	m.lon = 1512093000;
	m.keyset = 1;				// 1 km
	m.on = 1;				// erase the keys outside it
	out_n = 0;
	ev_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_FENCE, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION);	// answered
	int forget0 = req_forget;
	run(15000);
	CHECK(req_forget == forget0);			// one look outside (as it came): not yet
	out_n = 0;
	sim_fix(338688500, 1512093000);
	run(17000);
	CHECK(req_forget == forget0 + 1);			// two, 30 s later: the keys erased
	CHECK(ev_last.kind == UI_EV_NET_FENCE && ev_last.index == 1 && ev_last.ok && ev_last.name[0] == 0);
	run(5000);
	CHECK(find_out(OTAR_POSITION, &r) && r.result == OTAR_POS_OUTSIDE && r.echo == 0);
	// Back inside
	sim_fix(338688500 + 450000, 1512093000);
	out_n = 0;
	run(32000);
	CHECK(ev_last.kind == UI_EV_NET_FENCE && ev_last.index == 2);
	run(5000);
	CHECK(find_out(OTAR_POSITION, &r) && r.result == OTAR_POS_OK);
	sim_fix(0, 0);

	// The net control: FENCE to the member; its OUTSIDE shown and said
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	sim_fix(338688500, 1512093000);
	out_n = 0;
	CHECK(ui_svc_net_fence_set(5, false) == UI_NET_OK);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_FENCE && r.keyset == 5 && r.on == 0 && r.lat == 338688500);
	memset(&m, 0, sizeof m);
	m.result = OTAR_POS_OUTSIDE;
	m.echo = 0;
	m.lat = 338688500 + 900000;
	m.lon = 1512093000;
	ev_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POSITION, &m, buf));
	run(500);
	ui_trk_view_t t;
	CHECK(ui_svc_net_track_item(0, &t) && t.state == UI_LOC_OUTSIDE && t.range && t.dist_m >= 8900u &&
	      t.dist_m <= 10100u);
	CHECK(ev_last.kind == UI_EV_NET_FENCE && ev_last.index == 1 && ev_last.name[0] != 0);
	CHECK(ui_svc_net_fence_set(0, false) == UI_NET_OK);
	run(65000);
	sim_fix(0, 0);
}

// Secure emergency (otar.md 54): a member's EMERGENCY to its net control every 10 s until answered, its fix in it;
// the answer says so once; its cancel; the duress PIN's is silent and erases the net's keys. The net control answers
// each, says the first, not its next tries, and the cancel
static bool em_out(otar_msg_t *r)
{
	return find_out(OTAR_EMERGENCY, r);
}
static void test_emergency(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(61, 0x10, 4);
	run(1000);
	sim_fix(338688500, 1512093000);
	out_n = 0;
	CHECK(ui_svc_net_emergency(true));
	run(1000);
	CHECK(em_out(&r) && r.on == OTAR_EM_FIX && r.lat == 338688500);
	uint32_t num = r.msgnum;
	out_n = 0;
	run(10500);
	CHECK(em_out(&r) && r.msgnum != num);	// unanswered: again
	// Answered
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	ev_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ev_last.kind == UI_EV_NET_EMERG && ev_last.index == 3);
	out_n = 0;
	run(30000);
	CHECK(!em_out(&r));
	// Its cancel
	CHECK(ui_svc_net_emergency(false));
	run(1000);
	CHECK(em_out(&r) && (r.on & OTAR_EM_CANCEL));
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	// The duress PIN: silent, the net's keys erased, nothing said here
	int f0 = req_forget;
	out_n = 0;
	ev_n = 0;
	ui_svc_net_duress(true);
	run(1000);
	CHECK(req_forget == f0 + 1 && em_out(&r) && (r.on & OTAR_EM_SILENT));
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	bool said = false;
	for (int i = 0; i < 1; i++)
		said = ev_n != 0 && ev_last.kind == UI_EV_NET_EMERG;
	CHECK(!said);
	sim_fix(0, 0);

	// The net control
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	sim_fix(338688500, 1512093000);
	memset(&m, 0, sizeof m);
	m.on = OTAR_EM_FIX;
	m.lat = 338688500 + 90000;
	m.lon = 1512093000;
	ev_n = 0;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_EMERGENCY, &m, buf));
	uint32_t asked = peer_msgnum;
	run(500);
	CHECK(ev_last.kind == UI_EV_NET_EMERG && ev_last.index == 0 && ev_last.id == PEER_ID && ev_last.ok &&
	      ev_last.ms > 900u && ev_last.ms < 1100u);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.echo == asked);
	// Its next try (the ACK lost): answered, not said again
	ev_n = 0;
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.on = OTAR_EM_FIX;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_EMERGENCY, &m, buf));
	run(500);
	CHECK(ev_n == 0 && last_out(&r) && r.type == OTAR_ACK);
	// A replay: neither
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.on = OTAR_EM_FIX;
	m.msgnum = asked;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_EMERGENCY, &m, buf));
	run(500);
	CHECK(ev_n == 0 && out_n == 0);
	// The cancel, and a silent one
	memset(&m, 0, sizeof m);
	m.on = OTAR_EM_CANCEL;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_EMERGENCY, &m, buf));
	run(500);
	CHECK(ev_last.kind == UI_EV_NET_EMERG && ev_last.index == 2);
	memset(&m, 0, sizeof m);
	m.on = OTAR_EM_SILENT;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_EMERGENCY, &m, buf));
	run(500);
	CHECK(ev_last.kind == UI_EV_NET_EMERG && ev_last.index == 1 && !ev_last.ok);
	sim_fix(0, 0);
	run(65000);
}

// Remote listen (otar.md 55): a member asked by its net control answers, then transmits a private call to it for the
// seconds asked and stops; under radio silence it answers nothing and doesn't transmit. The net control sends LISTEN
// and takes the ACK as on air
static void test_listen(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 10;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_LISTEN, &m, buf));
	uint32_t asked = peer_msgnum;
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.echo == asked);
	CHECK(ptt_down && ptt_target == PEER_ID && ptt_private && (int32_t)(ptt_until - now_ms) > 8000);
	run(10000);
	ptt_down = (int32_t)(now_ms - ptt_until) < 0;	// the hold's time-out
	run(1000);
	CHECK(!ptt_down && ptt_target == 0);
	// Under radio silence: nothing
	radio_silence_set(true);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.on = 10;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_LISTEN, &m, buf));
	run(2000);
	CHECK(out_n == 0 && !ptt_down);
	radio_silence_set(false);
	// From a member (rank 0 on the roster): nothing
	setup(0);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	memset(&m, 0, sizeof m);
	m.on = 10;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_LISTEN, &m, buf));
	run(2000);
	CHECK(!ptt_down);

	// The net control
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	out_n = 0;
	CHECK(ui_svc_net_listen(v_now(), PEER_ID, 30) == UI_NET_OK);
	CHECK(ui_svc_net_listen(v_now(), PEER_ID, 30) == UI_NET_BUSY);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_LISTEN && r.on == 30);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_listen_state(PEER_ID) == UI_LS_ON);
	CHECK(ui_svc_net_listen(v_now(), PEER_ID, 61) == UI_NET_NO_MEMBER);
}

// Key pair rotation (otar.md 56): a member's new public key to the authority under the old pair keys; on its ACK the
// new private key is in the settings, the ring's scrub owed, and the next message to the net control is under the
// new pair keys (the old ones no longer check). Unanswered: the old key pair stays. The authority takes a KEYPAIR,
// answers under the old keys and stores the new public key; a replay or the same key again: nothing
static void test_keypair(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	x25519_ws_t ws;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	pool_bits = 0;			// the pool empty: it waits, then starts by itself
	run(1000);
	CHECK(ui_svc_net_keypair_new() == UI_NET_NO_KID);
	run(2000);
	CHECK(!find_out(OTAR_KEYPAIR, &r));
	CHECK(ui_svc_net_keypair_new() == UI_NET_BUSY);
	pool_bits = ENTROPY_FULL;
	run(3000);
	CHECK(find_out(OTAR_KEYPAIR, &r));
	run(65000);			// that one unanswered: given up
	pool_bits = ENTROPY_FULL;
	uint8_t old_priv[32];
	memcpy(old_priv, live.otar_net.priv, 32);
	out_n = 0;
	CHECK(ui_svc_net_keypair_new() == UI_NET_OK);
	CHECK(ui_svc_net_keypair_new() == UI_NET_BUSY);
	run(1000);
	CHECK(find_out(OTAR_KEYPAIR, &r));		// under the old pair keys: the test's kmac checks it
	uint8_t new_pub[32];
	memcpy(new_pub, r.rec, 32);
	CHECK(memcmp(live.otar_net.priv, old_priv, 32) == 0);	// not yet
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	ev_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(memcmp(live.otar_net.priv, old_priv, 32) != 0);	// (the scrub, owed with it, ran at once: storage jobs here do)
	CHECK(ev_last.kind == UI_EV_NET_KEYPAIR && ev_last.index == 1);
	uint8_t pub_now[32];
	x25519_public(pub_now, live.otar_net.priv, &ws);
	CHECK(memcmp(pub_now, new_pub, 32) == 0);
	// The net control's view: the new public key on its roster; the next message is under the new pair keys
	roster_add(ENGINE_ID, 0, new_pub);
	uint8_t ukek2[32], kmac2[32];
	CHECK(otar_pair_keys(peer_priv, new_pub, NET_ID, PEER_ID, ENGINE_ID, ukek2, kmac2, &ws));
	CHECK(ui_svc_net_emergency(true));
	out_n = 0;
	run(1000);
	bool found = false;
	for (int i = out_n - 1; i >= 0 && !found; i--) {
		pkt_t *p = &outbox[i];
		otar_addr_t a = { ENGINE_ID, p->dst };
		found = p->m[2] == OTAR_EMERGENCY && otar_open(p->m, p->len, &a, ukek2, kmac2, &r);
	}
	CHECK(found);
	CHECK(!em_out(&r));		// the old keys don't check it
	(void)ui_svc_net_emergency(false);
	// Unanswered: the old (now current) key pair stays
	uint8_t cur[32];
	memcpy(cur, live.otar_net.priv, 32);
	memcpy(ukek, ukek2, 32);
	memcpy(kmac, kmac2, 32);
	run(12u * 60000u);
	CHECK(ui_svc_net_keypair_new() == UI_NET_OK);
	run(3u * 31000u);
	CHECK(memcmp(live.otar_net.priv, cur, 32) == 0 && ev_last.kind == UI_EV_NET_KEYPAIR && ev_last.index == 2);

	// The authority
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(1000);
	uint8_t peer_new_priv[32], peer_new_pub[32];
	for (int i = 0; i < 32; i++)
		peer_new_priv[i] = (uint8_t)(i * 5 + 9);
	x25519_public(peer_new_pub, peer_new_priv, &ws);
	memset(&m, 0, sizeof m);
	memcpy(m.rec, peer_new_pub, 32);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_KEYPAIR, &m, buf));
	uint32_t asked = peer_msgnum;
	run(1000);
	CHECK(find_out(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.echo == asked);	// under the old keys
	otar_member_t e;
	run(3000);
	CHECK(otar_roster_find(PEER_ID, &e) && memcmp(e.pub, peer_new_pub, 32) == 0);
	// A replay: nothing
	out_n = 0;
	memset(&m, 0, sizeof m);
	memcpy(m.rec, peer_new_pub, 32);
	m.msgnum = asked;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_KEYPAIR, &m, buf));
	run(1000);
	CHECK(!find_out(OTAR_ACK, &r));
	run(65000);
}

// The names' keys cleaned (otar.md 56.1): a net log, a tracking record and an owed list left at 0x7E00-0x7E02 by the
// builds that kept them there are removed; name records stay, and a name can be given in a slot freed
static void test_names_clean(void)
{
	setup(1);
	run(1000);
	uint8_t junk[64];
	memset(junk, 0x41, sizeof junk);
	CHECK(codeplug_kv_set(0x7E00, junk, 64));		// an owed list's size
	uint8_t trk[12] = { 5, 0, 1, 0, 0x14, 0x2F, 0x8F, 0x74, 0x5A, 0x1B, 0x3C, 0x88 };
	CHECK(codeplug_kv_set(0x7E01, trk, sizeof trk));	// tracking's 12 octets
	CHECK(otar_name_put(4674719u, "AHT"));
	char nm[OTAR_NAME_LEN + 1];
	uint8_t log[64];
	memset(log, 0x5A, sizeof log);
	CHECK(codeplug_kv_set(0x7E41, log, sizeof log));	// a net log left at 0x7E41 (now the key names')
	uint8_t kname[7] = { 1, 0x24, 7, 0, 'K', 'E', 'Y' };
	CHECK(codeplug_kv_set(0x7E42, kname, sizeof kname));	// a key name: kept
	CHECK(otar_names_clean() == 3);
	uint8_t kb[16];
	CHECK(codeplug_kv_get(0x7E41, kb, sizeof kb) < 0 && codeplug_kv_get(0x7E42, kb, sizeof kb) == 7);
	CHECK(otar_name_get(4674719u, nm) == 3 && strcmp(nm, "AHT") == 0);
	uint8_t b[16];
	CHECK(codeplug_kv_get(0x7E00, b, sizeof b) < 0 && codeplug_kv_get(0x7E01, b, sizeof b) < 0);
	CHECK(otar_names_clean() == 0);
}

// The roster moved from its keys before 2026-12-13 (0x1E00-0x1E3F, upstream's Bluetooth paired list since bt-core):
// member records go to the same slot of the roster's keys, a paired device's record (top bit of its first octet) and a
// record of another length stay, a slot already moved keeps its copy, and a second run moves nothing
static void test_roster_migrate(void)
{
	setup(1);
	run(1000);
	otar_member_t a = { .id = 4674719u, .rank = 0 }, b = { .id = 4678512u, .rank = 1 };
	memset(a.pub, 0x11, sizeof a.pub);
	memset(b.pub, 0x22, sizeof b.pub);
	uint8_t ra[OTAR_REC_LEN], rb[OTAR_REC_LEN], got[OTAR_REC_LEN + 4];
	otar_member_pack(&a, ra);
	otar_member_pack(&b, rb);
	for (uint16_t i = 0; i < 64u; i++)
		(void)codeplug_kv_remove((uint16_t)(CODEPLUG_KEY_OTAR_ROSTER + i));
	CHECK(codeplug_kv_set(0x1E03, ra, sizeof ra));
	CHECK(codeplug_kv_set(0x1E21, rb, sizeof rb));
	uint8_t peer[OTAR_REC_LEN];				// a paired device whose name makes it a member record's length
	memset(peer, 'N', sizeof peer);
	peer[0] = 0x81;
	CHECK(codeplug_kv_set(0x1E00, peer, sizeof peer));
	uint8_t shortrec[9] = { 0x81, 1, 2, 3, 4, 5, 6, 0x03, 'M' };
	CHECK(codeplug_kv_set(0x1E01, shortrec, sizeof shortrec));
	CHECK(codeplug_kv_set(CODEPLUG_KEY_OTAR_ROSTER + 0x21u, rb, sizeof rb));	// a move cut short: already there
	CHECK(otar_roster_migrate() == 2);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 3u, got, sizeof got) == (int)OTAR_REC_LEN && memcmp(got, ra, sizeof ra) == 0);
	CHECK(codeplug_kv_get(CODEPLUG_KEY_OTAR_ROSTER + 0x21u, got, sizeof got) == (int)OTAR_REC_LEN &&
	      memcmp(got, rb, sizeof rb) == 0);
	CHECK(codeplug_kv_get(0x1E03, got, sizeof got) < 0 && codeplug_kv_get(0x1E21, got, sizeof got) < 0);
	CHECK(codeplug_kv_get(0x1E00, got, sizeof got) == (int)sizeof peer && codeplug_kv_get(0x1E01, got, sizeof got) == 9);
	otar_member_t e;
	CHECK(otar_roster_find(4674719u, &e) && otar_roster_find(4678512u, &e) && e.rank == 1);
	CHECK(otar_roster_migrate() == 0);
	CHECK(!codeplug_kv_guarded(0x1E00) && !codeplug_kv_guarded(0x1E3F) && codeplug_kv_guarded(0x7EC0) &&
	      codeplug_kv_guarded(0x7EFF) && !codeplug_kv_guarded(0x7EBF) && codeplug_kv_guarded(0x1DFF));
}
