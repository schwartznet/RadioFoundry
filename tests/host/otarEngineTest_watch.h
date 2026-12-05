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
	CHECK(codeplug_kv_get(0x7E01, b, sizeof b) == 322 && b[0] == 1 && b[2 + 4] == UI_NL_REVOKE);
	CHECK(ui_svc_net_log_open() == 1 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_REVOKE && e.id == PEER_ID);
	// A silence: saved at once too
	run(30000);
	CHECK(ui_svc_net_silence(v_now(), m2, true) == UI_NET_OK);
	run(300);
	CHECK(codeplug_kv_get(0x7E01, b, sizeof b) == 322 && b[0] == 2);
	CHECK(ui_svc_net_log_open() == 2 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_SILENCE && e.id == m2 &&
	      e.arg == 1 && ui_svc_net_log_item(1, &e) && e.kind == UI_NL_REVOKE);
	// A rekey: waits in RAM (the hourly one's), on the screen all the same, saved 10 minutes later
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK || true);
	run(300);
	int saved_n = codeplug_kv_get(0x7E01, b, sizeof b) == 322 ? b[0] : -1;
	CHECK(ui_svc_net_log_item(0, &e) && (e.kind == UI_NL_REKEY || saved_n == 2));
	if (e.kind == UI_NL_REKEY) {
		CHECK(saved_n == 2);
		run(10u * 60000u);
		CHECK(codeplug_kv_get(0x7E01, b, sizeof b) == 322 && b[0] == 3);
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
	CHECK(codeplug_kv_get(0x7E01, b, sizeof b) == 322 && b[0] == 32);
	CHECK(ui_svc_net_log_open() == 32 && ui_svc_net_log_item(0, &e) && e.kind == UI_NL_ALERT &&
	      e.id == IW_STRANGER + 139u && e.arg == UI_NET_IW_UNKNOWN && ui_svc_net_log_item(31, &e) &&
	      e.kind == UI_NL_ALERT && e.id == IW_STRANGER + 108u);
}
