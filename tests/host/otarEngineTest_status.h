// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Get status (docs/spec/otar.md 57) in otarEngineTest: the STATUS_Q and STATUS messages (otar_msg.c, real), the
// member's answer and the net control's question (ui_svc_otar_status.c). Included by otarEngineTest.c after its
// helpers; the tests are run from its main

// The engine's STATUSes to the test's radio so far
static int statuses(void)
{
	int k = 0;
	otar_msg_t q;
	for (int i = 0; i < out_n; i++)
		k += out_open(i, &q) && q.type == OTAR_STATUS;
	return k;
}

static int status_q_msg(otar_msg_t *m, uint8_t *buf)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	return build(OTAR_STATUS_Q, m, buf);
}

// ===================== the message: round trip, every field; a percent past 100 refused; unknown flags ignored
static void test_status_msg(void)
{
	otar_status_t s, t;
	memset(&s, 0, sizeof s);
	s.flags = OTAR_STS_NEXT | OTAR_STS_FIX | OTAR_STS_TREND | 0x80u;
	s.bat_mv = 8123;
	s.bat_pct = 91;
	s.trend_10mv = -7;
	s.ptt_s = OTAR_STS_NONE;
	s.rx_s = 123456u;
	s.rssi_dbm = -101;
	s.up_s = 4000000u;
	s.build = 0x2eb59142u;
	s.keyset = 70000u;
	s.kid = 200;
	s.clock_src = UTC_SRC_NET;
	s.pos_src = POSITION_SRC_HOST;
	s.fix_age_s = 65535;
	uint8_t body[OTAR_STAT_BODY];
	otar_status_pack(&s, body);
	memset(&t, 0, sizeof t);	// padding alike for the compare
	CHECK(otar_status_unpack(body, &t) && memcmp(&s, &t, sizeof s) == 0);
	body[3] = 101;
	CHECK(!otar_status_unpack(body, &t));
	body[3] = OTAR_STS_PCT_NONE;
	CHECK(otar_status_unpack(body, &t) && t.bat_pct == OTAR_STS_PCT_NONE);
	// 52 octets: within an OTAR message, and both types known to otar_peek at their lengths alone
	CHECK(OTAR_STATUS_LEN == 52u && OTAR_STATUS_LEN <= OTAR_MSG_MAX && OTAR_STATUS_Q_LEN == 18u);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 5;
	m.echo = 0xA1B2C3D4u;
	memcpy(m.stat, body, sizeof body);
	otar_addr_t a = { PEER_ID, ENGINE_ID };
	int n = otar_status_build(buf, &a, kmac, &m);
	CHECK(n == (int)OTAR_STATUS_LEN && otar_peek(buf, n, &r) && r.type == OTAR_STATUS);
	CHECK(!otar_peek(buf, n - 1, &r));
	CHECK(otar_open(buf, n, &a, NULL, kmac, &r) && r.echo == 0xA1B2C3D4u && memcmp(r.stat, body, sizeof body) == 0);
	// Encrypted: the body's voltage isn't there in the clear
	bool clear = false;
	for (int i = OTAR_HDR; i + 1 < n; i++)
		clear |= buf[i] == (uint8_t)(8123 >> 8) && buf[i + 1] == (uint8_t)8123;
	CHECK(!clear);
	// A percent past 100 inside a good MAC: refused
	body[3] = 150;
	memcpy(m.stat, body, sizeof body);
	n = otar_status_build(buf, &a, kmac, &m);
	CHECK(!otar_open(buf, n, &a, NULL, kmac, &r));
	n = otar_status_q_build(buf, &a, kmac, &m);
	CHECK(n == (int)OTAR_STATUS_Q_LEN && otar_open(buf, n, &a, NULL, kmac, &r) && r.type == OTAR_STATUS_Q);
}

// ===================== STATUS_Q answered (otar.md 57): the engine a member, the test its net control
static void test_status_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t other;
	uint8_t other_pub[32], other_km[32];
	other_member(3, &other, other_pub, other_km);
	roster_add(other, 0, other_pub);
	live.otar_loc_off = 0;
	live.otar_wipe = 1;
	saved = live;
	view.battery_mv = 7900;
	view.battery_pct = 70;
	view.state = RS_IDLE;
	view.last_tx_ms = 0;
	view.rssi_dbm = -95;
	view.dmr.rssi_dbm = -88;
	run(1000);
	uint8_t buf[OTAR_MSG_MAX], buf2[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_status_t s;
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_NOT_NC);	// a member asks no one

	// The user keys up for 2 s, then the radio hears a call; a minute on, asked: both said, the request's level too
	view.state = RS_TX;
	view.tx_auto = false;
	view.last_tx_ms = now_ms;
	run(2000);
	view.state = RS_RX;
	run(1000);
	view.state = RS_IDLE;
	run(60000);
	fake_fix = true;
	fake_ms = now_ms - 30000u;
	out_n = 0;
	// The question's own burst is a reception too: not the one said (found on the bench: "Last heard 0s ago")
	view.state = RS_RX;
	run(300);
	view.state = RS_IDLE;
	int n1 = status_q_msg(&m, buf);
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_STATUS && r.echo == m.msgnum && otar_status_unpack(r.stat, &s));
	CHECK(outbox[0].dst == PEER_ID && !outbox[0].group);
	CHECK(s.bat_mv == 7900 && s.bat_pct == 70 && s.rssi_dbm == -88);
	CHECK(s.ptt_s >= 61 && s.ptt_s <= 63 && s.rx_s >= 60 && s.rx_s <= 62);
	CHECK((s.flags & OTAR_STS_FIX) && s.pos_src == POSITION_SRC_GPS && s.fix_age_s >= 30 && s.fix_age_s <= 31);
	CHECK((s.flags & OTAR_STS_LOC) && (s.flags & OTAR_STS_WIPE) && (s.flags & OTAR_STS_CLOCK));
	CHECK(s.up_s == now_ms / 1000u || s.up_s + 1u == now_ms / 1000u);
	CHECK(!(s.flags & OTAR_STS_TREND));	// a minute's samples only: no trend yet
	// The radio's own data (an ACK, a beacon) isn't the user's PTT
	view.state = RS_TX;
	view.tx_auto = true;
	run(500);
	view.state = RS_IDLE;
	view.tx_auto = false;

	// Played back at once and 11 s on: never a second STATUS (at most "old message number")
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(statuses() == 1);
	run(10000);
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(statuses() == 1);
	// A fresh one within 10 s of an answer: not answered; past the 10 s: answered
	run(10000);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(statuses() == 2 && last_out(&r) && r.echo == m.msgnum && otar_status_unpack(r.stat, &s));
	CHECK(s.ptt_s >= 70 && s.ptt_s != OTAR_STS_NONE);	// the auto transmission above didn't count
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(2000);
	CHECK(out_n == before);

	// Remote locate off (in a net, by the net's policy: otar.md 58.2): answered all the same (it carries no position)
	pol_flags(OTAR_POL_NO_LOCATE);
	run(10000);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_STATUS && r.echo == m.msgnum && otar_status_unpack(r.stat, &s) &&
	      !(s.flags & OTAR_STS_LOC));
	pol_flags(0);

	// Radio silence: nothing at all. Not even worked on: once silence is off, the next question is answered at once
	// (its 10 s since the last answer isn't taken by one never sent)
	run(11000);
	before = out_n;
#if CONFIG_RADIO_SILENCE
	radio_silence_flag = true;
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(2000);
	CHECK(out_n == before);
	radio_silence_flag = false;
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(out_n == before + 1 && last_out(&r) && r.type == OTAR_STATUS && r.echo == m.msgnum);
	run(11000);
	before = out_n;
#endif

	// Not from a net control: a member of the roster, a radio off the roster, a bad MAC
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.rank = 1;
	m.msgnum = 900;
	otar_addr_t oa = { other, ENGINE_ID };
	deliver(other, ENGINE_ID, false, buf2, otar_status_q_build(buf2, &oa, other_km, &m));
	run(2000);
	CHECK(out_n == before);
	otar_addr_t xa = { 4699999u, ENGINE_ID };
	deliver(4699999u, ENGINE_ID, false, buf2, otar_status_q_build(buf2, &xa, other_km, &m));
	run(2000);
	CHECK(out_n == before);
	int n = status_q_msg(&m, buf);
	buf[n - 1] ^= 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(2000);
	CHECK(out_n == before);
	// Another net, under the pair's keys: not answered
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.net_id = NET_ID + 1u;
	m.msgnum = ++peer_msgnum;
	otar_addr_t pa = { PEER_ID, ENGINE_ID };
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_status_q_build(buf, &pa, kmac, &m));
	run(2000);
	CHECK(out_n == before);
	// ... and the net control's next one is answered as ever
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(out_n == before + 1 && last_out(&r) && r.type == OTAR_STATUS);

	// The net control revoked: no answer
	otar_member_t e;
	CHECK(otar_roster_find(PEER_ID, &e));
	e.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&e));
	run(11000);
	before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(2000);
	CHECK(out_n == before);
	e.flags &= (uint8_t)~OTAR_M_REVOKED;
	CHECK(otar_roster_put(&e));
	fake_fix = false;
}

// ===================== the battery's trend (otar.md 57.2): a rise while on a charger, a fall, a transmission's dip
static void test_status_trend(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	saved = live;
	view.state = RS_IDLE;
	view.tx_auto = false;
	view.last_tx_ms = 0;
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_status_t s;
	// Rising 20 mV a minute for 5 minutes: +100 mV, said in 10 mV steps
	view.battery_mv = 7600;
	view.battery_pct = 50;
	for (int i = 0; i < 6; i++) {
		run(60000);
		view.battery_mv = (uint16_t)(view.battery_mv + 20u);
	}
	run(1000);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_STATUS && otar_status_unpack(r.stat, &s));
	CHECK((s.flags & OTAR_STS_TREND) && s.trend_10mv >= 8 && s.trend_10mv <= 10);
	// A transmission's dip isn't sampled: the voltage 300 mV down while keyed for 70 s (a sample overdue as it ends),
	// and for 20 s after; asked then, the newest sample is still one from before
	view.state = RS_TX;
	view.last_tx_ms = now_ms;
	view.battery_mv = 7400;
	run(70000);
	view.state = RS_IDLE;
	run(9000);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && otar_status_unpack(r.stat, &s) && (s.flags & OTAR_STS_TREND) && s.trend_10mv >= 0);
	view.battery_mv = 7720;
	run(60000);
	// Falling: a negative trend
	for (int i = 0; i < 6; i++) {
		view.battery_mv = (uint16_t)(view.battery_mv - 15u);
		run(60000);
	}
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && otar_status_unpack(r.stat, &s) && (s.flags & OTAR_STS_TREND) && s.trend_10mv <= -6);
	// No battery reading at all (a board without one): no trend ever, the percent not known
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	saved = live;
	view.battery_mv = 0;
	view.battery_pct = 0;
	run(400000);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_q_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && otar_status_unpack(r.stat, &s) && !(s.flags & OTAR_STS_TREND) &&
	      s.bat_pct == OTAR_STS_PCT_NONE && s.bat_mv == 0);
	view.battery_mv = 7900;
	view.battery_pct = 70;
}

// A STATUS from the test's radio, answering STATUS_Q number echo, the battery at mv
static int status_msg(uint32_t echo, uint16_t mv, uint8_t *buf)
{
	otar_msg_t m;
	otar_status_t s;
	memset(&m, 0, sizeof m);
	memset(&s, 0, sizeof s);
	s.bat_mv = mv;
	s.bat_pct = 66;
	s.keyset = 9;
	s.kid = 3;
	m.echo = echo;
	otar_status_pack(&s, m.stat);
	return build(OTAR_STATUS, &m, buf);
}

// ===================== STATUS_Q asked until answered (otar.md 57): the engine net control 1, the test a member
static void test_status_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t other;
	uint8_t other_pub[32], other_km[32];
	other_member(4, &other, other_pub, other_km);
	roster_add(other, 0, other_pub);
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	ui_gs_view_t g;

	// A STATUS nobody asked for: nothing shown
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(1, 8000, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_NONE);

	out_n = 0;
	CHECK(ui_svc_net_status(v_now(), ENGINE_ID) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_status(v_now(), 4699999u) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_OK);
	CHECK(ui_svc_net_status(v_now(), other) == UI_NET_BUSY);	// one at a time
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_STATUS_Q && r.rank == 1);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_ASKING);
	uint32_t asked = r.msgnum;
	// Echoing another number, or from a radio it didn't ask (under that radio's own pair keys): not the answer
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(asked - 1u, 8000, buf));
	run(500);
	otar_msg_t m;
	otar_status_t s;
	memset(&m, 0, sizeof m);
	memset(&s, 0, sizeof s);
	s.bat_mv = 1;
	m.net_id = NET_ID;
	m.msgnum = 77;
	m.echo = asked;
	otar_status_pack(&s, m.stat);
	otar_addr_t oa = { other, ENGINE_ID };
	deliver(other, ENGINE_ID, false, buf, otar_status_build(buf, &oa, other_km, &m));
	run(500);
	// Under the wrong pair's keys, claiming to be the member asked: its MAC fails
	otar_addr_t fa = { PEER_ID, ENGINE_ID };
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_status_build(buf, &fa, other_km, &m));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_ASKING);
	ui_svc_net_status_view(other, &g);
	CHECK(g.state == UI_GS_NONE);
	// The answer: shown with its age
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(asked, 8040, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_GOT && g.s.bat_mv == 8040 && g.s.bat_pct == 66 && g.s.keyset == 9 && g.s.kid == 3);
	run(60000);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.age_s >= 60 && g.age_s <= 61 && out_n == 1);	// and no more tries
	// Another STATUS echoing the same question (a replay): changes nothing
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(asked, 7000, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_GOT && g.s.bat_mv == 8040);

	// No answer: 3 tries, 20 s apart, then shown as no answer (a radio from before drops type 27 unread)
	out_n = 0;
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_OK);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_ASKING);	// the old answer isn't shown as this one's
	run(90000);
	int tries = 0;
	for (int i = 0; i < out_n; i++)
		tries += out_open(i, &r) && r.type == OTAR_STATUS_Q;
	CHECK(tries == 3 && out_n == 3);
	CHECK(outbox[1].at - outbox[0].at >= 20000u && outbox[2].at - outbox[1].at >= 20000u);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_NO_ANSWER);
	// A late answer to the last try, after giving up: not taken
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(r.msgnum, 8000, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_NO_ANSWER);

	// A second try's answer counts (each echoes its own try)
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_OK);
	run(21000);
	CHECK(out_n == 5 && last_out(&r) && r.type == OTAR_STATUS_Q);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(r.msgnum, 7777, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_GOT && g.s.bat_mv == 7777);

	// The member's "old message number": the numbers skip past it and the next try goes at once
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_STATUS_Q);
	int sent = out_n;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_MSGNUM;
	m.keyset = r.msgnum + 5u;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(out_n == sent + 1 && last_out(&r) && r.type == OTAR_STATUS_Q && r.msgnum > m.keyset);
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(r.msgnum, 7100, buf));
	run(500);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_GOT && g.s.bat_mv == 7100);

	// Revoked: not asked
	otar_member_t e;
	CHECK(otar_roster_find(PEER_ID, &e));
	e.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&e));
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_NO_MEMBER);
	// The member added again by key fill: the answer from before is cleared
	ui_svc_net_member_added(PEER_ID);
	ui_svc_net_status_view(PEER_ID, &g);
	CHECK(g.state == UI_GS_NONE);
}

// ===================== Fleet status (otar.md 59): every member asked in turn through Get status's question, one that
// doesn't answer asked once more, the answers kept per member; the engine net control 1
static void test_fleet(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t other;
	uint8_t other_pub[32], other_km[32];
	other_member(4, &other, other_pub, other_km);
	roster_add(other, 0, other_pub);
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	ui_fl_view_t fv;
	ui_fl_member_t fm;

	ui_svc_net_fleet_view(&fv);
	CHECK(fv.members == 0 && !fv.on);		// nothing asked yet
	CHECK(!ui_svc_net_fleet_member(0, &fm));
	out_n = 0;
	CHECK(ui_svc_net_fleet(v_now()) == UI_NET_OK);
	CHECK(ui_svc_net_fleet(v_now()) == UI_NET_BUSY);	// running
	ui_svc_net_fleet_view(&fv);
	CHECK(fv.on && fv.members == 2 && fv.got == 0);	// this radio left out
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_STATUS_Q && outbox[0].dst == PEER_ID);
	CHECK(ui_svc_net_status(v_now(), other) == UI_NET_BUSY);	// one question at a time
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(r.msgnum, 8040, buf));
	run(1500);
	CHECK(ui_svc_net_fleet_member(0, &fm) && fm.id == PEER_ID && fm.state == UI_FL_GOT && fm.mv == 8040 && fm.pct == 66 &&
	      fm.keyset == 9 && fm.kid == 3);
	CHECK(ui_svc_net_fleet_member(1, &fm) && fm.id == other && fm.state == UI_FL_ASKING);
	ui_svc_net_fleet_view(&fv);
	CHECK(fv.on && fv.got == 1);
	// The other member never answers: Get status's three tries, then the run asks it once more (three more), then done
	run(200000);
	int to_other = 0;
	for (int i = 0; i < out_n; i++)
		to_other += outbox[i].dst == other && outbox[i].m[2] == OTAR_STATUS_Q;
	CHECK(to_other == 6);
	ui_svc_net_fleet_view(&fv);
	CHECK(!fv.on && fv.members == 2 && fv.got == 1);
	CHECK(ui_svc_net_fleet_member(1, &fm) && fm.state == UI_FL_NO_ANSWER && fm.age_s < 120);
	CHECK(!ui_svc_net_fleet_member(2, &fm));
	// Done, the answers kept; Get status by hand goes again, and a new run waits for its answer before asking
	CHECK(ui_svc_net_status(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_STATUS_Q);
	uint32_t hand = r.msgnum;
	int sent = out_n;
	CHECK(ui_svc_net_fleet(v_now()) == UI_NET_OK);
	run(2000);
	CHECK(out_n == sent);				// the hand's question first
	deliver(PEER_ID, ENGINE_ID, false, buf, status_msg(hand, 7900, buf));
	run(2000);
	// ... and leaves that answer on the member's screen a minute before asking again (found in review)
	ui_gs_view_t sv;
	ui_svc_net_status_view(PEER_ID, &sv);
	CHECK(out_n == sent && sv.state == UI_GS_GOT);
	run(60000);
	CHECK(out_n == sent + 1 && last_out(&r) && r.type == OTAR_STATUS_Q && outbox[out_n - 1].dst == PEER_ID);
	// A member doesn't run it
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	CHECK(ui_svc_net_fleet(v_now()) == UI_NET_NOT_NC);
}
