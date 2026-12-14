// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The OTAR screens: Rekey, Net, its members, status and roll call. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART
#include "ui_menus_sb.h"	// the fork's string helpers

#if CONFIG_OTAR
#include "support/utc_clock.h"	// UTC_SRC_*: Get status's clock row (otar.md 57)
#include "position/position.h"	// POSITION_SRC_*: ... and its GPS row
// ======================= Tools > Net > This radio, was Tools > Keys > Rekey (docs/spec/otar.md 8, 58.1; phase 1) ======
// The managed system's keysets: the key in use, the next one and when it takes over (at a UTC time by the radio's
// clock, or by hand), the radio's clock. Off: one row, which manages the channel on view's system with its key. On:
// the rows below. Digits are typed on this screen for a key ID or the clock (nk_entry)
enum { NK_MANAGE, NK_NEXT, NK_WHEN, NK_NOW, NK_DROP, NK_CLOCK, NK_STOP, NK_NEW_PAIR };
// The changeover: by hand, or in 5 minutes (a quick test, or a net that changes over at once), 1, 6, 24 hours
static const uint16_t nk_mins[5] = { 0, 5, 60, 360, 1440 };
#define NK_WHENS	(sizeof nk_mins / sizeof nk_mins[0])
static uint8_t nk_when;		// index into nk_mins

// "by hand", "in 5 min", "in 6 h"; without "in " for the Changeover delay row, whose label says it is a delay
static void nk_when_text_as(sbuf_t *b, uint16_t mins, bool in)
{
	if (mins == 0) {
		sb_str(b, TR(NK_BY_HAND, "by hand"));
		return;
	}
	if (in)
		sb_str(b, TR(NK_IN, "in "));
	if (mins < 60u) {
		sb_u32(b, mins, 1);
		sb_str(b, TR(NK_MINUTES, " min"));
	} else {
		sb_u32(b, mins / 60u, 1);
		sb_str(b, TR(NK_HOURS, " h"));
	}
}

static void nk_when_text(sbuf_t *b, uint16_t mins)
{
	nk_when_text_as(b, mins, true);
}
// A question on a Net screen (P7), answered on the screen that asked it: 1 yes, 0 no, -1 neither. Back says no; a
// digit (SF_NUMBERED picks rows) or any other key says nothing. A press of OK says yes to a step that can be put
// right. A step that can't be undone (hard: Leave the net, a take over, a revoke, a wipe, Change over the net) takes
// a held OK, so no run of presses says yes: "up, OK, OK" left a net twice (up from the first row is Leave the net)
static int otar_ask_key(const input_event_t *ev, bool hard)
{
	if (ev->action == ACT_SELECT && ev->gesture == (hard ? GESTURE_LONG : GESTURE_PRESS))
		return 1;
	if (ev->gesture != GESTURE_PRESS)
		return -1;
	if (ev->action == ACT_BACK)
		return 0;
	if (ev->action == ACT_SELECT)
		ui_toast(TR(HINT_HOLD_OK_YES, "Hold OK yes  Back no"));	// the hint row may be off
	return -1;
}
static const char *otar_ask_hint(bool hard)
{
	return hard ? TR(HINT_HOLD_OK_YES, "Hold OK yes  Back no") : TR(HINT_OK_YES_BACK_NO, "OK yes  Back no");
}

static uint8_t nk_entry;	// 0: none; NK_NEXT: a key ID; NK_CLOCK: the time, YYMMDDhhmm
// A row that waits for OK: Change over now, Drop the next key, Stop managing keys (a stray digit did each at once).
// 0 (NK_MANAGE, which never asks): none
static uint8_t nk_ask;
static char nk_digits[11];
static uint8_t nk_n;

static const radio_otar_view_t *nk_view(void) { return &ui_view()->otar; }
// A net's member takes its next key and changeover from the net control (otar.md 9): its rows are Change over now (a
// CHANGEOVER missed while off), the clock and Stop
static bool nk_member(void)
{
	ui_net_view_t n;
	ui_svc_net_view(&n);
	return n.in_net && n.rank == 0;
}
// A member in a net keeps key updates on: the net decides (otar.md 40), and on the net's channel they would start again
// by themselves (ui_svc_otar.c engine_tick). Leave the net is the way out; Turn off OTAR is for a radio in no net
// A net control in a net doesn't either: turned on again its keysets start from 1 under the members' numbers, and every
// member refuses its next key as a keyset it holds already (found on the bench, 2026-11-29). Leave the net, or Sanitize
// the net, ends a net
static bool nk_nc_in_net(void)
{
	ui_net_view_t n;
	ui_svc_net_view(&n);
	return n.in_net && n.rank != 0;
}
static uint16_t nk_count(void)
{
	return !nk_view()->on ? 1 : nk_member() ? (ui_svc_net_decides() ? 3 : 4) : nk_nc_in_net() ? 5 : 6;
}
// A member's: Change over now, the clock, New key pair (otar.md 56, 58.1: was Tools > Keys), and Turn off OTAR once
// it is revoked
static uint8_t nk_row(uint16_t i)
{
	static const uint8_t member_rows[4] = { NK_NOW, NK_CLOCK, NK_NEW_PAIR, NK_STOP };
	if (!nk_view()->on)
		return NK_MANAGE;
	return nk_member() ? member_rows[i < 4u ? i : 3u] : (uint8_t)(i + 1u);
}

static void nk_time(sbuf_t *b, uint32_t min, bool date)
{
	uint16_t y;
	uint8_t mo, d, h, mi;
	otar_civil(min, &y, &mo, &d, &h, &mi);
	if (date) {
		sb_u32(b, y, 4);
		sb_chr(b, '-');
		sb_u32(b, mo, 2);
		sb_chr(b, '-');
		sb_u32(b, d, 2);
		sb_chr(b, ' ');
	}
	sb_u32(b, h, 2);
	sb_chr(b, ':');
	sb_u32(b, mi, 2);
}

static void nk_item(uint16_t i, ui_item_t *it)
{
	const radio_otar_view_t *o = nk_view();
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	switch (nk_row(i)) {
	case NK_MANAGE: sb_str(&b, TR(NK_MANAGE, "Turn on OTAR")); break;
	case NK_NEXT:
		sb_str(&b, TR(NK_NEXT, "Next key: "));
		if (o->has_next)
			sb_u32(&b, o->next_kid, 1);
		else
			sb_str(&b, TR(NK_NONE, "none"));
		break;
	case NK_WHEN:
		sb_str(&b, TR(NK_WHEN, "Changeover: "));
		nk_when_text(&b, nk_mins[nk_when]);
		break;
	case NK_NOW: sb_str(&b, TR(NK_NOW, "Change over now")); break;
	case NK_DROP: sb_str(&b, TR(NK_DROP, "Drop the next key")); break;
	case NK_CLOCK: sb_str(&b, TR(NK_CLOCK, "Set the clock (UTC)")); break;
	case NK_NEW_PAIR: sb_str(&b, TR(KP_KEYS_ROW, "New key pair")); break;
	default: sb_str(&b, TR(NK_STOP, "Turn off OTAR")); break;
	}
	item_num(it, (uint16_t)(i + 1u));
}

static const char *nk_why;	// why Turn on OTAR did nothing, under "OTAR off" until the next key (NULL: nothing)

static const char *nk_body(void)
{
	const radio_otar_view_t *o = nk_view();
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (nk_entry == NK_NEXT) {
		sb_str(&b, TR(NK_TYPE_KEY, "Next key ID: "));
		sb_str(&b, nk_digits);
		sb_chr(&b, '_');
		return id_body;
	}
	if (nk_entry == NK_CLOCK) {
		sb_str(&b, TR(NK_TYPE_CLOCK, "UTC as YYMMDDhhmm:"));
		sb_line(&b, nk_digits);
		sb_chr(&b, '_');
		return id_body;
	}
	if (!o->on) {
		sb_str(&b, TR(NK_OFF, "OTAR off"));
		if (nk_why != NULL) {
			sb_line(&b, nk_why);
		}
		return id_body;
	}
	if (nk_ask == NK_STOP) {
		sb_str(&b, TR(NK_ASK_STOP, "Turn off OTAR?"));
		return id_body;
	}
	if (nk_ask != 0) {
		// This radio alone: not the Net screen's question, which switches every member (NET_ASK_CO)
		sb_str_u(&b, nk_ask == NK_NOW ? TR(NK_ASK_NOW, "Change this radio over to key ") : TR(NK_ASK_DROP, "Drop next key "), o->next_kid);
		sb_str(&b, TR(NET_ASK_CO_END, "?"));
		return id_body;
	}
	// "In use: key 77, no. 2": the key ID, then the keyset number (otar.md 8), the net's running count of its keys
	sb_str_u(&b, TR(NK_KEY, "In use: key "), o->kid);
	sb_str_u(&b, TR(NK_KEYSET, ", keyset "), o->keyset);
	sb_chr(&b, '\n');
	if (o->has_next) {
		sb_str_u(&b, TR(NK_NEXT_KEY, "Next: key "), o->next_kid);
		if (o->changeover != 0) {
			sb_str(&b, TR(NK_AT, " at "));
			nk_time(&b, o->changeover, false);
		} else {
			sb_str(&b, TR(NK_HAND, ", by hand"));
		}
	} else {
		sb_str(&b, TR(NK_NO_NEXT, "No next key"));
	}
	if (o->has_prev) {
		sb_line(&b, TR(NK_PREV, "Old key heard: "));
		sb_u32(&b, o->prev_kid, 1);
	}
	sb_chr(&b, '\n');
	if (o->clock_ok) {
		sb_str(&b, TR(NK_UTC, "UTC "));
		nk_time(&b, o->now_min, true);
	} else {
		sb_str(&b, TR(NK_NO_CLOCK, "No clock"));
	}
	return id_body;
}

static const char *nk_hint(void)
{
	if (nk_ask != 0)
		return otar_ask_hint(false);
	return nk_entry ? TR(NK_HINT_ENTRY, "0-9  OK set  Back") : TR(HINT_OK_PICK_BACK, "OK pick  Back");
}

// The changeover asked: minutes from now, or 0 by hand
static uint32_t nk_next_value(uint8_t kid)
{
	return kid | ((uint32_t)nk_mins[nk_when] << 8);
}

static const char *net_ask_key(const radio_view_t *v);

static void nk_select(uint16_t i, bool hold)
{
	(void)hold;
	const radio_otar_view_t *o = nk_view();
	const radio_view_t *v = ui_view();
	nk_why = NULL;
	switch (nk_row(i)) {
	case NK_MANAGE: {
		bool aes = v->ch.mode == RADIO_MODE_DMR && v->ch.kind == CODEPLUG_KIND_DMR_AES && v->ch.aes_ref != 0;
		if (aes && ui_svc_aes_key_there(v->ch.system, (uint8_t)(v->ch.aes_ref - 1u))) {
			radio_req_otar(RADIO_OTAR_START, (uint8_t)(v->ch.aes_ref - 1u));
			ui_toast(TR(NK_STARTED, "OTAR on"));
		} else if (nk_member()) {
			nk_why = net_ask_key(v);	// a member without the key: its net control has it (otar.md 9)
		} else {
			// Refused, and said twice: a toast and the body under "OTAR off" (on the bench nothing was seen). An
			// AES channel whose key is gone (a sanitize, then a codeplug restored) says so
			nk_why = aes ? TR(NK_WHY_CH_NO_KEY, "Channel has no key: load or generate one") :
				       TR(NK_NEEDS_AES, "Needs an AES channel with its key");
			ui_toast(nk_why);
		}
		break;
	}
	case NK_NEXT:
	case NK_CLOCK:
		nk_entry = nk_row(i);
		nk_n = 0;
		nk_digits[0] = '\0';
		break;
	case NK_WHEN:
		nk_when = (uint8_t)((nk_when + 1u) % NK_WHENS);
		if (nk_mins[nk_when] != 0 && !o->clock_ok) {
			nk_when = 0;
			ui_toast(TR(NK_WHY_CLOCK, "No clock: set it, or wait for GPS"));
		} else if (o->has_next) {
			radio_req_otar(RADIO_OTAR_NEXT, nk_next_value(o->next_kid));
		}
		break;
	case NK_NEW_PAIR: {
		uint8_t r = ui_svc_net_keypair_new();	// otar.md 56
		ui_toast(r == UI_NET_OK ? TR(KP_NEW_SENDING, "Telling net control") :
			 r == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") :
			 r == UI_NET_NO_KID ? TR(KP_NEW_RANDOM, "Gathering randomness first") :
			 TR(KP_NEW_MEMBERS, "For a member in a net"));
		break;
	}
	case NK_NOW:
	case NK_DROP:
		// No next key: said at once, not after a question
		if (!o->has_next)
			ui_toast(TR(NK_WHY_NO_NEXT, "No next key"));
		else
			nk_ask = nk_row(i);
		break;
	default: nk_ask = NK_STOP; break;
	}
	ui_dirty();
}

// A row confirmed with OK (nk_ask)
static void nk_confirmed(uint8_t row)
{
	if (row == NK_STOP) {
		radio_req_otar(RADIO_OTAR_STOP, 0);
		ui_toast(TR(NK_STOPPED, "OTAR off"));
	} else if (!nk_view()->has_next) {
		ui_toast(TR(NK_WHY_NO_NEXT, "No next key"));
	} else if (row == NK_NOW) {
		radio_req_otar(RADIO_OTAR_NOW, 0);
		ui_toast(TR(NK_CHANGED, "Changed over"));
	} else {
		radio_req_otar(RADIO_OTAR_CLEAR_NEXT, 0);
	}
}

static void nk_enter_typed(void)
{
	const radio_otar_view_t *o = nk_view();
	uint32_t n = 0;
	for (uint8_t i = 0; i < nk_n; i++)
		n = n * 10u + (uint32_t)(nk_digits[i] - '0');
	if (nk_entry == NK_NEXT) {
		if (nk_n == 0 || n > 255u) {
			ui_toast(TR(NK_WHY_ID, "Key IDs go up to 255"));
			return;
		}
		if (o->has_kid && n == o->kid) {
			ui_toast(TR(NK_WHY_SAME, "That key is in use now"));
			return;
		}
		if (!ui_svc_aes_key_there(o->system, (uint8_t)n)) {
			ui_toast(TR(NK_WHY_NO_KEY, "No key with that ID: load or generate it first"));
			return;
		}
		if (nk_mins[nk_when] != 0 && !o->clock_ok)
			nk_when = 0;
		radio_req_otar(RADIO_OTAR_NEXT, nk_next_value((uint8_t)n));
	} else {
		// YYMMDDhhmm
		uint32_t m = 0;
		if (nk_n == 10) {
			const char *d = nk_digits;
#define NK2(i) ((uint8_t)((d[i] - '0') * 10 + (d[(i) + 1] - '0')))
			m = otar_from_civil((uint16_t)(2000u + NK2(0)), NK2(2), NK2(4), NK2(6), NK2(8));
#undef NK2
		}
		if (m == 0) {
			ui_toast(TR(NK_WHY_TIME, "Not a time: YYMMDDhhmm, UTC"));
			return;
		}
		radio_req_otar(RADIO_OTAR_CLOCK, (uint32_t)(OTAR_EPOCH_UNIX + (int64_t)m * 60));
		ui_toast(TR(NK_CLOCK_SET, "Clock set"));
	}
	nk_entry = 0;
}

static bool nk_key(const input_event_t *ev)
{
	if (nk_ask != 0) {
		int yes = otar_ask_key(ev, false);
		if (yes >= 0) {
			uint8_t row = nk_ask;
			nk_ask = 0;
			if (yes)
				nk_confirmed(row);
			ui_dirty();
		}
		return true;
	}
	if (nk_entry == 0)
		return false;
	if (ev->gesture != GESTURE_PRESS)
		return true;
	uint8_t max = nk_entry == NK_NEXT ? 3u : 10u;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
		if (nk_n < max) {
			nk_digits[nk_n++] = (char)('0' + (ev->action - ACT_DIGIT_0));
			nk_digits[nk_n] = '\0';
		}
	} else if (ev->action == ACT_BACK) {
		if (nk_n > 0)
			nk_digits[--nk_n] = '\0';
		else
			nk_entry = 0;
	} else if (ev->action == ACT_SELECT) {
		nk_enter_typed();
	}
	ui_dirty();
	return true;
}

static void nk_enter(void)
{
	nk_why = NULL;
	nk_ask = 0;
	nk_entry = 0;
	nk_when = 0;
}

// ======================= Tools > Net (docs/spec/otar.md 58.1; 5, 6) =======================
// This radio's net. Not in a net: 1 Start a net (this radio net control 1, then its PIN), 2 Join a net (key fill with
// the net control's radio), 3 This radio, 4 Net log. A net control: 1 Roster, 2 Roll call, 3 Rekey, 4 Send, 5 Move net,
// 6 Policy, 7 This radio, 8 Take over, 9 Leave the net, then with no digit Net log (otar.md 50), Positions (53) and,
// while another net control asks, Agree and Refuse (the two-person rule, 51). A member: 1 Roster, 2 Request rekey,
// 3 Net policy, 4 This radio, 5 Leave the net, 6 Send a zone (47.1), 7 Net log. Every row keeps its number whatever
// comes and goes; a take over is a screen of its own (net-takeover)
enum { NET_START, NET_JOIN, NET_THIS, NET_ROSTER, NET_ROLLCALL, NET_REKEYM, NET_SENDM, NET_GO, NET_POLICY,
       NET_TAKE_OVER, NET_LEAVE, NET_REQUEST, NET_ZONE, NET_LOG, NET_POS, NET_FLEET, NET_TP_YES, NET_TP_NO, NET_KEYFILL,
       NET_ROWS };
// A question open on a Net screen (Net, Rekey, Policy; ui.md 2.6), answered on the screen that asked it. Change over
// now (every member that lacks the key loses the net's voice; found on air, a stray key press changed a net over
// before its members had the key), Leave the net (the key pair wiped: rejoining needs a key fill), Take over (a net
// control revoked for good) and Sanitize the net take a held OK; the rest a press. Rekey every and Changeover delay
// show the choice OK sets, which Up and Down step (each press of the row used to set the next choice: a stray digit
// changed the schedule). ASK_NONE: none
enum { ASK_NONE, ASK_CO, ASK_LEAVE, ASK_TAKE_OVER, ASK_WIPE_NET, ASK_SCHED, ASK_CO_DELAY, ASK_MOVE, ASK_CANCEL,
       ASK_GO, ASK_CHAN, ASK_TP_YES, ASK_TP_NO, ASK_LONE, ASK_SURV };
static const uint8_t net_sched_days[] = { 0, OTAR_SCHED_HOURS | 1u, OTAR_SCHED_HOURS | 6u, OTAR_SCHED_HOURS | 12u, 1, 7,
					   30 };	// Rekey every (otar.md 9)
static uint8_t net_ask = ASK_NONE;
// Move the net (otar.md 7.13): the channel picked, until OK or Back on the Net screen's question
static uint16_t net_go_num;
static char net_go_name[CODEPLUG_NAME_LEN + 1];
// Take over asked: the net control it revokes. Rekey every, Changeover delay asked: the choice OK sets, which Up and
// Down step. Sanitize the net: 0 keys only, 1 everything, 2 this radio's own wipe after the others
static uint8_t net_ask_n;
static bool np_after_start;	// Start a net asked: its PIN once the net is made (ui_net_poll)

static bool net_ask_hard(void)
{
	return net_ask == ASK_CO || net_ask == ASK_LEAVE || net_ask == ASK_TAKE_OVER || net_ask == ASK_WIPE_NET ||
	       net_ask == ASK_TP_YES;
}

#if CONFIG_ZONE_SHARE
static void nz_pick_zone(uint32_t to);	// Send a zone (otar.md 47.1), below
#endif

static void net_view_now(ui_net_view_t *n) { ui_svc_net_view(n); }

// Leave the net, Sanitize the net and this radio's own wipe after it (otar.md 40): with a key PIN set, the PIN typed
// first, also on a radio unlocked a moment ago (as a factory reset, key-pin.md 5), then done
static void net_do_leave(void)
{
	ui_svc_net_leave(ui_view());
	ui_toast(TR(NET_LEFT, "Left the net"));
}
static bool wn_whole;	// Sanitize the net: everything (the choice the question showed)
static void net_do_wn(void)
{
	uint8_t r = ui_svc_net_wipe_net(ui_view(), wn_whole);
	if (r == UI_NET_ASKING)
		ui_toast(TR(NET_TP_ASKING, "Asking the other NC to agree"));	// two-person rule (otar.md 51)
	else if (r != UI_NET_OK)
		ui_toast(TR(NET_WHY_BUSY, "Rekey in progress"));
}
static void net_do_wn_self(void)
{
	(void)ui_svc_net_wipe_net_self();
}
static void net_after_pin(void (*fn)(void))
{
#if CONFIG_KEY_PIN
	if (ui_svc_keypin_is_set()) {
		ui_kp_ask_then(fn);
		return;
	}
#endif
	fn();
}

static uint8_t net_rows(uint8_t out[NET_ROWS])
{
	ui_net_view_t n;
	net_view_now(&n);
	uint8_t k = 0;
	if (!n.in_net) {
		out[k++] = NET_START;
		out[k++] = NET_JOIN;
		out[k++] = NET_THIS;	// OTAR on a radio in no net (otar.md 8, phase 1)
		out[k++] = NET_LOG;	// ... and what it did in its last net (50)
#if CONFIG_KEY_FILL
		out[k++] = NET_KEYFILL;	// a key from radio to radio, a net or not (Tools has no Keys row of its own)
#endif
		return k;
	}
	if (n.rank != 0) {
		static const uint8_t nc[] = { NET_ROSTER, NET_ROLLCALL, NET_REKEYM, NET_SENDM, NET_GO, NET_POLICY, NET_THIS,
					      NET_TAKE_OVER, NET_LEAVE, NET_LOG, NET_POS, NET_FLEET };
		for (unsigned j = 0; j < sizeof nc; j++)
			out[k++] = nc[j];
#if CONFIG_KEY_FILL
		out[k++] = NET_KEYFILL;
#endif
		// Another net control asks this one to agree to an action that can't be undone (two-person rule, otar.md
		// 51): the last rows, as they come and go by themselves
		ui_tp_view_t q;
		if (ui_svc_net_tp_question(&q)) {
			out[k++] = NET_TP_YES;
			out[k++] = NET_TP_NO;
		}
		return k;
	}
	static const uint8_t mem[] = { NET_ROSTER, NET_REQUEST, NET_POLICY, NET_THIS, NET_LEAVE };
	for (unsigned j = 0; j < sizeof mem; j++)
		out[k++] = mem[j];
#if CONFIG_ZONE_SHARE
	// A zone to the net or one radio, encrypted (otar.md 47.1): a member's too
	if (!n.removed && (feats() & UI_FEAT_ZONE_SHARE))
		out[k++] = NET_ZONE;
#endif
	out[k++] = NET_LOG;
#if CONFIG_KEY_FILL
	out[k++] = NET_KEYFILL;
#endif
	return k;
}
static uint8_t net_row(uint16_t i)
{
	uint8_t rows[NET_ROWS];
	uint8_t k = net_rows(rows);
	return i < k ? rows[i] : NET_LEAVE;
}
static uint16_t net_count(void)
{
	uint8_t rows[NET_ROWS];
	return net_rows(rows);
}

// The net's channel (otar.md 7.8) as the Net screens name it: its name, else its frequency; "None" when it has none
static void net_chan_name(sbuf_t *b, const otar_chan_t *c)
{
	char name[OTAR_CHAN_NAME + 1];
	memcpy(name, c->name, OTAR_CHAN_NAME);
	name[OTAR_CHAN_NAME] = 0;
	if (c->rx_hz == 0)
		sb_str(b, TR(NET_CHAN_NONE, "None"));
	else if (name[0] != 0)
		sb_str(b, name);
	else
		sb_freq(b, c->rx_hz);
}

// A rekey schedule (net_sched_days): "Off", "6 hours", "30 days"
static void net_sched_text(sbuf_t *b, uint8_t days)
{
	if (days == 0) {
		sb_str(b, TR(NET_OFF, "Off"));
	} else if (days & OTAR_SCHED_HOURS) {
		unsigned h = days & ~OTAR_SCHED_HOURS;
		sb_u32(b, h, 1);
		sb_str(b, h == 1u ? TR(NET_HOUR, " hour") : TR(NET_HOURS, " hours"));
	} else {
		sb_u32(b, days, 1);
		sb_str(b, days == 1u ? TR(NET_DAY, " day") : TR(NET_DAYS, " days"));
	}
}

static void net_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[NET_ROWS] = { TRN(NET_START, "Start a net"), TRN(NET_JOIN, "Join a net"),
						 TRN(NET_THIS_ROW, "This radio"), TRN(NET_MEMBERS, "Roster"),
						 TRN(NET_CHECK, "Roll call"), TRN(NET_REKEY, "Rekey"),
						 TRN(NET_SEND_ROW, "Send"), TRN(NET_GO, "Move net"),
						 TRN(NET_POLICY_ROW, "Policy"), TRN(NET_TAKE_OVER, "Take over"),
						 TRN(NET_LEAVE, "Leave the net"), TRN(NET_REQUEST, "Request rekey"),
						 TRN(NET_ZONE, "Send a zone"), TRN(NET_LOG_ROW, "Net log"),
						 TRN(TRK_KEYS_ROW, "Positions"), TRN(NET_FLEET_ROW, "Fleet status"),
						 TRN(NET_TP_YES, "Agree"), TRN(NET_TP_NO, "Refuse"),
						 TRN(KF_TITLE, "Key fill") };
	uint8_t row = net_row(i);
	str_copy(it->label, sizeof it->label, tr(names[row]));
	if (row == NET_POLICY) {
		ui_net_view_t n;
		net_view_now(&n);
		if (n.rank == 0)	// a member's is read only: what the net control may do to this radio (58.2)
			str_copy(it->label, sizeof it->label, TR(NET_POLICY_MEMBER, "Net policy"));
	}
	item_num(it, (uint16_t)(i + 1u));
}

static void net_fp(sbuf_t *b, const uint8_t fp[3])
{
	char t[KCV_TEXT];
	kcv_text(fp, t);
	sb_str(b, t);
}

// A run's result line on the Net screen: how long ago it ended, from a minute on (the engine drops it after an hour)
static void net_age(sbuf_t *b, uint32_t age_s)
{
	if (age_s < 60u)
		return;
	sb_str_u(b, TR(NET_AGO_SEP, ", "), age_s / 60u);
	sb_str(b, TR(NET_AGO_MIN, " min ago"));
}

static void net_name(sbuf_t *b, uint32_t id);

// "in 5 min", "by hand": when a rekey's changeover falls (the policy's choice), as Policy and Rekey show it
static void net_co_text(sbuf_t *b, uint8_t co)
{
	nk_when_text(b, otar_policy_co_min(co));
}

// Lone worker and survival mode as the net's policy sets them (otar.md 58.6): "Own" (each radio's own setting), "15
// min"; "On", "Low batt". Short: on the DM-32's 240 pixels a longer value cuts the row's name ("Lone ...rker")
static void po_lw_text(sbuf_t *b, uint8_t i)
{
	if (i == 0) {
		sb_str(b, TR(PO_OWN, "Own"));
		return;
	}
	sb_u32(b, otar_policy_lw_min(i), 1);
	sb_str(b, TR(PO_MIN, " min"));
}

static void po_sv_text(sbuf_t *b, uint8_t sv)
{
	sb_str(b, sv == 0 ? TR(PO_OWN, "Own") : sv == 1 ? TR(NET_ON, "On") : TR(PO_LOW_BATT, "Low batt"));
}

// The open question's text, in place of the body's other lines (ui.md 2.6). False: none open
static bool net_ask_body(sbuf_t *b)
{
	if (net_ask == ASK_NONE)
		return false;
	if (net_ask == ASK_CO) {
		const radio_view_t *v = ui_view();
		sb_str_u(b, TR(NET_ASK_CO, "Change over to key "), v->otar.next_kid);
		sb_str(b, TR(NET_ASK_CO_END, "?"));
		sb_chr(b, '\n');
		// Who has it: the rekey run's count when it is the run's key, else not known here
		ui_rekey_view_t r;
		ui_svc_net_rekey_view(&r);
		if (r.on && r.kid == v->otar.next_kid && r.members > 0) {
			sb_u32(b, r.done, 1);
			sb_str_u(b, TR(NET_REKEY_OF, " of "), r.members);
			sb_str(b, TR(NET_REKEY_HAVE_IT, " have it"));
			if (r.done < r.members) {
				sb_line(b, TR(NET_ASK_CO_LOSE, "Others can't hear the net"));
			}
		} else {
			sb_str(b, TR(NET_ASK_CO_UNSURE, "Keys not checked: no roll call"));
		}
	} else if (net_ask == ASK_LEAVE) {
		sb_str(b, TR(NET_ASK_LEAVE, "Leave the net? Rejoining needs a key fill"));
	} else if (net_ask == ASK_TAKE_OVER) {	// "Take over? NC 1 is revoked for good"
		sb_str(b, TR(NET_ASK_TAKE, "Take over? "));
		sb_str_u(b, TR(NET_PEND_NC, "NC "), net_ask_n);
		sb_str(b, TR(NET_ASK_REVOKED, " is revoked for good"));
	} else if (net_ask == ASK_WIPE_NET) {
		// Sanitize the net (otar.md 40): what goes, said plainly; Up/Down picks. Then this radio's own wipe, with who
		// keeps their keys
		ui_wn_view_t w;
		ui_svc_net_wipe_net_view(&w);
		if (net_ask_n == 2u) {
			sb_u32(b, w.failed, 1);
			sb_str(b, w.whole ? TR(NET_WN_KEEP, " unconfirmed: they may still hold keys. Sanitize this radio?") :
				   TR(NET_WN_KEEP_KEYS, " unconfirmed: they may still hold keys. Zeroize this radio?"));
		} else if (net_ask_n == 1u) {
			sb_str(b, TR(NET_WN_ALL, "Sanitize net: every radio's keys, channels and settings. Can't be undone"));
		} else {
			sb_str(b, TR(NET_WN_KEYS, "Zeroize net: every radio's keys. Can't be undone"));
		}
		if (net_ask_n < 2u)
			sb_str(b, TR(NET_WN_PICK, " (Up/Down)"));
	} else if (net_ask == ASK_SCHED) {	// "Rekey every: 6 hours? Up/Down changes it"
		sb_str(b, TR(NET_SCHED, "Rekey every"));
		sb_str(b, ": ");
		net_sched_text(b, net_sched_days[net_ask_n]);
		sb_str(b, TR(NM_ASK_RANK_END, "? Up/Down changes it"));
	} else if (net_ask == ASK_CO_DELAY) {	// "Changeover: in 1 h? Up/Down changes it"
		sb_str(b, TR(PO_CHANGEOVER, "Changeover"));
		sb_str(b, ": ");
		net_co_text(b, net_ask_n);
		sb_str(b, TR(NM_ASK_RANK_END, "? Up/Down changes it"));
	} else if (net_ask == ASK_LONE || net_ask == ASK_SURV) {	// "Lone worker: 15 min? Up/Down changes it"
		sb_str(b, net_ask == ASK_LONE ? TR(SET_LABEL_LONE, "Lone worker") : TR(SET_LABEL_SURVIVAL, "Survival mode"));
		sb_str(b, ": ");
		if (net_ask_n == 0)
			sb_str(b, TR(PO_OWN_LONG, "each radio's own"));
		else if (net_ask == ASK_LONE)
			po_lw_text(b, net_ask_n);
		else
			sb_str(b, net_ask_n == 1 ? TR(NET_ON, "On") : TR(SET_VALUE_SURV_AUTO, "At low battery"));
		sb_str(b, TR(NM_ASK_RANK_END, "? Up/Down changes it"));
	} else if (net_ask == ASK_MOVE || net_ask == ASK_CANCEL) {
		ui_rekey_view_t r;
		ui_svc_net_rekey_view(&r);
		sb_str_u(b, TR(NET_REKEY_TO, "Key "), r.kid);
		if (net_ask == ASK_MOVE) {
			ui_pol_view_t p;
			ui_svc_net_policy_view(&p);
			sb_str(b, TR(NET_ASK_MOVE, ": changeover "));
			nk_when_text(b, p.co_min);
			sb_str(b, TR(NET_ASK_MOVE_END, "? Every member is told"));
		} else {
			sb_str(b, TR(NET_ASK_CANCEL, ": cancel it? Every member drops it"));
		}
	} else if (net_ask == ASK_TP_YES || net_ask == ASK_TP_NO) {
		// "NC 4678512 asks: Sanitize 4674131. Can't be undone. Agree?"
		ui_tp_view_t q;
		if (ui_svc_net_tp_question(&q)) {
			sb_str(b, TR(NET_PEND_NC, "NC "));
			net_name(b, q.from);
			sb_str(b, TR(NET_TP_ASKS, " asks: "));
			sb_str(b, q.action == UI_TPA_SANITIZE_NET ? TR(NET_WIPE_NET, "Sanitize the net") :
				  q.action == UI_TPA_ZEROIZE_NET ? TR(NET_TP_ZEROIZE_NET, "Zeroize the net") :
				  q.action == UI_TPA_KILL ? TR(NL_KILL, "Kill ") : TR(NL_SANITIZE, "Sanitize "));
			if (q.action == UI_TPA_SANITIZE || q.action == UI_TPA_KILL)
				net_name(b, q.target);
			sb_str(b, net_ask == ASK_TP_YES ? TR(NET_TP_AGREE_Q, ". Can't be undone. Agree?") :
				  TR(NET_TP_REFUSE_Q, ". Refuse?"));
		}
	} else if (net_ask == ASK_GO) {
		sb_str(b, TR(NET_ASK_GO, "Move the net to "));
		sb_str(b, net_go_name);
		sb_str(b, TR(NET_ASK_GO_END, "? Every member goes, then this radio"));
	} else if (net_ask == ASK_CHAN) {
		otar_chan_t here;
		memset(&here, 0, sizeof here);
		const radio_view_t *v = ui_view();
		here.rx_hz = v->ch.rx_hz;
		size_t nl = strlen(v->ch.name);
		memcpy(here.name, v->ch.name, nl < OTAR_CHAN_NAME ? nl : OTAR_CHAN_NAME);
		sb_str(b, TR(NET_ASK_CHAN, "Make "));
		net_chan_name(b, &here);
		sb_str(b, TR(NET_ASK_CHAN_END, " the net's channel? Every member is told"));
	}
	return true;
}

// A zone going out (otar.md 47.4): "Sending zone OPS: 1 of 3"
static void net_zone_text(sbuf_t *b)
{
#if CONFIG_ZONE_SHARE
	ui_nz_view_t zv;
	ui_svc_net_zone_view(&zv);
	if (zv.on) {
		sb_line(b, TR(NZ_SENDING_ZONE, "Sending zone "));
		sb_str(b, zv.name);
		sb_str_u(b, ": ", zv.done);
		sb_str_u(b, TR(NET_REKEY_OF, " of "), zv.total);
	}
#else
	(void)b;
#endif
}

// The runs the net control's Net and Send screens follow: the roster, the net's channel or a move, the policy, the
// time. Each "sending" while it goes, then its result for an hour
static void net_runs_text(sbuf_t *b)
{
	net_zone_text(b);
	ui_roster_view_t r;
	ui_svc_net_roster_view(&r);
	if (r.on || r.done) {
		sb_chr(b, '\n');
		if (r.move)
			sb_str(b, r.on ? TR(NET_GO_ON, "Move: telling, ") : TR(NET_GO_DONE, "Move: "));
		else if (r.chan_only)
			sb_str(b, r.on ? TR(NET_CHAN_ON, "Channel: sending, ") : TR(NET_CHAN_DONE, "Channel: "));
		else if (r.pol_only)
			sb_str(b, r.on ? TR(NET_POL_ON, "Policy: sending, ") : TR(NET_POL_DONE, "Policy: "));
		else
			sb_str(b, r.on ? TR(NET_ROSTER_ON, "Roster: sending, ") : TR(NET_ROSTER_DONE, "Roster: "));
		sb_u32(b, r.sent, 1);
		sb_str(b, r.move ? TR(NET_GO_MOVED, " moved") : TR(NET_ROSTER_SENT, " sent"));
		if (r.failed != 0) {
			sb_str_u(b, TR(NET_ROSTER_FAILED, ", no answer "), r.failed);
		}
		if (r.asked != 0) {
			sb_str_u(b, TR(NET_ROSTER_ASKED, ", asked "), r.asked);
		}
		if (r.no_chan != 0) {
			sb_str_u(b, TR(NET_GO_NO_CHAN, ", no channel there "), r.no_chan);
		}
		if (!r.on)
			net_age(b, r.age_s);
	}
	ui_time_view_t tv;
	ui_svc_net_time_view(&tv);
	if (tv.shown) {	// Send the time: how many members' radios took it
		sb_chr(b, '\n');
		sb_str_u(b, tv.on ? TR(NET_TIME_ON, "Time: sending, ") : TR(NET_TIME_DONE, "Time: "), tv.sent);
		sb_str(b, TR(NET_TIME_SENT_N, " delivered"));
		if (tv.failed != 0) {
			sb_str_u(b, TR(NET_TIME_FAILED, ", not delivered "), tv.failed);
		}
		if (!tv.on)
			net_age(b, tv.age_s);
	}
}

static const char *net_body(void)
{
	ui_net_view_t n;
	net_view_now(&n);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (n.starting) {
		sb_str_u(&b, TR(KF_BODY_PRESS_KEYS, "Press keys at random: "), n.presses);
		return id_body;
	}
	if (net_ask_body(&b))
		return id_body;
	const radio_view_t *rv = ui_view();
	if (n.in_net) {
		sb_str(&b, TR(NET_NET, "Net "));
		sb_hex(&b, n.net_id, 4);
		if (n.rank != 0) {
			sb_str_u(&b, TR(NET_AS_NC, ": net control "), n.rank);
		} else {
			sb_str(&b, TR(NET_AS_MEMBER, ": member"));
		}
		if (n.removed) {	// a net control revoked this radio (otar.md 7.5)
			sb_chr(&b, '\n');
			sb_str(&b, TR(NET_REMOVED, "Revoked"));
		} else {
			// Tuned away from the net's channel (otar.md 7.8): nothing of the net is heard here, so say where it is,
			// first (a small screen shows two lines of this)
			if (!ui_svc_net_on_chan(rv)) {
				sb_line(&b, TR(NET_AWAY, "The net is on "));
				net_chan_name(&b, &n.chan);
			}
			// A member without its net's key (key updates off, or the key not stored, on the net's channel): said,
			// with what helps. Found on the bench: a radio whose key store another firmware emptied showed nothing
			bool no_key = n.rank == 0 && n.hello != UI_HELLO_ASKING && n.hello != UI_HELLO_CURRENT &&
				      n.hello != UI_HELLO_HELD &&
				      (!rv->otar.on || (ui_home_no_key(rv) && rv->ch.system == rv->otar.system &&
							ui_svc_net_on_chan(rv)));
			if (n.rank == 0 && n.hello == UI_HELLO_REJOIN) {	// 32,767 rekeys or more behind (otar.md 36)
				sb_chr(&b, '\n');
				sb_str(&b, TR(NET_REJOIN, "Join the net again"));
			} else if (n.rank == 0 && n.hello == UI_HELLO_HELD) {	// key expiry's hold (otar.md 46)
				sb_line(&b, TR(NET_HELLO_HELD, "Held: ask NC to approve"));
			} else if (no_key) {
				sb_line(&b, n.has_key ? TR(NET_NO_TRAFFIC_KEY, "No key: request rekey") : TR(NET_REJOIN, "Join the net again"));
			} else if (n.rank == 0 && n.hello != UI_HELLO_NONE) {	// its request for keys (otar.md 9)
				sb_chr(&b, '\n');
				sb_str(&b, n.hello == UI_HELLO_ASKING ? TR(NET_HELLO_ASKING, "Requesting rekey") :
					   n.hello == UI_HELLO_CURRENT ? TR(NET_HELLO_CURRENT, "Key up to date") :
					   TR(NET_HELLO_GOT, "Key received"));
			}
		}
	} else {
		sb_str(&b, TR(NET_NOT_IN, "Not in a net"));
	}
	bool nc = n.in_net && n.rank != 0;
	// A net control: what waits or goes wrong first (a small screen shows two lines), then what is going out, then its
	// header's key in use and next rekey (otar.md 58.1)
	if (nc && n.run_wait != 0) {
		// A new key was going out when this radio restarted, and it can't go on (otar.md 35): not left unsaid
		sb_chr(&b, '\n');
		sb_str(&b, n.run_wait == 1 ? TR(NET_RUN_WAIT, "Rekey waits: go to the net channel") :
			   TR(NET_RUN_LOST, "Rekey lost: rekey again"));
	}
	// A key switch by the clock and no clock (a restart without GPS): it waits for one, or for a member's proof (38),
	// or for Change over now; until 2026-11-29 nothing said so (the review's O1)
	const radio_otar_view_t *ov = &rv->otar;
	if (nc && ov->has_next && ov->by_clock && !ov->clock_ok) {
		sb_line(&b, TR(NET_WAIT_CLOCK, "Waiting for a clock"));
	}
	// Sanitize the net's progress (otar.md 40): "Sanitizing: 2 of 3 done", then who didn't answer
	ui_wn_view_t w;
	ui_svc_net_wipe_net_view(&w);
	if (nc && (w.on || w.tried)) {
		sb_line(&b, TR(NET_WN_DONE, "Sanitizing: "));
		sb_u32(&b, w.wiped, 1);
		sb_str_u(&b, TR(NET_REKEY_OF, " of "), w.total);
		sb_str(&b, TR(NET_WN_OF_DONE, " done"));
		if (w.failed != 0) {
			sb_str_u(&b, TR(NET_WN_UNCONFIRMED, ", unconfirmed "), w.failed);
		}
		for (unsigned j = 0; j < UI_WN_SHOW && j < w.failed; j++) {
			sb_chr(&b, '\n');
			sb_u32(&b, w.no_ans[j], 1);
			sb_str(&b, TR(NET_WN_NO_ANSWER, ": unconfirmed"));
		}
	}
	if (nc)
		net_runs_text(&b);
	if (nc && rv->otar.on) {
		sb_line(&b, TR(NK_KEY, "In use: key "));
		sb_u32(&b, rv->otar.kid, 1);
	}
	if (nc && n.sched_held) {
		// Due, and held back by a next key not changed over yet (otar.md 32): the schedule stood still, nothing said
		sb_line(&b, TR(NET_SCHED_HELD, "Rekey due: change over first"));
	} else if (nc && n.sched_days != 0 && n.sched_at != 0) {
		sb_line(&b, TR(NET_SCHED_NEXT, "Next rekey: "));
		nk_time(&b, n.sched_at, true);
	}
	if (n.in_net && !nc)
		net_zone_text(&b);	// a member's zone going out (a net control's is in net_runs_text)
	sb_chr(&b, '\n');
	if (n.has_key) {
		sb_str(&b, TR(NET_THIS_RADIO, "This radio: "));
		net_fp(&b, n.fp);
	} else {
		sb_str(&b, TR(NET_NO_KEY, "No key pair yet"));
	}
	return id_body;
}

static const char *net_hint(void)
{
	return net_ask != ASK_NONE ? otar_ask_hint(net_ask_hard()) : TR(HINT_OK_PICK_BACK, "OK pick  Back");
}

// A question confirmed with OK (net_ask)
static void net_confirmed(uint8_t ask)
{
	const radio_view_t *v = ui_view();
	if (ask == ASK_CO) {
		switch (ui_svc_net_change_over(v)) {
		case UI_NET_OK: ui_toast(TR(NET_CHANGING, "Changing over")); break;
		case UI_NET_NOT_NC: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		case UI_NET_NO_TG: ui_toast(TR(NET_WHY_TG, "Needs a talkgroup as the target")); break;
		default: ui_toast(TR(NET_WHY_NO_NEXT, "No new key to change over to")); break;
		}
	} else if (ask == ASK_LEAVE) {
		net_after_pin(net_do_leave);
	} else if (ask == ASK_WIPE_NET) {
		wn_whole = net_ask_n == 1u;
		net_after_pin(net_ask_n == 2u ? net_do_wn_self : net_do_wn);
	} else if (ask == ASK_TAKE_OVER) {
		uint8_t lost = 0;
		uint8_t r = ui_svc_net_take_over(v, &lost);
		if (r == UI_NET_OK)
			ui_toast(TR(NET_TOOK_OVER, "Take over sent: rekey now"));
		else if (r == UI_NET_BUSY)
			ui_toast(TR(NET_WHY_BUSY, "Rekey in progress"));
		else
			ui_toast(TR(NET_WHY_NO_LOST, "No higher net control to take over from"));
	} else if (ask == ASK_TP_YES || ask == ASK_TP_NO) {
		uint8_t r = ui_svc_net_tp_answer(v, ask == ASK_TP_YES);
		ui_toast(r == UI_NET_OK ? (ask == ASK_TP_YES ? TR(NET_TP_AGREED, "Agreed") : TR(NET_TP_REFUSED, "Refused")) :
			 r == UI_NET_BUSY ? TR(TOAST_BUSY_SAVING, "Busy saving: try again") :
			 TR(NET_TP_GONE, "The question has gone"));
	} else if (ask == ASK_SCHED) {
		// By the clocks: without one nothing is changed (Off needs none)
		if (ui_svc_net_set_schedule(v, net_sched_days[net_ask_n]) == UI_NET_NO_CLOCK)
			ui_toast(TR(NK_WHY_CLOCK, "No clock: set it, or wait for GPS"));
	} else if (ask == ASK_CO_DELAY) {
		ui_pol_view_t p;
		ui_svc_net_policy_view(&p);
		if (ui_svc_net_set_policy(v, p.flags, net_ask_n) == UI_NET_OK)
			ui_toast(TR(NET_CHAN_SENDING, "Telling every member"));
		else
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
	} else if (ask == ASK_LONE || ask == ASK_SURV) {
		ui_pol_view_t p;
		ui_svc_net_policy_view(&p);
		if (ui_svc_net_set_opts(v, ask == ASK_LONE ? net_ask_n : p.lw, ask == ASK_SURV ? net_ask_n : p.sv) == UI_NET_OK)
			ui_toast(TR(NET_CHAN_SENDING, "Telling every member"));
		else
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
	} else if (ask == ASK_MOVE || ask == ASK_CANCEL) {
		ui_pol_view_t p;
		ui_svc_net_policy_view(&p);
		uint8_t r = ask == ASK_MOVE ? ui_svc_net_move(v, p.co_min) : ui_svc_net_cancel_change(v);
		if (r == UI_NET_OK)
			ui_toast(TR(NET_CHAN_SENDING, "Telling every member"));
		else if (r == UI_NET_NO_CLOCK)
			ui_toast(TR(NK_WHY_CLOCK, "No clock: set it, or wait for GPS"));
		else if (r == UI_NET_NOT_NC)
			ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that"));
		else if (r == UI_NET_NOT_FIRST)
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		else if (r == UI_NET_TOO_LATE)
			ui_toast(TR(NET_WHY_TOO_LATE, "Too close to the changeover"));
		else
			ui_toast(TR(NET_NO_REKEY, "No rekey in progress"));
	} else if (ask == ASK_GO) {
		switch (ui_svc_net_move_net(v, net_go_num)) {
		case UI_NET_OK: ui_toast(TR(NET_GO_SENDING, "Moving the net")); break;
		case UI_NET_NOT_AES: ui_toast(TR(NET_WHY_GO_AES, "Needs an AES channel on the net's keys")); break;
		case UI_NET_NOT_MANAGED: ui_toast(TR(NET_WHY_MANAGE, "Turn on OTAR first")); break;
		case UI_NET_NOT_FIRST: ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control")); break;
		case UI_NET_BUSY: ui_toast(TR(NET_WHY_CHAN_BUSY, "Busy: a rekey or the roster is going out")); break;
		default: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		}
	} else if (ask == ASK_CHAN) {
		switch (ui_svc_net_set_channel(v)) {
		case UI_NET_OK: ui_toast(TR(NET_CHAN_SENDING, "Telling every member")); break;
		case UI_NET_NOT_DMR: ui_toast(TR(NET_WHY_CHAN_DMR, "Needs a DMR channel")); break;
		case UI_NET_NOT_FIRST: ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control")); break;
		case UI_NET_BUSY: ui_toast(TR(NET_WHY_CHAN_BUSY, "Busy: a rekey or the roster is going out")); break;
		default: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		}
	}
}

// The keys of a Net screen while a question is open (true: taken). Only OK says yes (held, for what can't be undone):
// a digit (SF_NUMBERED picks rows) or any other key never does. Up and Down step a choice before OK
static bool net_ask_handle(const input_event_t *ev)
{
	if (net_ask == ASK_NONE)
		return false;
	bool step = ev->action == ACT_NAV_UP || ev->action == ACT_NAV_DOWN || ev->action == ACT_ENC_STEP;
	bool press = ev->gesture == GESTURE_PRESS || ev->action == ACT_ENC_STEP;
	if (step && (net_ask == ASK_SCHED || net_ask == ASK_CO_DELAY || net_ask == ASK_LONE || net_ask == ASK_SURV ||
		     (net_ask == ASK_WIPE_NET && net_ask_n < 2u))) {
		if (press) {
			if (net_ask == ASK_SCHED)
				net_ask_n = (uint8_t)((net_ask_n + 1u) % sizeof net_sched_days);
			else if (net_ask == ASK_CO_DELAY)
				net_ask_n = (uint8_t)((net_ask_n + 1u) % OTAR_POL_CO_N);
			else if (net_ask == ASK_LONE)
				net_ask_n = (uint8_t)((net_ask_n + 1u) % OTAR_POL_LW_N);
			else if (net_ask == ASK_SURV)
				net_ask_n = (uint8_t)((net_ask_n + 1u) % OTAR_POL_SV_N);
			else
				net_ask_n ^= 1u;	// Sanitize the net: keys only or everything (otar.md 40)
			ui_dirty();
		}
		return true;
	}
	int yes = otar_ask_key(ev, net_ask_hard());
	if (yes >= 0) {
		uint8_t ask = net_ask;
		net_ask = ASK_NONE;
		if (yes)
			net_confirmed(ask);
		ui_dirty();
	}
	return true;
}

// Request rekey (otar.md 9), from the Net screen and from This radio's Turn on OTAR when the key isn't stored: what
// came of it, said (and returned, for a screen that says it in its body too)
static const char *net_ask_key(const radio_view_t *v)
{
	const char *t;
	switch (ui_svc_net_request_keys(v)) {
	case UI_NET_OK: t = TR(NET_HELLO_ASKING, "Requesting rekey"); break;
	case UI_NET_NOT_AES: t = TR(NET_WHY_GO_AES, "Needs an AES channel on the net's keys"); break;
	case UI_NET_REJOIN: t = TR(NET_REJOIN, "Join the net again"); break;
	case UI_NET_BUSY: t = TR(NM_INV_BUSY, "Still asking"); break;
	default: t = TR(NM_WHY_MEMBER, "Not for this radio"); break;
	}
	ui_toast(t);
	return t;
}

static void policy_open(void);

static void net_select(uint16_t i, bool hold)
{
	(void)hold;
	const radio_view_t *v = ui_view();
	uint32_t own = v->dmr.own_id != 0 ? v->dmr.own_id : (uint32_t)ui_svc_setting_get(UI_SET_DMR_ID);
	switch (net_row(i)) {
	case NET_START:
		if (own == 0) {
			ui_toast(TR(KF_WHY_NO_DMR_ID, "Set this radio's DMR ID first"));
			break;
		}
		ui_svc_net_start(own);
		np_after_start = true;	// its PIN once it is made (otar.md 58.3, ui_net_poll)
		break;
	case NET_JOIN: ui_kf_open(UI_KF_JOIN, 0); break;
	case NET_THIS: ui_push(SCR_NET_KEYS, 0); break;
#if CONFIG_KEY_FILL
	case NET_KEYFILL: ui_push(SCR_KEY_FILL_MENU, 0); break;
#endif
	case NET_ROSTER: ui_push(SCR_NET_MEMBERS, 0); break;
	case NET_REKEYM: ui_push(SCR_NET_REKEY, 0); break;
	case NET_SENDM: ui_push(SCR_NET_SEND, 0); break;
	case NET_POLICY: policy_open(); break;
#if CONFIG_ZONE_SHARE
	case NET_ZONE: nz_pick_zone(0); break;	// the zone, then to whom (otar.md 47.1)
#endif
	case NET_LOG: (void)ui_svc_net_log_open(); ui_push(SCR_NET_LOG, 0); break;
	case NET_POS: ui_push(SCR_NET_POS, 0); break;
	case NET_TP_YES: net_ask = ASK_TP_YES; break;	// two-person rule (otar.md 51): held OK agrees
	case NET_TP_NO: net_ask = ASK_TP_NO; break;
	case NET_TAKE_OVER: {
		// The net control it would revoke. None (on the senior net control too): said at once, not after a question
		net_ask_n = ui_svc_net_take_over_who();
		if (net_ask_n == 0)
			ui_toast(TR(NET_WHY_NO_LOST, "No higher net control to take over from"));
		else
			net_ask = ASK_TAKE_OVER;
		break;
	}
	case NET_LEAVE: net_ask = ASK_LEAVE; break;
	case NET_FLEET:
		// Running: its progress shows; done: asked again (otar.md 59)
		switch (ui_svc_net_fleet(v)) {
		case UI_NET_OK:
		case UI_NET_BUSY: ui_push(SCR_NET_FLEET, 0); break;
		case UI_NET_NO_MEMBER: ui_toast(TR(NET_NO_MEMBERS, "No members")); break;
		default: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		}
		break;
	case NET_ROLLCALL:
		// Running: its progress shows; done: checked again
		switch (ui_svc_net_rollcall(v)) {
		case UI_NET_OK:
		case UI_NET_BUSY: ui_push(SCR_NET_ROLLCALL, 0); break;
		case UI_NET_NO_MEMBER: ui_toast(TR(NET_NO_MEMBERS, "No members")); break;
		default: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		}
		break;
	case NET_GO:
		if (!v->otar.on)
			ui_toast(TR(NET_WHY_MANAGE, "Turn on OTAR first"));
		else
			ui_push(SCR_NET_GO, 0);
		break;
	case NET_REQUEST:
		net_ask_key(v);
		break;
	default: break;
	}
	ui_dirty();
}

static bool net_key(const input_event_t *ev)
{
	ui_net_view_t n;
	net_view_now(&n);
	if (n.starting) {
		if (ev->gesture == GESTURE_PRESS && ev->action == ACT_BACK) {
			ui_svc_net_cancel_start();
			np_after_start = false;
			ui_dirty();
		}
		return true;	// every other key is a random key press for the pool (ui.c)
	}
	return net_ask_handle(ev);
}

static void net_enter(void)
{
	net_ask = ASK_NONE;
}

// ======================= Net > Rekey (otar.md 58.1, 9, 7.9) =======================
// 1 Rekey now (its changeover the policy's delay), 2 Rekey status, 3 Change over now; while a rekey runs 4 Move
// changeover and 5 Cancel rekey, the last rows, so nothing above them moves when a run starts or ends by itself
enum { RK_NOW, RK_STATUS, RK_CO, RK_MOVE, RK_CANCEL };

static bool rk_run_open(void)
{
	ui_rekey_view_t rk;
	ui_svc_net_rekey_view(&rk);
	return rk.on && !rk.cancel && rk.presses == 0;
}

static uint16_t rk_count(void)
{
	return rk_run_open() ? 5u : 3u;
}

static void rk_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[] = { TRN(NET_REKEY_NOW, "Rekey now"), TRN(NET_STATUS, "Rekey status"),
					 TRN(NET_CHANGE_OVER, "Change over now"), TRN(NET_MOVE, "Move changeover"),
					 TRN(NET_CANCEL, "Cancel rekey") };
	str_copy(it->label, sizeof it->label, tr(names[i < 5u ? i : 0u]));
	item_num(it, (uint16_t)(i + 1u));
}

static const char *rk_body(void)
{
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (net_ask_body(&b))
		return id_body;
	ui_pol_view_t p;
	ui_svc_net_policy_view(&p);
	sb_str(&b, TR(PO_CHANGEOVER, "Changeover"));
	sb_str(&b, ": ");
	net_co_text(&b, p.co);
	sb_chr(&b, '\n');
	ui_rekey_view_t r;
	ui_svc_net_rekey_view(&r);
	if (!r.on) {
		sb_str(&b, TR(NET_NO_REKEY, "No rekey in progress"));
	} else {
		sb_str_u(&b, TR(NET_REKEY_TO, "Key "), r.kid);
		sb_str_u(&b, TR(NET_REKEY_HAVE, ": "), r.done);
		sb_str_u(&b, TR(NET_REKEY_OF, " of "), r.members);
		sb_str(&b, TR(NET_REKEY_HAVE_IT, " have it"));
	}
	return id_body;
}

static void rk_select(uint16_t i, bool hold)
{
	(void)hold;
	const radio_view_t *v = ui_view();
	switch (i) {
	case RK_NOW: {
		ui_pol_view_t p;
		ui_svc_net_policy_view(&p);
		switch (ui_svc_net_rekey(v, p.co_min)) {
		case UI_NET_OK: ui_push(SCR_NET_STATUS, 0); break;
		case UI_NET_NOT_NC: ui_toast(TR(NET_WHY_NC_ONLY, "Only a net control does that")); break;
		case UI_NET_NOT_MANAGED: ui_toast(TR(NET_WHY_MANAGE, "Turn on OTAR first")); break;
		case UI_NET_NO_KID: ui_toast(TR(NET_WHY_NO_KID, "No free key ID")); break;
		default: ui_toast(TR(NET_WHY_BUSY, "Rekey in progress")); break;
		}
		break;
	}
	case RK_STATUS: ui_push(SCR_NET_STATUS, 0); break;
	case RK_CO:
		// Nothing to change over to: said at once, not after a question
		if (!v->otar.on || !v->otar.has_next)
			ui_toast(TR(NET_WHY_NO_NEXT, "No new key to change over to"));
		else
			net_ask = ASK_CO;
		break;
	default:
		// Listed while a rekey runs: in the moment it ended, said at once, no question
		if (rk_run_open())
			net_ask = i == RK_MOVE ? ASK_MOVE : ASK_CANCEL;
		else
			ui_toast(TR(NET_NO_REKEY, "No rekey in progress"));
		break;
	}
	ui_dirty();
}

// ======================= Net > Send (otar.md 58.1) =======================
// 1 Send roster, 2 Send the time, 3 Send a zone (otar.md 47.1, where zone sharing is built in)
enum { SND_ROSTER, SND_TIME, SND_ZONE, SND_ROWS };

static uint16_t snd_count(void)
{
#if CONFIG_ZONE_SHARE
	if (feats() & UI_FEAT_ZONE_SHARE)
		return SND_ROWS;
#endif
	return SND_ZONE;
}

static void snd_item(uint16_t i, ui_item_t *it)
{
	str_copy(it->label, sizeof it->label, i == SND_ROSTER ? TR(NET_ROSTER, "Send roster") :
		 i == SND_TIME ? TR(NET_TIME, "Send the time") : TR(NET_ZONE, "Send a zone"));
	item_num(it, (uint16_t)(i + 1u));
}

static const char *snd_body(void)
{
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	net_runs_text(&b);
	return id_body[0] == '\n' ? id_body + 1 : id_body;
}

static void snd_select(uint16_t i, bool hold)
{
	(void)hold;
	const radio_view_t *v = ui_view();
	if (i == SND_ZONE) {
#if CONFIG_ZONE_SHARE
		nz_pick_zone(0);	// the zone, then to whom (otar.md 47.1)
#endif
	} else if (i == SND_ROSTER) {
		if (ui_svc_net_roster_send(0) == UI_NET_OK)
			ui_toast(TR(NET_ROSTER_SENDING, "Sending the roster"));
		else
			ui_toast(TR(NET_WHY_BUSY, "Rekey in progress"));
	} else {
		switch (ui_svc_net_send_time(v)) {
		case UI_NET_OK: ui_toast(TR(NET_TIME_SENT, "Sending the time")); break;
		case UI_NET_NO_TG: ui_toast(TR(NET_WHY_TG, "Needs a talkgroup as the target")); break;
		case UI_NET_BUSY: ui_toast(TR(NET_TIME_BUSY, "The time is being sent")); break;
		default: ui_toast(TR(NET_WHY_TIME_GPS, "No GPS time to send")); break;	// GPS only (otar.md 47)
		}
	}
	ui_dirty();
}

// ======================= The net PIN (otar.md 58.3) =======================
// arg NP_ASK: typed to change Policy or to Sanitize the net, then np_then. NP_NEW: a new PIN typed twice (at Start a
// net, on a net with none, after the old one for Change PIN). NP_OLD: Change PIN's old PIN first, then NP_NEW in this
// screen's place. 8 digits shown as stars; Back takes the last one back, and with none typed leaves
enum { NP_ASK, NP_NEW, NP_OLD };
static char np_pin[OTAR_PIN_LEN], np_pin2[OTAR_PIN_LEN];
static uint8_t np_len, np_len1;	// digits in the entry typed; NP_NEW: the first entry's, once OK took it
static void (*np_then)(void);	// the right PIN, or a new one set: this, back on the screen under it
static char np_text[72];
static char np_toast[48];

static void np_forget(void)
{
	memset(np_pin, 0, sizeof np_pin);
	memset(np_pin2, 0, sizeof np_pin2);
	np_len = np_len1 = 0;
}

static void np_open(uint8_t mode, void (*then)(void))
{
	np_forget();
	np_then = then;
	ui_push(SCR_NET_PIN, mode);
}

static char *np_entry(void)
{
	return ui_frame()->arg == NP_NEW && np_len1 > 0 ? np_pin2 : np_pin;
}

static uint16_t np_count(void) { return 1; }

static void np_item(uint16_t i, ui_item_t *it)
{
	(void)i;
	uint16_t mode = ui_frame()->arg;
	str_copy(it->label, sizeof it->label, mode == NP_ASK ? TR(KP_LABEL_PIN, "PIN") :
		 mode == NP_OLD ? TR(NP_LABEL_OLD, "Old PIN") :
		 np_len1 == 0 ? TR(KP_LABEL_NEW, "New PIN") : TR(KP_LABEL_AGAIN, "Again"));
	uint8_t k = 0;
	for (; k < np_len; k++)
		it->value[k] = '*';
	if (np_len < OTAR_PIN_LEN)
		it->value[k++] = '_';
	it->value[k] = 0;
	it->flags |= UI_ITEM_EDIT;
}

// "30 s", "2 min": a wait, rounded up
static void np_wait_text(sbuf_t *b, uint32_t ms)
{
	uint32_t s = (ms + 999u) / 1000u;
	if (s < 120u) {
		sb_u32(b, s, 1);
		sb_str(b, TR(KP_UNIT_S, " s"));
	} else {
		sb_u32(b, (s + 59u) / 60u, 1);
		sb_str(b, TR(KP_UNIT_MIN, " min"));
	}
}

static const char *np_body(void)
{
	sbuf_t b;
	sb_init(&b, np_text, sizeof np_text);
	uint16_t mode = ui_frame()->arg;
	uint32_t wait = mode != NP_NEW ? ui_svc_net_pin_wait_ms() : 0u;
	if (wait != 0) {
		sb_str(&b, TR(KP_BODY_WAIT, "Too many wrong PINs. Wait "));
		np_wait_text(&b, wait);
	} else if (mode == NP_ASK) {
		sb_str(&b, TR(NP_BODY_ASK, "Type the net PIN, then OK"));
	} else if (mode == NP_OLD) {
		sb_str(&b, TR(NP_BODY_OLD, "Type the old net PIN, then OK"));
	} else {
		sb_str(&b, np_len1 == 0 ? TR(NP_BODY_NEW, "New net PIN: 8 digits, then OK. Asked to change the net's policy") :
			   TR(KP_BODY_AGAIN, "Type the PIN again, then OK"));
	}
	return np_text;
}

static const char *np_title(void)
{
	return TR(NP_TITLE, "Net PIN");
}

static const char *np_hint(void)
{
	return TR(KP_HINT_TYPE, "0-9 type  OK  Back");
}

// The right PIN (or a new one set): back to the screen under this one, then what it was asked for
static void np_done(void)
{
	void (*then)(void) = np_then;
	np_then = NULL;
	np_forget();
	ui_pop();
	if (then != NULL)
		then();
}

static void np_select(uint16_t i, bool hold)
{
	(void)i;
	(void)hold;
	uint16_t mode = ui_frame()->arg;
	if (np_len != OTAR_PIN_LEN) {
		ui_toast(TR(NP_TOAST_DIGITS, "The net PIN has 8 digits"));
		return;
	}
	if (mode == NP_NEW) {
		if (np_len1 == 0) {
			np_len1 = np_len;
			np_len = 0;
			ui_dirty();
			return;
		}
		bool same = memcmp(np_pin, np_pin2, OTAR_PIN_LEN) == 0;
		uint8_t r = same ? ui_svc_net_pin_set(ui_view(), np_pin, OTAR_PIN_LEN) : UI_NET_BAD_PIN;
		np_forget();
		if (!same) {
			ui_toast(TR(KP_TOAST_DIFFER, "Not the same: type the PIN again"));
		} else if (r != UI_NET_OK) {
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		} else {
			np_done();	// first: a screen it opens would clear the toast
			ui_toast(TR(NP_TOAST_SET, "Net PIN set"));
			return;
		}
		ui_dirty();
		return;
	}
	uint32_t wait;
	uint8_t r = ui_svc_net_pin_try(np_pin, OTAR_PIN_LEN, &wait);
	np_forget();
	if (r == UI_NP_RIGHT) {
		if (mode == NP_OLD) {
			ui_frame()->arg = NP_NEW;	// Change PIN: the new one, typed twice, in this screen's place
			ui_frame()->focus = 0;
			ui_dirty();
			return;
		}
		np_done();
		return;
	}
	sbuf_t b;
	sb_init(&b, np_toast, sizeof np_toast);
	if (r == UI_NP_WAIT) {
		sb_str(&b, TR(KP_TOAST_WAIT, "Wait "));
		np_wait_text(&b, wait);
	} else {
		sb_str(&b, TR(KP_TOAST_WRONG, "Wrong PIN"));
		if (wait != 0) {
			sb_str(&b, TR(KP_TOAST_WRONG_WAIT, ". Wait "));
			np_wait_text(&b, wait);
		}
	}
	ui_svc_beep(UI_BEEP_ERROR);
	ui_toast(np_toast);
	ui_dirty();
}

static bool np_key(const input_event_t *ev)
{
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && ev->gesture == GESTURE_PRESS) {
		if (np_len < OTAR_PIN_LEN)
			np_entry()[np_len++] = (char)('0' + (ev->action - ACT_DIGIT_0));
		ui_dirty();
		return true;
	}
	if (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS) {
		if (np_len > 0) {
			np_entry()[--np_len] = 0;	// takes the last digit back
		} else {
			np_forget();	// none typed: leaves, nothing done
			np_then = NULL;
			ui_pop();
		}
		ui_dirty();
		return true;
	}
	return false;
}

static void np_enter(void)
{
	np_len = np_len1 = 0;
}

static const ui_scr_def_t net_pin_screen = {
	.name = "net-pin", .flags = SF_LIST | SF_HINT_FN, .prefix = TR_NONE, .hint_fn = np_hint,
	.count = np_count, .item = np_item, .select = np_select, .title = np_title, .body = np_body, .key = np_key,
	.enter = np_enter,
};

// ======================= Net > Policy (otar.md 58.2) =======================
// The net's standing rules. On the senior net control each row asks for the net PIN first, once per visit (pol_open:
// back on the Net screen it locks again); Sanitize the net asks it again every time. A backup net control's rows show
// the rules, and OK says who sets them. A member's (Net policy) is read only: the net's channel, its schedule and what
// a net control may do to this radio
// Lone worker and survival mode (58.6) came after Change PIN and Sanitize the net, which keep their digits
// Net data (60) came after them, then Remote stun (65.5: before it Remote silence decided stun too)
enum { PO_CHAN, PO_SCHED, PO_CO, PO_ZEROIZE, PO_SILENCE, PO_LOCATE, PO_GPS, PO_PIN, PO_WIPE_NET, PO_LONE, PO_SURV,
       PO_DSLOT, PO_STUN, PO_ROWS };
static const uint8_t po_member_rows[] = { PO_CHAN, PO_SCHED, PO_ZEROIZE, PO_SILENCE, PO_LOCATE, PO_LONE, PO_SURV,
					  PO_DSLOT, PO_STUN };
static bool po_open;		// the PIN typed right on this visit
static uint8_t po_pending;	// the row the PIN was asked for

static bool po_member(void)
{
	ui_net_view_t n;
	net_view_now(&n);
	return n.rank == 0;
}

static uint16_t po_count(void)
{
	return po_member() ? (uint16_t)sizeof po_member_rows : PO_ROWS;
}

static uint8_t po_row(uint16_t i)
{
	if (po_member())
		return i < sizeof po_member_rows ? po_member_rows[i] : PO_CHAN;
	return i < PO_ROWS ? (uint8_t)i : PO_CHAN;
}

static void po_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[PO_ROWS] = { TRN(NET_CHAN, "Net channel"), TRN(NET_SCHED, "Rekey every"),
						TRN(PO_CHANGEOVER, "Changeover"), TRN(NET_REMOTE_WIPE, "Remote zeroize"),
						TRN(NET_REMOTE_SILENCE, "Remote silence"), TRN(NET_SHARE_LOC, "Remote locate"),
						TRN(PO_GPS_TIME, "Send GPS time"), TRN(KP_ROW_CHANGE, "Change PIN"),
						TRN(NET_WIPE_NET, "Sanitize the net"), TRN(SET_LABEL_LONE, "Lone worker"),
						TRN(SET_LABEL_SURVIVAL, "Survival mode"), TRN(PO_DSLOT, "Net data"),
						TRN(NET_REMOTE_STUN, "Remote stun") };
	uint8_t row = po_row(i);
	str_copy(it->label, sizeof it->label, tr(names[row]));
	item_num(it, (uint16_t)(i + 1u));
	ui_net_view_t n;
	net_view_now(&n);
	ui_pol_view_t p;
	ui_svc_net_policy_view(&p);
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	switch (row) {
	case PO_CHAN: net_chan_name(&b, &n.chan); break;
	case PO_SCHED: net_sched_text(&b, p.sched); break;
	case PO_CO: net_co_text(&b, p.co); break;
	case PO_ZEROIZE:
	case PO_SILENCE:
	case PO_STUN:
	case PO_LOCATE: {
		bool on = row == PO_ZEROIZE ? n.remote_wipe : row == PO_SILENCE ? n.remote_silence :
			  row == PO_STUN ? n.remote_stun : n.share_location;
		sb_str(&b, on ? TR(NET_ON, "On") : TR(NET_OFF, "Off"));
		if (n.rank == 0 && ui_svc_net_decides())
			it->flags |= UI_ITEM_DIM;	// set by the net (otar.md 58.2): OK says so
		break;
	}
	case PO_GPS: sb_str(&b, (p.flags & OTAR_POL_NO_GPS_TIME) ? TR(NET_OFF, "Off") : TR(NET_ON, "On")); break;
	case PO_LONE: po_lw_text(&b, p.lw); break;
	case PO_SURV: po_sv_text(&b, p.sv); break;
	case PO_DSLOT: sb_str(&b, p.dslot ? TR(PO_DSLOT_OTHER, "Other slot") : TR(PO_DSLOT_VOICE, "Voice slot")); break;
	case PO_WIPE_NET: {
		ui_wn_view_t w;
		ui_svc_net_wipe_net_view(&w);
		if (w.tried && w.failed != 0)
			str_copy(it->label, sizeof it->label, w.whole ? TR(NET_WN_SELF, "Sanitize this radio") :
				 TR(NET_WN_SELF_KEYS, "Zeroize this radio"));
		if (!n.senior)
			it->flags |= UI_ITEM_DIM;	// the authority's alone (otar.md 40)
		break;
	}
	default: break;
	}
}

static const char *po_body(void)
{
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (net_ask_body(&b))
		return id_body;
	ui_net_view_t n;
	net_view_now(&n);
	if (n.rank == 0) {
		sb_str(&b, TR(NET_CHAN_BY_NC, "Set by the net control"));
	} else if (!n.senior) {
		sb_str(&b, TR(NET_WHY_SENIOR, "Only the senior net control"));
	} else {
		ui_pol_view_t p;
		ui_svc_net_policy_view(&p);
		sb_str(&b, !p.pin_set ? TR(PO_BODY_NO_PIN, "No net PIN: set one") :
			   po_open ? TR(PO_BODY_OPEN, "Every member is told") : TR(PO_BODY_LOCKED, "The net PIN is asked first"));
	}
	if (n.rank != 0)
		net_runs_text(&b);	// a change going out: "Policy: sending, 2 sent"
	return id_body;
}

static void po_do(uint8_t row);
static void po_after_pin(void)
{
	po_open = true;
	po_do(po_pending);
}

static void po_wn_after_pin(void)
{
	ui_wn_view_t w;
	ui_svc_net_wipe_net_view(&w);
	if (w.on) {
		ui_toast(TR(NET_WN_ON, "Sanitizing the net"));
		return;
	}
	net_ask = ASK_WIPE_NET;
	net_ask_n = w.tried && w.failed != 0 ? 2u : 0u;	// 2: this radio's own wipe, the members done
	ui_dirty();
}

// A row on the senior net control, the PIN typed right
static void po_do(uint8_t row)
{
	const radio_view_t *v = ui_view();
	ui_pol_view_t p;
	ui_svc_net_policy_view(&p);
	switch (row) {
	case PO_CHAN:
		if (v->ch.mode != RADIO_MODE_DMR)
			ui_toast(TR(NET_WHY_CHAN_DMR, "Needs a DMR channel"));
		else
			net_ask = ASK_CHAN;
		break;
	case PO_SCHED: {
		// The choice after the one set, to change before OK: nothing is set until then
		unsigned j = 0;
		while (j < sizeof net_sched_days && net_sched_days[j] != p.sched)
			j++;
		net_ask_n = (uint8_t)((j + 1u) % sizeof net_sched_days);
		net_ask = ASK_SCHED;
		break;
	}
	case PO_CO:
		net_ask_n = (uint8_t)((p.co + 1u) % OTAR_POL_CO_N);
		net_ask = ASK_CO_DELAY;
		break;
	case PO_LONE:
		net_ask_n = (uint8_t)((p.lw + 1u) % OTAR_POL_LW_N);
		net_ask = ASK_LONE;
		break;
	case PO_SURV:
		net_ask_n = (uint8_t)((p.sv + 1u) % OTAR_POL_SV_N);
		net_ask = ASK_SURV;
		break;
	case PO_DSLOT: {
		// The net's data on a repeater's other slot (otar.md 60): on only once every member's build can take it
		uint16_t miss = p.dslot ? 0u : ui_svc_net_dslot_missing(v->dmr.own_id);
		if (miss != 0) {
			sbuf_t b;
			sb_init(&b, np_toast, sizeof np_toast);
			sb_u32(&b, miss, 1);
			sb_str(&b, miss == 1 ? TR(PO_DSLOT_MISS_1, " member needs a newer build") :
			       TR(PO_DSLOT_MISS_N, " members need a newer build"));
			ui_toast(np_toast);
		} else if (ui_svc_net_set_policy(v, (uint8_t)(p.flags ^ OTAR_POL_DSLOT), p.co) == UI_NET_OK) {
			ui_toast(TR(NET_CHAN_SENDING, "Telling every member"));
		}
		break;
	}
	case PO_ZEROIZE:
	case PO_SILENCE:
	case PO_STUN:
	case PO_LOCATE:
	case PO_GPS: {
		// A switch: flipped, every radio told
		uint8_t bit = row == PO_ZEROIZE ? OTAR_POL_NO_ZEROIZE : row == PO_SILENCE ? OTAR_POL_NO_SILENCE :
			      row == PO_STUN ? OTAR_POL_NO_STUN : row == PO_LOCATE ? OTAR_POL_NO_LOCATE :
			      OTAR_POL_NO_GPS_TIME;
		if (ui_svc_net_set_policy(v, (uint8_t)(p.flags ^ bit), p.co) == UI_NET_OK)
			ui_toast(TR(NET_CHAN_SENDING, "Telling every member"));
		break;
	}
	default: break;
	}
	ui_dirty();
}

static void po_select(uint16_t i, bool hold)
{
	(void)hold;
	uint8_t row = po_row(i);
	ui_net_view_t n;
	net_view_now(&n);
	if (n.rank == 0) {
		// A member's are read only. Its three permissions are the net's while it is in one; revoked, its own again
		if (row == PO_STUN) {
			ui_toast(TR(NET_SET_BY_NET, "Set by the net"));	// outside a net Remote silence decides (65.5)
		} else if (row == PO_ZEROIZE || row == PO_SILENCE || row == PO_LOCATE) {
			if (ui_svc_net_decides()) {
				ui_toast(TR(NET_SET_BY_NET, "Set by the net"));
			} else if (row == PO_ZEROIZE) {
				ui_svc_net_set_remote_wipe(!n.remote_wipe);
			} else if (row == PO_SILENCE) {
				ui_svc_net_set_remote_silence(!n.remote_silence);
			} else {
				ui_svc_net_set_share_location(!n.share_location);
			}
		} else {
			ui_toast(TR(NET_CHAN_BY_NC, "Set by the net control"));
		}
		ui_dirty();
		return;
	}
	if (!n.senior) {
		ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		return;
	}
	if (row == PO_WIPE_NET) {
		np_open(NP_ASK, po_wn_after_pin);	// asked again, open or not (58.3)
		return;
	}
	if (row == PO_PIN) {
		np_open(NP_OLD, NULL);	// the old PIN first, open or not
		return;
	}
	if (!po_open) {
		po_pending = row;
		np_open(NP_ASK, po_after_pin);
		return;
	}
	po_do(row);
}

static bool po_key(const input_event_t *ev)
{
	return net_ask_handle(ev);
}

static void po_enter(void)
{
	net_ask = ASK_NONE;
	po_open = false;	// once per visit (58.3)
}

// Policy from the Net screen. The senior net control of a net without a PIN (one an older build started) sets one
// first, then Policy opens with it typed
static void po_push_open(void)
{
	ui_push(SCR_NET_POLICY, 0);
	po_open = true;
}

static void policy_open(void)
{
	ui_net_view_t n;
	net_view_now(&n);
	ui_pol_view_t p;
	ui_svc_net_policy_view(&p);
	if (n.rank != 0 && n.senior && !p.pin_set)
		np_open(NP_NEW, po_push_open);
	else
		ui_push(SCR_NET_POLICY, 0);
}

static const ui_scr_def_t net_policy_screen = {
	.name = "net-policy", .flags = SF_LIST | SF_NUMBERED | SF_HINT_FN, .prefix = TRN(NET_POLICY_ROW, "Policy"),
	.hint_fn = net_hint,
	.count = po_count, .item = po_item, .select = po_select, .body = po_body, .key = po_key, .enter = po_enter,
};

static bool rk_key(const input_event_t *ev)
{
	return net_ask_handle(ev);
}

static const ui_scr_def_t net_rekey_screen = {
	.name = "net-rekey", .flags = SF_LIST | SF_NUMBERED | SF_HINT_FN, .prefix = TRN(NET_REKEY, "Rekey"),
	.hint_fn = net_hint,
	.count = rk_count, .item = rk_item, .select = rk_select, .body = rk_body, .key = rk_key, .enter = net_enter,
};

static const ui_scr_def_t net_send_screen = {
	.name = "net-send", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(NET_SEND_ROW, "Send"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = snd_count, .item = snd_item, .select = snd_select, .body = snd_body,
};

// ======================= A take over to answer (otar.md 10, 58.1) =======================
// Shown when one arrives, over whatever screen is open (ui_net_poll): OK held accepts, Back refuses. Keys in its first
// TO_GUARD_MS do nothing: a press meant for the screen under it answers nothing
#define TO_GUARD_MS	1000u
static uint32_t tko_opened;

static uint16_t tko_count(void) { return 0; }
static void tko_item(uint16_t i, ui_item_t *it) { (void)i; (void)it; }

static const char *tko_body(void)
{
	ui_net_view_t n;
	net_view_now(&n);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!n.pend)
		return id_body;
	// "NC 2 says NC 1 is lost. NC 2 takes over? NC 1 is revoked for good"
	sb_str_u(&b, TR(NET_PEND_NC, "NC "), n.pend_from);
	sb_str_u(&b, TR(NET_PEND_SAYS, " says NC "), n.pend_lost);
	sb_str(&b, TR(TO_LOST, " is lost."));
	sb_line(&b, TR(NET_PEND_NC, "NC "));
	sb_u32(&b, n.pend_from, 1);
	sb_str(&b, TR(NET_ASK_ACCEPT, " takes over? "));
	sb_str_u(&b, TR(NET_PEND_NC, "NC "), n.pend_lost);
	sb_str(&b, TR(NET_ASK_REVOKED, " is revoked for good"));
	return id_body;
}

static bool tko_key(const input_event_t *ev)
{
	if ((uint32_t)(hal_millis() - tko_opened) < TO_GUARD_MS)
		return true;
	if (ev->action == ACT_SELECT && ev->gesture == GESTURE_LONG) {
		// Busy: a roster write is under way, nothing was done and the take over still waits
		uint8_t r = ui_svc_net_accept(true);
		if (r == UI_NET_OK) {
			ui_pop();
			ui_toast(TR(NET_ACCEPTED, "Take over accepted"));
		} else if (r == UI_NET_BUSY) {
			ui_toast(TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
		}
		ui_dirty();
		return true;
	}
	if (ev->gesture != GESTURE_PRESS)
		return true;
	if (ev->action == ACT_BACK) {
		(void)ui_svc_net_accept(false);
		ui_pop();
		ui_toast(TR(NET_REFUSED, "Take over refused"));
	} else if (ev->action == ACT_SELECT) {
		ui_toast(TR(TO_HINT, "Hold OK accept  Back refuse"));	// the hint row may be off
	}
	ui_dirty();
	return true;	// nothing else: no key reaches a screen under it
}

static void tko_enter(void)
{
	tko_opened = hal_millis();
}

static const ui_scr_def_t net_takeover_screen = {
	.name = "net-takeover", .flags = SF_LIST, .prefix = TRN(NET_TAKE_OVER, "Take over"),
	.hint = TRN(TO_HINT, "Hold OK accept  Back refuse"),
	.count = tko_count, .item = tko_item, .body = tko_body, .key = tko_key, .enter = tko_enter,
};

// The screens a take over waits behind: a session or an entry that mustn't be covered (key fill, a wipe, a PIN)
static bool tko_busy(uint8_t top)
{
	switch (top) {
#if CONFIG_KEY_FILL
	case SCR_KEY_FILL:
#endif
#if CONFIG_GROUP_KEY_FILL
	case SCR_GROUP_KEY:
	case SCR_KEY_GEN:
#endif
#if CONFIG_ZEROIZE
	case SCR_WIPE:
	case SCR_WIPE_CODE:
#endif
#if CONFIG_KEY_PIN
	case SCR_KEY_PIN:
#endif
	case SCR_NET_PIN:
	case SCR_NET_TAKEOVER:
	case SCR_EMERGENCY:
		return true;
	default:
		return false;
	}
}

// Every UI pass (ui_app_tick): a net just started asks for its PIN; a take over waiting is shown over the screen open,
// and goes when it is answered from elsewhere. True: the backlight wanted
bool ui_net_poll(uint8_t top)
{
	ui_net_quick_t q;
	ui_svc_net_quick(&q);
	if (np_after_start && !q.starting) {
		np_after_start = false;
		if (q.in_net && q.rank == 1u && top == SCR_NET) {
			np_open(NP_NEW, NULL);
			return true;
		}
	}
	if (q.pend && !tko_busy(top)) {
		ui_push(SCR_NET_TAKEOVER, 0);
		return true;
	}
	if (!q.pend && top == SCR_NET_TAKEOVER)
		ui_pop();
	return false;
}

// Move the net (otar.md 7.13): the DMR AES channels on the keys this radio manages, the only ones a net may move to.
// OK takes one back to the Net screen's question
#define NET_GO_MAX	32u
static uint16_t net_go_nums[NET_GO_MAX];
static uint16_t net_go_n;
static channel_t net_go_ch;	// large: not on the UI task's stack; one for the screen's three functions

static void net_go_enter(void)
{
	channel_t *ch = &net_go_ch;
	const radio_view_t *v = ui_view();
	ui_net_view_t n;
	net_view_now(&n);	// the net's channel now: not offered, the net is there already
	net_go_n = 0;
	uint16_t count = codeplug_channel_count();
	for (uint16_t num = 1; num <= count && net_go_n < NET_GO_MAX && v->otar.on; num++) {
		if (!codeplug_channel_used(num) || !codeplug_channel(num, ch))
			continue;
		uint8_t cc_ts = (uint8_t)((ch->color_code & 0x0Fu) | (ch->timeslot == 2u ? OTAR_CHAN_TS2 : 0u));
		bool net_here = ch->rx_hz == n.chan.rx_hz && ch->tx_hz == n.chan.tx_hz && cc_ts == n.chan.cc_ts;
		if (ch->mode == RADIO_MODE_DMR && ch->kind == CODEPLUG_KIND_DMR_AES && ch->system == v->otar.system &&
		    ch->aes_ref != 0 && otar_ckr(ch->aes_ref) == 1u && !net_here)
			net_go_nums[net_go_n++] = num;
	}
}

static uint16_t net_go_count(void) { return net_go_n; }

static void net_go_item(uint16_t i, ui_item_t *it)
{
	if (i >= net_go_n || !codeplug_channel(net_go_nums[i], &net_go_ch))
		return;
	ch_label(net_go_nums[i], net_go_ch.name, it->label, sizeof it->label);
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	sb_freq(&b, net_go_ch.rx_hz);
}

static void net_go_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i >= net_go_n || !codeplug_channel(net_go_nums[i], &net_go_ch))
		return;
	net_go_num = net_go_nums[i];
	str_copy(net_go_name, sizeof net_go_name, net_go_ch.name);
	net_ask = ASK_GO;
	ui_pop();
}

static const ui_scr_def_t net_go_screen = {
	.name = "net-go", .flags = SF_LIST, .prefix = TRN(NET_GO_TITLE, "Move the net to"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.empty = TRN(NET_GO_EMPTY, "No AES channel on the net's keys"),
	.count = net_go_count, .item = net_go_item, .select = net_go_select, .enter = net_go_enter,
};

static const ui_scr_def_t net_screen = {
	.name = "net", .flags = SF_LIST | SF_NUMBERED | SF_HINT_FN, .prefix = TRN(NET_TITLE, "Net"),
	.hint_fn = net_hint,
	.count = net_count, .item = net_item, .select = net_select, .body = net_body, .key = net_key, .enter = net_enter,
};

// A member as the lists show it (otar.md 45): the name its net gave it, else its DMR ID
static void net_name(sbuf_t *b, uint32_t id)
{
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(id, nm);
	sb_str(b, nm);
}

// Member id's screen, from a list that names it (Rekey status, Roll call): a net control's, as from the roster
static void net_member_open(uint32_t id)
{
	ui_net_view_t n;
	ui_svc_net_view(&n);
	int i = ui_svc_net_member_index(id);
	if (n.in_net && n.rank != 0 && i >= 0)
		ui_push(SCR_NET_MEMBER, (uint16_t)i);
}

// The roster: each member's name (its DMR ID until it is given one), net control rank, and fingerprint. On a net
// control Add to roster comes first (otar.md 58.1): the member's DMR ID typed here, then key fill
static uint32_t net_typed;	// Add to roster: the ID typed
static uint8_t net_typed_n;	// its digits
static bool net_typing;

static bool members_nc(void)
{
	ui_net_view_t n;
	ui_svc_net_view(&n);
	return n.in_net && n.rank != 0;
}

static uint16_t members_count(void) { return (uint16_t)(ui_svc_net_members() + (members_nc() ? 1u : 0u)); }

static void members_item(uint16_t at, ui_item_t *it)
{
	uint32_t id;
	uint8_t rank, fp[3];
	uint16_t i = at;
	if (members_nc()) {
		if (at == 0) {
			str_copy(it->label, sizeof it->label, TR(NET_ADD, "Add to roster"));
			return;
		}
		i = (uint16_t)(at - 1u);
	}
	if (!ui_svc_net_member(i, &id, &rank, fp))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	net_name(&b, id);
	if (rank != 0) {
		sb_str_u(&b, TR(NET_NC_SHORT, " NC"), rank);
	}
	uint8_t mf = ui_svc_net_member_flags(i);
	if (mf & UI_NET_M_REVOKED)
		sb_str(&b, TR(NET_M_REVOKED, " revoked"));
	else if (mf & UI_NET_M_HELD)	// key expiry (otar.md 46): its keys wait for this radio's approval
		sb_str(&b, TR(NET_M_HELD, " held"));
	kcv_text(fp, it->value);
}

// OK on a member opens its screen (Edit name and the rest) on a net control, so its hint says so; a member's OK does
// nothing there (found on the bench, 2026-12-03: "Back" alone, nothing said Edit name was one OK away)
static const char *members_hint(void)
{
	if (net_typing)
		return TR(NK_HINT_ENTRY, "0-9  OK set  Back");
	return members_nc() ? TR(HINT_OK_EDIT_BACK, "OK edit  Back") : TR(HINT_BACK, "Back");
}

static void members_select(uint16_t at, bool hold)
{
	(void)hold;
	if (!members_nc())
		return;
	if (at == 0) {
		ui_wn_view_t w;
		ui_svc_net_wipe_net_view(&w);
		if (w.on) {
			ui_toast(TR(NET_WN_ON, "Sanitizing the net"));	// nobody joins a net being sanitized (otar.md 40)
		} else {
			net_typing = true;
			net_typed = 0;
			net_typed_n = 0;
		}
		ui_dirty();
		return;
	}
	ui_push(SCR_NET_MEMBER, (uint16_t)(at - 1u));
}

static const char *members_body(void)
{
	if (!net_typing)
		return NULL;
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	sb_str(&b, TR(NET_TYPE_ID, "Member's DMR ID: "));
	if (net_typed_n > 0)
		sb_u32(&b, net_typed, 1);
	sb_chr(&b, '_');
	return id_body;
}

static bool members_key(const input_event_t *ev)
{
	if (!net_typing)
		return false;
	if (ev->gesture != GESTURE_PRESS)
		return true;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
		if (net_typed_n < 8u) {
			net_typed = net_typed * 10u + (uint32_t)(ev->action - ACT_DIGIT_0);
			net_typed_n++;
		}
	} else if (ev->action == ACT_BACK) {
		if (net_typed_n > 0) {
			net_typed /= 10u;
			net_typed_n--;
		} else {
			net_typing = false;
		}
	} else if (ev->action == ACT_SELECT) {
		net_typing = false;
		ui_kf_open(UI_KF_ADD, net_typed);
	}
	ui_dirty();
	return true;
}

static void members_enter(void)
{
	net_typing = false;
}

// A member's page (otar.md 58.1; 9, 10, 7.5, 7.7, 7.10-7.12; the net control): everything the net does to one radio.
// 1 Name, 2 Role (its rank, net control 1 only), 3 Locate (LOCATE), 4 Silence (SILENCE), 5 Zeroize (ZEROIZE), 6 Remove
// from roster (a revoke), 7 Key inventory (INVENTORY), 8 Sanitize (WIPE), 9 Silent revoke: the body shows the answers.
// Name (Edit name, otar.md 45) first: the senior net control names a member, this radio too (its own page's only row);
// on the text screen, so only with it. First, not last: the answers above the rows (its key, silence, location) pushed
// a last row below the screen on the DM-32 (found on the bench, 2026-12-03). Key expiry (46): its limit (net control
// 1), and Approve for a member held after a silence past it, after Role (the owner's layout, 58.1). Past row 9, with no
// digit: Sanitize, Silent revoke, Stun (52), Kill (65.3), Listen (55), Send a zone (47.1) and Get status (57). Stun
// and Kill carry the other makers' word in brackets (65.2): inhibit (P25, Motorola), permanent (a kill, never "disable",
// which is Motorola's stun)
enum {
#if CONFIG_CHANNEL_EDIT
       NM_NAME,
#endif
       NM_RANK,
#if CONFIG_OTAR_EXPIRY
       NM_EXPIRY, NM_APPROVE,
#endif
       NM_LOC, NM_SILENCE, NM_WIPE, NM_REVOKE, NM_INV, NM_WIPE_ALL, NM_SREVOKE, NM_STUN,	// Stun: otar.md 52
       NM_KILL,		// Kill: otar.md 65.3
       NM_LISTEN,	// Listen: otar.md 55
       NM_ZONE, NM_STATUS, NM_ROWS };
#define OTAR_RANK_MAX_UI	4u	// net controls 1-4 (otar_net.h OTAR_RANK_MAX)
#define OTAR_XP_CODES_UI	8u	// key expiry limits, off and 7 (otar_net.h OTAR_XP_CODES)
// A row that waits for OK, as the Net screen's (net_ask): Revoke and Silent revoke (never undone), Wipe its keys (its
// radio leaves the net) and Wipe the radio: a held OK (otar_ask_key). Found on the bench: a single stray press sent a
// wipe. Rank too, with a press of OK: each press of the row used to send the next rank to the net. NM_ROWS: none
static uint8_t nm_ask = NM_ROWS;
static uint32_t nm_ask_id;	// ... the DMR ID of the member the question is about (nm_key)
static uint8_t nm_rank;		// Rank asked: the rank OK sends (0 member, 2-4 net control); Up and Down step it
#if CONFIG_OTAR_EXPIRY
static uint8_t nm_xp;		// Key expiry asked: the limit OK sends (0 off, 1-7); Up and Down step it
// A limit as the row and the question say it: "off", "6 h", "2 days", "7 days"
static void nm_xp_text(sbuf_t *b, uint8_t code)
{
	uint16_t h = ui_svc_net_expiry_hours(code);
	if (h == 0) {
		sb_str(b, TR(NET_OFF, "Off"));
	} else if (h < 48u) {
		sb_u32(b, h, 1);
		sb_str(b, TR(NM_XP_HOURS, " h"));
	} else {
		sb_u32(b, h / 24u, 1);
		sb_str(b, TR(NM_XP_DAYS, " days"));
	}
}
#endif
// The rank after r among those this radio may give: member, then the net controls ranked below its own (2-4 for net
// control 1; 3 and 4 for net control 2 after its take over)
static uint8_t nm_own;		// ... this radio's own rank when Rank was asked (nm_select)
static bool nm_stun_on;		// Stun asked: true stun, false revive (otar.md 52)
static uint8_t nm_ls_secs;	// Listen asked: 10, 30 or 60 seconds (otar.md 55)
static uint8_t nm_rank_next(uint8_t r)
{
	r = r == 0 || r < nm_own ? (uint8_t)(nm_own + 1u) : (uint8_t)(r + 1u);
	return r > OTAR_RANK_MAX_UI ? 0u : r;
}

static bool nm_member(uint32_t *id, uint8_t *rank, uint8_t *flags, uint8_t fp[3])
{
	uint16_t i = ui_frame()->arg;
	if (!ui_svc_net_member(i, id, rank, fp))
		return false;
	*flags = ui_svc_net_member_flags(i);
	return true;
}

// This radio's own row: nothing to do but Edit name, and that on the senior net control alone
static bool nm_is_self(uint32_t id) { return id == ui_view()->dmr.own_id; }
static uint16_t nm_count(void)
{
	uint32_t id;
	uint8_t r, f, fp[3];
	if (!nm_member(&id, &r, &f, fp))
		return 0;
	if (!nm_is_self(id))
		return CONFIG_ZONE_SHARE ? NM_ROWS : NM_ROWS - 1u;	// Send a zone only where zone sharing is built (47.1)
#if CONFIG_CHANNEL_EDIT
	ui_net_view_t n;
	ui_svc_net_view(&n);
	return n.senior ? 1u : 0u;
#else
	return 0;
#endif
}
// The row shown at i: its own row's one is Edit name
static uint16_t nm_row(uint16_t i)
{
#if CONFIG_CHANNEL_EDIT
	uint32_t id;
	uint8_t r, f, fp[3];
	if (nm_member(&id, &r, &f, fp) && nm_is_self(id))
		return NM_NAME;
#endif
	return !CONFIG_ZONE_SHARE && i >= NM_ZONE ? (uint16_t)(i + 1u) : i;	// no Send a zone: Get status in its place
}
// ... and the place of row `row` (nm_row's inverse), for the focus coming back to it
static uint16_t nm_at(uint16_t row) { return !CONFIG_ZONE_SHARE && row > NM_ZONE ? (uint16_t)(row - 1u) : row; }

// Get status's answer (otar.md 57): "78% 8.04 V"
static void mst_pct(sbuf_t *b, const otar_status_t *s)
{
	sb_u32(b, s->bat_pct, 1);
	sb_chr(b, '%');
}

// A time span, short: "45s", "12m", "3h 05m", "2d 4h"
static void mst_span(sbuf_t *b, uint32_t s)
{
	if (s < 120u) {
		sb_u32(b, s, 1);
		sb_chr(b, 's');
	} else if (s < 3600u) {
		sb_u32(b, s / 60u, 1);
		sb_chr(b, 'm');
	} else if (s < 172800u) {
		sb_u32(b, s / 3600u, 1);
		sb_str(b, "h ");
		sb_u32(b, s / 60u % 60u, 2);
		sb_chr(b, 'm');
	} else {
		sb_u32(b, s / 86400u, 1);
		sb_str_u(b, "d ", s / 3600u % 24u);
		sb_chr(b, 'h');
	}
}

static void nm_item(uint16_t at, ui_item_t *it)
{
	static const tr_id_t names[] = {
#if CONFIG_CHANNEL_EDIT
					 TRN(LABEL_NAME, "Name"),
#endif
					 TRN(NM_ROLE, "Role"),
#if CONFIG_OTAR_EXPIRY
					 TRN(NM_EXPIRY, "Key expiry"), TRN(NM_APPROVE, "Approve keys"),
#endif
					 TRN(NM_LOC, "Locate"), TRN(NM_SILENCE_ROW, "Silence"),
					 TRN(NM_WIPE, "Zeroize"), TRN(NM_REMOVE, "Remove from roster"),
					 TRN(NM_INV, "Key inventory"), TRN(NM_WIPE_ALL, "Sanitize"),
					 TRN(NM_SREVOKE, "Silent revoke"), TRN(NM_STUN, "Stun (inhibit)"),
					 TRN(NM_KILL, "Kill (permanent)"), TRN(NM_LISTEN, "Listen"),
					 TRN(NM_ZONE, "Send a zone"), TRN(NM_STATUS, "Get status"),
	};
	_Static_assert(sizeof names / sizeof names[0] == NM_ROWS, "a label per row");
	uint16_t i = nm_row(at);
	uint32_t id = 0;
	uint8_t r = 0, f = 0, fp[3];
	(void)nm_member(&id, &r, &f, fp);
	str_copy(it->label, sizeof it->label, tr(names[i < NM_ROWS ? i : 0]));
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	if (i == NM_RANK) {
		if (r == 0) {
			sb_str(&b, TR(NM_MEMBER, "member"));
		} else {
			sb_str_u(&b, TR(NM_NC, "NC "), r);
		}
	} else if (i == NM_REVOKE && (f & UI_NET_M_REVOKED)) {
		// On Remove alone: beside Remove silently it left no room for the label on a 160x128 display ("Remove ...lently");
		// the body says how it was removed
		sb_str(&b, TR(NM_REVOKED, "revoked"));
	} else if (i == NM_LISTEN) {
		uint8_t st = ui_svc_net_listen_state(id);
		sb_str(&b, st == UI_LS_ASKING ? TR(NM_KEYS_ASKING, "asking") : st == UI_LS_ON ? TR(NM_LS_ON, "on air") :
			   st == UI_LS_REFUSED ? TR(NM_WIPE_REFUSED, "refused") :
			   st == UI_LS_NO_ANSWER ? TR(NM_KEYS_NO_ANSWER, "no answer") : "");
	} else if (i == NM_STUN) {
		bool asked;
		uint8_t st = ui_svc_net_stun_state(id, &asked);
		sb_str(&b, st == UI_SIL_NO_ANSWER && asked ? TR(NM_SIL_MAYBE, "On?") :
			   st == UI_SIL_ON || (st == UI_SIL_SENDING && asked) ? TR(NET_ON, "On") : TR(NET_OFF, "Off"));
	} else if (i == NM_SILENCE) {
		// What was asked last: On, Off; "On?" for an on unanswered (it may be silent: OK then sends off)
		bool asked;
		uint8_t st = ui_svc_net_silence_state(id, &asked);
		sb_str(&b, st == UI_SIL_NO_ANSWER && asked ? TR(NM_SIL_MAYBE, "On?") :
			   st == UI_SIL_ON || (st == UI_SIL_SENDING && asked) ? TR(NET_ON, "On") : TR(NET_OFF, "Off"));
	}
#if CONFIG_OTAR_EXPIRY
	else if (i == NM_EXPIRY) {
		nm_xp_text(&b, (uint8_t)((f & UI_NET_M_XP_MASK) >> UI_NET_M_XP_SHIFT));
	} else if (i == NM_APPROVE && (f & UI_NET_M_HELD)) {
		sb_str(&b, TR(NM_HELD_SHORT, "needed"));
	}
#endif
#if CONFIG_CHANNEL_EDIT
	else if (i == NM_NAME) {
		net_name(&b, id);	// its name, or its DMR ID while it has none
	}
#endif
	else if (i == NM_STATUS) {
		ui_gs_view_t g;
		ui_svc_net_status_view(id, &g);
		if (g.state == UI_GS_ASKING)
			sb_str(&b, TR(NM_KEYS_ASKING, "asking"));
		else if (g.state == UI_GS_NO_ANSWER)
			sb_str(&b, TR(NM_KEYS_NO_ANSWER, "no answer"));
		else if (g.state == UI_GS_GOT && g.s.bat_pct <= 100u)
			mst_pct(&b, &g.s);
	}
	item_num(it, (uint16_t)(at + 1u));
}

// Degrees with 5 decimals (about 1 m): "-33.86885"
static void nm_deg5(sbuf_t *b, int32_t e7)
{
	uint32_t v = (uint32_t)(e7 < 0 ? -(int64_t)e7 : e7);
	v = (v + 50u) / 100u;	// 1e-5 degree
	if (e7 < 0 && v != 0)
		sb_chr(b, '-');
	sb_u32(b, v / 100000u, 1);
	sb_chr(b, '.');
	sb_u32(b, v % 100000u, 5);
}

// A LOCATE's answer (otar.md 7.7): "Location: -33.86885, 151.20930", then "850 m NE - 40s ago" from this radio's own
// position, or the age alone without one
static void nm_location(sbuf_t *b, uint32_t id)
{
	ui_loc_view_t l;
	ui_svc_net_locate_view(id, &l);
	if (l.state == UI_LOC_NONE)
		return;
	sb_line(b, TR(NM_LOC_IS, "Location: "));
	if (l.state != UI_LOC_GOT) {
		sb_str(b, l.state == UI_LOC_ASKING ? TR(NM_KEYS_ASKING, "asking") :
			  l.state == UI_LOC_NO_FIX ? TR(NM_LOC_NO_FIX, "no fix") :
			  l.state == UI_LOC_REFUSED ? TR(NM_WIPE_REFUSED, "refused") : TR(NM_KEYS_NO_ANSWER, "no answer"));
		// ... and when: an old answer isn't taken for a new one
		if (l.state != UI_LOC_ASKING) {
			sb_str(b, " - ");
			if (l.age_s == 0)
				sb_str(b, TR(NM_LOC_NOW, "now"));
			else
				sb_age_long(b, (l.age_s < 4000000u ? l.age_s : 4000000u) * 1000u);
		}
		return;
	}
	nm_deg5(b, l.lat);
	sb_str(b, ", ");
	nm_deg5(b, l.lon);
	sb_chr(b, '\n');
	if (l.range) {
		sb_range(b, l.dist_m, l.bearing);
		sb_str(b, " - ");
	}
	if (l.age_s == 0)
		sb_str(b, TR(NM_LOC_NOW, "now"));
	else
		sb_age_long(b, (l.age_s < 4000000u ? l.age_s : 4000000u) * 1000u);
}

static const char *nm_body(void)
{
	uint32_t id;
	uint8_t r, f, fp[3];
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!nm_member(&id, &r, &f, fp))
		return id_body;
	sb_u32(&b, id, 1);
	sb_str(&b, "  ");
	net_fp(&b, fp);
	if (nm_ask == NM_RANK) {	// "Rank: NC 2? Up/Down changes it"
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_ASK_RANK, "Rank: "));
		if (nm_rank == 0) {
			sb_str(&b, TR(NM_MEMBER, "member"));
		} else {
			sb_str_u(&b, TR(NM_NC, "NC "), nm_rank);
		}
		sb_str(&b, TR(NM_ASK_RANK_END, "? Up/Down changes it"));
		return id_body;
	}
#if CONFIG_OTAR_EXPIRY
	if (nm_ask == NM_EXPIRY) {	// "Key expiry: 6 h? Up/Down changes it"
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_ASK_XP, "Key expiry: "));
		nm_xp_text(&b, nm_xp);
		sb_str(&b, TR(NM_ASK_RANK_END, "? Up/Down changes it"));
		return id_body;
	}
#endif
	if (nm_ask != NM_ROWS) {
		sb_chr(&b, '\n');
		// A radio told it is removed erases its key pair, and no wipe reaches it after that (ui_svc_net_wipe: "no
		// answer"), so the order is said before the revoke
#if CONFIG_OTAR_EXPIRY
		if (nm_ask == NM_APPROVE) {	// a held member (46): approved, it catches up at its next HELLO
			sb_str(&b, TR(NM_ASK_APPROVE, "Approve? It gets the net's key again"));
			return id_body;
		}
#endif
		sb_str(&b, nm_ask == NM_REVOKE ? TR(NM_ASK_REVOKE, "Revoke for good? If lost, zeroize\037first") :
			   nm_ask == NM_SREVOKE ? TR(NM_ASK_SREVOKE, "Silent revoke for good? It isn't told") :
			   nm_ask == NM_STUN && nm_stun_on ? TR(NM_ASK_STUN, "Stun (inhibit)? Dark, no PTT, still found. Up/Down: revive") :
			   nm_ask == NM_STUN ? TR(NM_ASK_REVIVE, "Revive (uninhibit)? Voice and screen back. Up/Down: stun") :
			   nm_ask == NM_KILL ? TR(NM_ASK_KILL, "Kill for good? Erased, dead until a PC reprograms it") :
			   nm_ask == NM_LISTEN && nm_ls_secs == 10u ? TR(NM_ASK_LS10, "Listen 10 s? It transmits to you. Up/Down") :
			   nm_ask == NM_LISTEN && nm_ls_secs == 30u ? TR(NM_ASK_LS30, "Listen 30 s? It transmits to you. Up/Down") :
			   nm_ask == NM_LISTEN ? TR(NM_ASK_LS60, "Listen 60 s? It transmits to you. Up/Down") :
			   nm_ask == NM_WIPE_ALL ? TR(NM_ASK_WIPE_ALL, "Sanitize (factory wipe)? Keys, channels, settings") :
						   TR(NM_ASK_WIPE, "Zeroize its keys? It leaves the net"));
		return id_body;
	}
	// Removed, told or silently: out for good, whatever key it is sent. Said for as long as it is listed, with the
	// toast's advice and after it has gone (a removed radio was expected back by itself). One line on every display
	if (f & UI_NET_M_REVOKED) {
		sb_line(&b, TR(NM_REJOIN, "Must join again"));
	}
	if (f & UI_NET_M_LEFT) {	// it said so itself (otar.md 43.4)
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_LEFT, "Left the net"));
	}
#if CONFIG_OTAR_EXPIRY
	if ((f & UI_NET_M_HELD) && !(f & UI_NET_M_REVOKED)) {	// silent past its key expiry (46)
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_HELD, "Held: needs approval"));
	}
	uint8_t apv = ui_svc_net_approve_state(id);	// approved here: the net's key sent to it at once (46)
	if (apv != UI_APV_NONE) {
		sb_chr(&b, '\n');
		sb_str(&b, apv == UI_APV_SENDING ? TR(NM_APV_SENDING, "Approved, sending key") :
			   apv == UI_APV_SENT ? TR(NM_APV_SENT, "Approved, key sent") :
			   apv == UI_APV_REFUSED ? TR(NM_APV_REFUSED, "Approved, key refused") :
			   TR(NM_APV_NO_ANSWER, "Approved, no answer: key when it asks"));
	}
#endif
	if (f & UI_NET_M_UNTOLD) {	// its revoke waits for another run, or is going out
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_UNTOLD, "Net not told yet"));
	}
	if (ui_svc_net_out_of_sync(id)) {	// its message numbers from this radio are ahead (otar.md 7.6)
		sb_chr(&b, '\n');
		sb_str(&b, TR(NM_SYNC, "Out of sync: rejoin"));
	}
	// A wipe sent (otar.md 7.5): what the radio answered
	uint8_t zz = ui_svc_net_wipe_state(id);
	if (zz != UI_ZZ_NONE) {
		sb_chr(&b, '\n');
		bool whole = ui_svc_net_wipe_whole(id), kill = ui_svc_net_wipe_kill(id);
		if (zz == UI_ZZ_WIPED) {	// "Zeroized", "Sanitized", "Killed": done, said in one word
			sb_str(&b, kill ? TR(NM_KILL_DONE, "Killed") : whole ? TR(NM_WIPE_ALL_DONE, "Sanitized") :
				   TR(NM_WIPE_DONE, "Zeroized"));
		} else {
			sb_str(&b, kill ? TR(NM_KILL_IS, "Kill: ") : whole ? TR(NM_WIPE_ALL_IS, "Sanitize: ") :
				   TR(NM_WIPE_IS, "Zeroize: "));
			sb_str(&b, zz == UI_ZZ_SENDING ? TR(NM_WIPE_SENDING, "sending") :
				   zz == UI_ZZ_REFUSED ? TR(NM_WIPE_REFUSED, "refused") :
				   // A radio that wiped can't answer the tries after a lost WIPED: not "no answer" (found
				   // in the field, a radio sanitized through a repeater showed it)
				   TR(NM_WIPE_UNCONFIRMED, "sent, unconfirmed"));
		}
	}
	// Radio silence asked (otar.md 7.11): what the radio answered
	bool asked;
	uint8_t sil = ui_svc_net_silence_state(id, &asked);
	if (sil != UI_SIL_NONE) {
		sb_line(&b, TR(NM_SIL_IS, "Silence: "));
		sb_str(&b, sil == UI_SIL_SENDING ? TR(NM_WIPE_SENDING, "sending") :
			   sil == UI_SIL_ON ? TR(NET_ON, "On") : sil == UI_SIL_OFF ? TR(NET_OFF, "Off") :
			   sil == UI_SIL_REFUSED ? TR(NM_WIPE_REFUSED, "refused") :
			   // A radio that went silent answers no later try: not "no answer"
			   asked ? TR(NM_SIL_ON_UNCONFIRMED, "on sent, unconfirmed") :
			   TR(NM_SIL_OFF_UNCONFIRMED, "off sent, unconfirmed"));
	}
	// A silent revoke (7.12): how it went
	uint8_t sr = ui_svc_net_silent_revoke_state(id);
	if (sr != UI_SR_NONE) {
		sb_chr(&b, '\n');
		sb_str(&b, sr == UI_SR_SENDING ? TR(NM_SR_SENDING, "Revoking silently") :
			   sr == UI_SR_DONE ? TR(NM_SR_DONE, "Revoked silently") :
			   TR(NM_SR_UNSURE, "Revoked, no key taken: rekey"));
	}
	ui_inv_view_t q;
	ui_svc_net_inventory_view(id, &q);
	if (q.state != UI_INV_NONE) {
		sb_line(&b, TR(NM_KEYS, "Its key: "));
		if (q.state == UI_INV_ASKING) {
			sb_str(&b, TR(NM_KEYS_ASKING, "asking"));
		} else if (q.state == UI_INV_NO_ANSWER) {
			sb_str(&b, TR(NM_KEYS_NO_ANSWER, "no answer"));
		} else if (q.n == 0) {
			sb_str(&b, TR(NM_KEYS_NONE, "none"));
		} else {
			for (uint8_t k = 0; k < q.n && k < 2u; k++) {
				if (k != 0)
					sb_str(&b, ", ");
				sb_str_u(&b, TR(NM_KEYSET, "keyset "), q.keyset[k]);
				sb_str(&b, q.same[k] ? TR(NM_KEY_SAME, " OK") : TR(NM_KEY_OTHER, " differs"));
			}
		}
	}
	nm_location(&b, id);
	return id_body;
}

// A row confirmed with OK (nm_ask), or one that needs no question
static void nm_do(uint16_t i)
{
	const radio_view_t *v = ui_view();
	uint32_t id;
	uint8_t r, f, fp[3];
	if (!nm_member(&id, &r, &f, fp))
		return;
	uint8_t res;
	switch (i) {
	case NM_RANK:
		res = ui_svc_net_set_rank(v, id, nm_rank);
		ui_toast(res == UI_NET_OK ? TR(NM_RANK_SENT, "Rank sent to the net") :
			 res == UI_NET_NOT_FIRST ? TR(NET_WHY_SENIOR, "Only the senior net control") :
			 res == UI_NET_BUSY ? TR(NET_WHY_CHAN_BUSY, "Busy: a rekey or the roster is going out") :
			 TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_REVOKE: {
		// During a rekey the radio may hold the key being sent, and a revoked radio is sent no WITHDRAW: the change
		// is cancelled first, so that key is never used
		ui_rekey_view_t rk;
		ui_svc_net_rekey_view(&rk);
		res = ui_svc_net_revoke(v, id);
		ui_toast(res == UI_NET_OK ? (rk.on && !rk.cancel ? TR(NM_REVOKED_RK, "Revoked: cancel the rekey, rekey again") :
							       TR(NM_REVOKED_T, "Revoked: rekey to lock it out")) :
			 res == UI_NET_HIGHER ? TR(NM_WHY_HIGHER, "A higher net control: use Take over") :
			 // Never a new key going out (a removal goes during one): the member list being written or sent
			 res == UI_NET_BUSY ? TR(NET_WHY_ROSTER_BUSY, "Busy: the roster is going out") :
			 TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	}
	case NM_INV:
		res = ui_svc_net_inventory(v, id);
		if (res != UI_NET_OK)
			ui_toast(res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_STATUS:
		// The answer on a screen of its own (net_mstat_screen), as Get location's
		res = ui_svc_net_status(v, id);
		if (res == UI_NET_OK || res == UI_NET_BUSY)
			ui_push(SCR_NET_MSTAT, ui_frame()->arg);
		if (res == UI_NET_BUSY)
			ui_toast(TR(NM_INV_BUSY, "Still asking"));
		else if (res != UI_NET_OK)
			ui_toast(TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_LOC:
		// The answer on a screen of its own (net_location_screen), and below the other lines here once back
		res = ui_svc_net_locate(v, id);
		if (res == UI_NET_OK || res == UI_NET_BUSY)
			ui_push(SCR_NET_LOCATION, ui_frame()->arg);
		if (res == UI_NET_BUSY)
			ui_toast(TR(NM_INV_BUSY, "Still asking"));	// after the push, which clears a toast
		else if (res != UI_NET_OK)
			ui_toast(TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_SILENCE: {
		bool asked;
		uint8_t st = ui_svc_net_silence_state(id, &asked);
		// An on that went unanswered is taken as on: OK sends off. Until 2026-11-29 it sent on again, and a radio
		// that had gone silent couldn't be given its voice back (found through a repeater)
		bool on = !(st == UI_SIL_ON || ((st == UI_SIL_SENDING || st == UI_SIL_NO_ANSWER) && asked));
		res = ui_svc_net_silence(v, id, on);
		ui_toast(res == UI_NET_OK ? (on ? TR(NM_SIL_ON_SENT, "Silence on sent") : TR(NM_SIL_OFF_SENT, "Silence off sent")) :
			 res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	}
#if CONFIG_OTAR_EXPIRY
	case NM_EXPIRY:
		res = ui_svc_net_set_expiry(v, id, nm_xp);
		ui_toast(res == UI_NET_OK ? TR(NM_XP_SENT, "Key expiry sent to the net") :
			 res == UI_NET_NOT_FIRST ? TR(NET_WHY_SENIOR, "Only the senior net control") :
			 res == UI_NET_BUSY ? TR(NET_WHY_ROSTER_BUSY, "Busy: the roster is going out") :
			 res == UI_NET_FULL ? TR(NM_XP_FULL, "9 members have one already") :
			 TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_APPROVE:
		res = ui_svc_net_approve(v, id);
		ui_toast(res == UI_NET_OK ? TR(NM_APPROVED_SENDING, "Approved: sending the key") :
			 TR(NM_NOT_HELD, "Not held"));
		break;
#endif
	case NM_LISTEN:
		res = ui_svc_net_listen(v, id, nm_ls_secs);
		ui_toast(res == UI_NET_OK ? TR(NM_LS_SENT, "Asking it to transmit") :
			 res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_STUN: {
		bool on = nm_stun_on;	// the question's choice
		res = ui_svc_net_stun(v, id, on);
		ui_toast(res == UI_NET_OK ? (on ? TR(NM_STUN_SENT, "Stun sent") : TR(NM_REVIVE_SENT, "Revive sent")) :
			 res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	}
	case NM_KILL:
		res = ui_svc_net_kill(v, id);
		ui_toast(res == UI_NET_OK ? TR(NM_KILL_SENT, "Kill sent") :
			 res == UI_NET_ASKING ? TR(NET_TP_ASKING, "Asking the other NC to agree") :
			 res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	case NM_SREVOKE:
		res = ui_svc_net_silent_revoke(v, id);
		ui_toast(res == UI_NET_OK ? TR(NM_SR_SENT, "Revoking it silently") :
			 res == UI_NET_HIGHER ? TR(NM_WHY_HIGHER, "A higher net control: use Take over") :
			 res == UI_NET_NOT_MANAGED ? TR(NM_WHY_NO_KEYS, "OTAR is off on this radio") :
			 res == UI_NET_BUSY ? TR(NET_WHY_ROSTER_BUSY, "Busy: the roster is going out") :
			 TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	default:
		res = ui_svc_net_wipe(v, id, i == NM_WIPE_ALL);
		ui_toast(res == UI_NET_OK ? (i == NM_WIPE_ALL ? TR(NM_WIPE_ALL_SENT, "Sanitize sent") :
					     TR(NM_WIPE_SENT, "Zeroize sent")) :
			 res == UI_NET_ASKING ? TR(NET_TP_ASKING, "Asking the other NC to agree") :
			 res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
		break;
	}
}

#if CONFIG_CHANNEL_EDIT
// Edit name (otar.md 45): the text screen, its name to start from (empty while it has none: a name is typed, not
// the DMR ID's digits deleted first); OK sends it to the net, an empty one names it back to its DMR ID
static char nm_name_buf[UI_NET_NAME_MAX];
static uint32_t nm_name_id;	// the member named: its DMR ID, as the roster may be rewritten while it is typed

static void nm_name_done(void)
{
	// A space typed first or last (the 0 key's first character) isn't kept
	char *p = nm_name_buf;
	while (*p == ' ')
		p++;
	size_t n = strlen(p);
	while (n > 0 && p[n - 1] == ' ')
		n--;
	memmove(nm_name_buf, p, n);
	nm_name_buf[n] = 0;
	uint8_t res = ui_svc_net_set_name(ui_view(), nm_name_id, nm_name_buf);
	ui_toast(res == UI_NET_OK ? TR(NM_NAME_SENT, "Name sent to the net") :
		 res == UI_NET_NOT_FIRST || res == UI_NET_NOT_NC ? TR(NET_WHY_SENIOR, "Only the senior net control") :
		 res == UI_NET_BUSY ? TR(NET_WHY_CHAN_BUSY, "Busy: a rekey or the roster is going out") :
		 res == UI_NET_BAD_NAME ? TR(NM_NAME_BAD, "Letters, digits, space only") :
		 TR(NM_WHY_CHANGED, "The roster changed: ask again"));
}

static void nm_name_open(uint32_t id)
{
	char digits[UI_NET_NAME_MAX];
	sbuf_t b;
	sb_init(&b, digits, sizeof digits);
	sb_u32(&b, id, 1);
	ui_svc_net_name(id, nm_name_buf);
	if (strcmp(nm_name_buf, digits) == 0)
		nm_name_buf[0] = 0;
	nm_name_id = id;
	text_open(nm_name_buf, UI_NET_NAME_MAX - 1u, SCR_TEXT);
	text_done = nm_name_done;
}
#endif

static void nm_select(uint16_t at, bool hold)
{
	(void)hold;
	uint32_t id = 0;
	uint8_t r, f, fp[3];
	uint16_t i = nm_row(at);
#if CONFIG_CHANNEL_EDIT
	if (i == NM_NAME) {
		// The senior net control alone names (the authority, as for ranks): said at once, not after typing
		ui_net_view_t n;
		ui_svc_net_view(&n);
		if (!n.senior)
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		else if (nm_member(&id, &r, &f, fp))
			nm_name_open(id);
		ui_dirty();
		return;
	}
#endif
#if CONFIG_ZONE_SHARE
	if (i == NM_ZONE) {
		// A zone to this member alone (otar.md 47.1): its pair's keys, taken without asking from net control 1
		if (!nm_member(&id, &r, &f, fp) || (f & UI_NET_M_REVOKED))
			ui_toast(TR(NM_WHY_MEMBER, "Not for this radio"));
		else
			nz_pick_zone(id);
		return;
	}
#else
	if (i == NM_ZONE)
		return;
#endif
	if (i == NM_RANK) {
		// The rank after the one it has, to change before OK. Not the net control that sets ranks (net control 1, or
		// after a take over the best-ranked one left: no net control above this one that isn't removed): said at once,
		// not after a question
		ui_net_view_t n;
		ui_svc_net_view(&n);
		if (n.rank == 0 || ui_svc_net_take_over_who() != 0) {
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		} else if (nm_member(&id, &r, &f, fp)) {
			nm_own = n.rank;
			nm_rank = nm_rank_next(r);
			nm_ask_id = id;
			nm_ask = NM_RANK;
		}
	}
#if CONFIG_OTAR_EXPIRY
	else if (i == NM_EXPIRY) {
		// As Rank: net control 1's alone, the limit after the one it has, Up and Down to change it before OK
		ui_net_view_t n;
		ui_svc_net_view(&n);
		if (n.rank == 0 || ui_svc_net_take_over_who() != 0) {
			ui_toast(TR(NET_WHY_SENIOR, "Only the senior net control"));
		} else if (nm_member(&id, &r, &f, fp)) {
			if (r != 0) {
				ui_toast(TR(NM_WHY_MEMBER, "Not for this radio"));	// a net control's keys never expire
			} else {
				nm_xp = (uint8_t)((((f & UI_NET_M_XP_MASK) >> UI_NET_M_XP_SHIFT) + 1u) % OTAR_XP_CODES_UI);
				nm_ask_id = id;
				nm_ask = NM_EXPIRY;
			}
		}
	} else if (i == NM_APPROVE) {
		if (nm_member(&id, &r, &f, fp) && (f & UI_NET_M_HELD)) {
			nm_ask_id = id;
			nm_ask = NM_APPROVE;
		} else {
			ui_toast(TR(NM_NOT_HELD, "Not held"));
		}
	}
#endif
	else if (i == NM_LISTEN) {
		if (nm_member(&id, &r, &f, fp)) {
			nm_ls_secs = 30;
			nm_ask_id = id;
			nm_ask = NM_LISTEN;
		}
	} else if (i == NM_STUN) {
		// Stun or revive, asked (Hold OK) and chosen with Up/Down: this radio may have restarted since its stun and
		// not know it (found on the bench: it offered Stun to a stunned radio). The opposite of what it last knew first
		bool asked;
		uint8_t st = nm_member(&id, &r, &f, fp) ? ui_svc_net_stun_state(id, &asked) : UI_SIL_NONE;
		if (id != 0) {
			nm_stun_on = !(st == UI_SIL_ON || ((st == UI_SIL_SENDING || st == UI_SIL_NO_ANSWER) && asked));
			nm_ask_id = id;
			nm_ask = NM_STUN;
		}
	} else if (i == NM_REVOKE || i == NM_WIPE || i == NM_WIPE_ALL || i == NM_SREVOKE || i == NM_KILL) {
		if (nm_member(&id, &r, &f, fp)) {
			nm_ask_id = id;
			nm_ask = (uint8_t)i;
		}
	} else {
		nm_do(i);
	}
	ui_dirty();
}

static bool nm_key(const input_event_t *ev)
{
	if (nm_ask == NM_ROWS)
		return false;
	// Only OK says yes (held, but for a rank): a digit (SF_NUMBERED picks rows) or any other key never does
	bool step = nm_ask == NM_RANK || nm_ask == NM_STUN || nm_ask == NM_LISTEN;
#if CONFIG_OTAR_EXPIRY
	step = step || nm_ask == NM_EXPIRY;
#endif
	if (step && (ev->action == ACT_NAV_UP || ev->action == ACT_NAV_DOWN || ev->action == ACT_ENC_STEP)) {
		if (ev->gesture == GESTURE_PRESS || ev->action == ACT_ENC_STEP) {
#if CONFIG_OTAR_EXPIRY
			if (nm_ask == NM_EXPIRY)
				nm_xp = (uint8_t)((nm_xp + (ev->action == ACT_NAV_DOWN ? OTAR_XP_CODES_UI - 1u : 1u)) %
						  OTAR_XP_CODES_UI);
			else
#endif
			if (nm_ask == NM_STUN)
				nm_stun_on = !nm_stun_on;
			else if (nm_ask == NM_LISTEN)
				nm_ls_secs = nm_ls_secs == 10u ? (ev->action == ACT_NAV_DOWN ? 60u : 30u) :
					     nm_ls_secs == 30u ? (ev->action == ACT_NAV_DOWN ? 10u : 60u) :
					     (ev->action == ACT_NAV_DOWN ? 30u : 10u);
			else
				nm_rank = nm_rank_next(nm_rank);
			ui_dirty();
		}
		return true;
	}
	int yes = otar_ask_key(ev, !step || nm_ask == NM_STUN || nm_ask == NM_LISTEN);	// held OK, though Up/Down choose
	if (yes >= 0) {
		uint8_t row = nm_ask;
		nm_ask = NM_ROWS;
		// The answer is for the member the question named (its DMR ID, kept when it opened), not for whoever holds
		// that place in the member list now: the list can be rewritten while the question is open
		uint32_t id;
		uint8_t r, f, fp[3];
		if (yes && nm_member(&id, &r, &f, fp) && id == nm_ask_id)
			nm_do(row);
		else if (yes)
			ui_toast(TR(NM_WHY_CHANGED, "The roster changed: ask again"));
		ui_dirty();
	}
	return true;
}

static const char *nm_hint(void)
{
	bool press = nm_ask == NM_RANK;	// a press of OK, not a held one: Rank and Key expiry (a value, nothing lost)
#if CONFIG_OTAR_EXPIRY
	press = press || nm_ask == NM_EXPIRY;
#endif
	return nm_ask != NM_ROWS ? otar_ask_hint(!press) : TR(HINT_OK_PICK_BACK, "OK pick  Back");
}

static void nm_enter(void) { nm_ask = NM_ROWS; }

static const ui_scr_def_t net_member_screen = {
	.name = "net-member", .flags = SF_LIST | SF_NUMBERED | SF_HINT_FN, .prefix = TRN(NET_MEMBER_TITLE, "Member"),
	.hint_fn = nm_hint, .empty = TRN(NET_MEMBER_NONE, "Nothing to do for this radio"),
	.count = nm_count, .item = nm_item, .select = nm_select, .body = nm_body, .key = nm_key, .enter = nm_enter,
};

// Get location's answer (otar.md 7.7) on a screen of its own: the member screen's body has room for two lines on the
// smallest screens (128x64), a position takes three. The member's ID, then "Location: ..." as nm_location writes it.
// The member screen is often the stack's deepest frame, so this one takes its place (ui_push): Back puts it back, on
// its Get location row
static uint16_t nl_count(void) { return 0; }
static bool nl_key(const input_event_t *ev)
{
	if (ev->gesture != GESTURE_PRESS || ev->action != ACT_BACK)
		return false;
	uint16_t arg = ui_frame()->arg;
	ui_pop();
	if (ui_frame()->scr != SCR_NET_MEMBER) {
		ui_push(SCR_NET_MEMBER, arg);
		ui_frame()->focus = NM_LOC;
	}
	ui_dirty();
	return true;
}
static void nl_item(uint16_t i, ui_item_t *it) { (void)i; (void)it; }
static const char *nl_body(void)
{
	uint32_t id;
	uint8_t r, f, fp[3];
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (nm_member(&id, &r, &f, fp)) {
		net_name(&b, id);
		nm_location(&b, id);
	}
	return id_body;
}

static const ui_scr_def_t net_location_screen = {
	.name = "net-location", .flags = SF_LIST, .prefix = TRN(NET_LOC_TITLE, "Location"), .hint = TRN(HINT_BACK, "Back"),
	.count = nl_count, .item = nl_item, .body = nl_body, .key = nl_key,
};

// Get status's answer (otar.md 57) on a screen of its own, as Get location's: the member and how old the answer is
// above, a row per fact below. OK asks again. The charging row is a guess from the battery's trend (49.2): the
// DM-32's charger is in its battery pack, and the radio sees only the voltage
enum { MST_BATT, MST_CHG, MST_TREND, MST_PTT, MST_RX, MST_RSSI, MST_UP, MST_KEY, MST_NEXT, MST_CLOCK, MST_GPS,
       MST_LOC, MST_WIPE, MST_BUILD, MST_ROWS };
#define MST_RISE_10MV	3	// a rise of 30 mV or more in 5 minutes: a charger, likely
#define MST_FULL_PCT	95u	// ... about full: a charger may hold it there, so no sign either way

static bool mst_view(ui_gs_view_t *g)
{
	uint32_t id;
	uint8_t r, f, fp[3];
	if (!nm_member(&id, &r, &f, fp))
		return false;
	ui_svc_net_status_view(id, g);
	return true;
}
static uint16_t mst_count(void)
{
	ui_gs_view_t g;
	return mst_view(&g) && g.state == UI_GS_GOT ? MST_ROWS : 0u;
}
static void mst_since(sbuf_t *b, uint32_t s)
{
	if (s == OTAR_STS_NONE) {
		sb_str(b, TR(MST_NOT_SINCE_ON, "not since on"));
	} else {
		mst_span(b, s);
		sb_str(b, TR(PART_AGO, " ago"));
	}
}
static void mst_on(sbuf_t *b, bool on) { sb_str(b, on ? TR(NET_ON, "On") : TR(NET_OFF, "Off")); }
static void mst_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[] = {
		TRN(MST_BATT, "Battery"), TRN(MST_CHG, "Charging?"), TRN(MST_TREND, "Last 5 min"),
		TRN(MST_PTT, "Last PTT"), TRN(MST_RX, "Last heard"), TRN(MST_RSSI, "Signal"), TRN(MST_UP, "On for"),
		TRN(MST_KEY, "Keyset/key"), TRN(MST_NEXT, "Next key"), TRN(MST_CLOCK, "Clock"), TRN(MST_GPS, "GPS"),
		TRN(MST_LOC, "Allow locating"), TRN(MST_WIPE, "Allow wiping"), TRN(MST_BUILD, "Build"),
	};
	_Static_assert(sizeof names / sizeof names[0] == MST_ROWS, "a label per row");
	ui_gs_view_t g;
	if (i >= MST_ROWS || !mst_view(&g) || g.state != UI_GS_GOT)
		return;
	const otar_status_t *s = &g.s;
	str_copy(it->label, sizeof it->label, tr(names[i]));
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	bool trend = (s->flags & OTAR_STS_TREND) != 0;
	switch (i) {
	case MST_BATT:
		if (s->bat_pct <= 100u) {
			mst_pct(&b, s);
			sb_chr(&b, ' ');
		}
		if (s->bat_mv != 0) {
			sb_u32(&b, s->bat_mv / 1000u, 1);
			sb_chr(&b, '.');
			sb_u32(&b, (s->bat_mv % 1000u + 5u) / 10u > 99u ? 99u : (s->bat_mv % 1000u + 5u) / 10u, 2);
			sb_str(&b, " V");
		} else if (s->bat_pct > 100u) {
			sb_str(&b, TR(MST_UNKNOWN, "unknown"));
		}
		break;
	case MST_CHG:
		// A guess, said as one: "likely" on a rise, "no" on a fall, "can't tell" when about full, else "no sign".
		// Short: beside its label on a 128x64 display (Last 5 min, the next row, says by how much)
		sb_str(&b, !trend ? TR(MST_CHG_WAIT, "not yet") :
			   s->trend_10mv >= MST_RISE_10MV ? TR(MST_CHG_LIKELY, "likely") :
			   s->trend_10mv <= -MST_RISE_10MV ? TR(MST_CHG_NO, "no") :
			   s->bat_pct <= 100u && s->bat_pct >= MST_FULL_PCT ? TR(MST_CHG_FULL, "can't tell") :
			   TR(MST_CHG_NONE, "no sign"));
		break;
	case MST_TREND:
		if (!trend) {
			sb_chr(&b, '-');
		} else {
			if (s->trend_10mv > 0)
				sb_chr(&b, '+');
			sb_i32(&b, (int32_t)s->trend_10mv * 10);
			sb_str(&b, " mV");
		}
		break;
	case MST_PTT:
		mst_since(&b, s->ptt_s);
		break;
	case MST_RX:
		mst_since(&b, s->rx_s);
		break;
	case MST_RSSI:
		if (s->rssi_dbm == 0) {
			sb_str(&b, TR(MST_UNKNOWN, "unknown"));
		} else {
			sb_i32(&b, s->rssi_dbm);
			sb_str(&b, " dBm");
		}
		break;
	case MST_UP:
		mst_span(&b, s->up_s);
		break;
	case MST_KEY:
		if (s->keyset == 0) {
			sb_str(&b, TR(NM_KEYS_NONE, "none"));
		} else {
			sb_u32(&b, s->keyset, 1);
			sb_str_u(&b, " / ", s->kid);
		}
		break;
	case MST_NEXT:
		sb_str(&b, (s->flags & OTAR_STS_NEXT) ? TR(MST_HELD, "held") : TR(NM_KEYS_NONE, "none"));
		break;
	case MST_CLOCK:
		sb_str(&b, !(s->flags & OTAR_STS_CLOCK) ? TR(MST_CLOCK_NONE, "not set") :
			   s->clock_src == UTC_SRC_GPS ? TR(MST_SRC_GPS, "GPS") :
			   s->clock_src == UTC_SRC_NET ? TR(MST_CLOCK_NET, "net control") :
			   s->clock_src == UTC_SRC_RTC ? TR(MST_CLOCK_RTC, "its own (RTC)") :
			   s->clock_src == UTC_SRC_HAND ? TR(MST_CLOCK_HAND, "set by hand") : TR(MST_UNKNOWN, "unknown"));
		break;
	case MST_GPS:
		// Whether it knows where it is, and how old that is: never where (Get location's)
		if (!(s->flags & OTAR_STS_FIX)) {
			sb_str(&b, TR(MST_NO_FIX, "no fix"));
		} else if (s->pos_src == POSITION_SRC_FIXED) {
			sb_str(&b, TR(MST_FIXED, "fixed position"));
		} else {
			sb_str(&b, s->pos_src == POSITION_SRC_HOST ? TR(MST_HOST_FIX, "host fix ") : TR(MST_FIX, "fix "));
			if (s->fix_age_s == 0) {
				sb_str(&b, TR(NM_LOC_NOW, "now"));
			} else {
				mst_span(&b, s->fix_age_s);
				sb_str(&b, TR(PART_AGO, " ago"));
			}
		}
		break;
	case MST_LOC:
		mst_on(&b, (s->flags & OTAR_STS_LOC) != 0);
		break;
	case MST_WIPE:
		mst_on(&b, (s->flags & OTAR_STS_WIPE) != 0);
		break;
	default:	// MST_BUILD: the commit, "+" when built with local changes
		if (s->build == 0) {
			sb_str(&b, TR(MST_UNKNOWN, "unknown"));
		} else {
			for (int d = 28; d >= 0; d -= 4)
				sb_chr(&b, "0123456789abcdef"[(s->build >> d) & 0xFu]);
			if (s->flags & OTAR_STS_DIRTY)
				sb_chr(&b, '+');
		}
		break;
	}
}
static void mst_select(uint16_t i, bool hold)
{
	(void)i;
	(void)hold;
	uint32_t id;
	uint8_t r, f, fp[3];
	if (!nm_member(&id, &r, &f, fp))
		return;
	uint8_t res = ui_svc_net_status(ui_view(), id);	// OK asks again
	if (res != UI_NET_OK)
		ui_toast(res == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") : TR(NM_WHY_MEMBER, "Not for this radio"));
	ui_dirty();
}
static bool mst_key(const input_event_t *ev)
{
	// OK with no rows yet (asking, no answer): the list has nothing to open, so it is taken here
	if (ev->gesture == GESTURE_PRESS && ev->action == ACT_SELECT && mst_count() == 0) {
		mst_select(0, false);
		return true;
	}
	if (ev->gesture != GESTURE_PRESS || ev->action != ACT_BACK)
		return false;
	uint16_t arg = ui_frame()->arg;
	ui_pop();
	if (ui_frame()->scr != SCR_NET_MEMBER) {
		ui_push(SCR_NET_MEMBER, arg);
		ui_frame()->focus = nm_at(NM_STATUS);
	}
	ui_dirty();
	return true;
}
// "Alex  answered 40s ago", "... asking", "... no answer - 1m ago"
static const char *mst_body(void)
{
	uint32_t id;
	uint8_t r, f, fp[3];
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!nm_member(&id, &r, &f, fp))
		return id_body;
	net_name(&b, id);
	ui_gs_view_t g;
	ui_svc_net_status_view(id, &g);
	sb_chr(&b, '\n');
	if (g.state == UI_GS_ASKING) {
		sb_str(&b, TR(NM_KEYS_ASKING, "asking"));
	} else if (g.state == UI_GS_NO_ANSWER || g.state == UI_GS_GOT) {
		sb_str(&b, g.state == UI_GS_GOT ? TR(MST_ANSWERED, "answered ") : TR(MST_NO_ANSWER, "no answer - "));
		if (g.age_s == 0)
			sb_str(&b, TR(NM_LOC_NOW, "now"));
		else
			sb_age_long(&b, (g.age_s < 4000000u ? g.age_s : 4000000u) * 1000u);
	}
	return id_body;
}

static const ui_scr_def_t net_mstat_screen = {
	.name = "net-mstat", .flags = SF_LIST, .prefix = TRN(NET_MSTAT_TITLE, "Status"),
	.hint = TRN(HINT_OK_ASK_BACK, "OK ask again  Back"),
	.count = mst_count, .item = mst_item, .select = mst_select, .body = mst_body, .key = mst_key,
};

// Net status (otar.md 9): the rekey run's key and progress, each member: OK, waiting, sent, or failed (tried again)
static uint16_t status_count(void)
{
	ui_rekey_view_t r;
	ui_svc_net_rekey_view(&r);
	return r.on ? r.members : 0;
}

static void status_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t states[] = { TRN(NET_ST_WAIT, "waiting"), TRN(NET_ST_SENT, "sent"), TRN(NET_ST_OK, "OK"),
					  TRN(NET_ST_FAIL, "no answer"), TRN(NET_ST_SYNC, "out of sync"),
					  TRN(NET_ST_REFUSED, "refused"), TRN(NET_ST_HELD, "held: approve") };
	uint32_t id;
	uint8_t state, tries;
	if (!ui_svc_net_rekey_member(i, &id, &state, &tries))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	net_name(&b, id);
	str_copy(it->value, sizeof it->value, tr(states[state <= UI_RK_HELD ? state : 0]));
}

// OK on a member: its screen (Edit name and the rest), as from the roster
static void status_select(uint16_t i, bool hold)
{
	(void)hold;
	uint32_t id;
	uint8_t state, tries;
	if (ui_svc_net_rekey_member(i, &id, &state, &tries))
		net_member_open(id);
}

static const char *status_body(void)
{
	ui_rekey_view_t r;
	ui_svc_net_rekey_view(&r);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!r.on) {
		sb_str(&b, TR(NET_NO_REKEY, "No rekey in progress"));
#if CONFIG_OTAR_EXPIRY
		uint16_t held = ui_svc_net_held_count();	// key expiry (46): members whose keys wait for approval
		if (held != 0) {
			sb_chr(&b, '\n');
			sb_u32(&b, held, 1);
			sb_str(&b, TR(NET_HELD_N, " held for approval"));
		}
#endif
		return id_body;
	}
	if (r.presses > 0) {
		sb_str_u(&b, TR(KF_BODY_PRESS_KEYS, "Press keys at random: "), r.presses);
		return id_body;
	}
	sb_str_u(&b, TR(NET_REKEY_TO, "Key "), r.kid);
	if (r.cancel) {
		// A cancel run (otar.md 7.9): how many dropped it
		sb_str_u(&b, TR(NET_CANCELLED, " cancelled: "), r.done);
		sb_str_u(&b, TR(NET_REKEY_OF, " of "), r.members);
		sb_str(&b, TR(NET_DROPPED_IT, " dropped it"));
		return id_body;
	}
	sb_str_u(&b, TR(NET_REKEY_HAVE, ": "), r.done);
	sb_str_u(&b, TR(NET_REKEY_OF, " of "), r.members);
	sb_str(&b, TR(NET_REKEY_HAVE_IT, " have it"));
	sb_chr(&b, '\n');
	if (r.changeover != 0) {
		sb_str(&b, TR(NET_REKEY_AT, "Changeover at "));
		nk_time(&b, r.changeover, false);
	} else {
		sb_str(&b, TR(NET_REKEY_BY_HAND, "Changeover by hand"));
	}
	return id_body;
}

static bool status_key(const input_event_t *ev)
{
	ui_rekey_view_t r;
	ui_svc_net_rekey_view(&r);
	// While the pool fills, every key but Back is a random press (ui.c)
	if (r.on && r.presses > 0 && !(ev->gesture == GESTURE_PRESS && ev->action == ACT_BACK))
		return true;
	return false;
}

static const ui_scr_def_t net_status_screen = {
	.name = "net-status", .flags = SF_LIST | SF_HINT_FN, .prefix = TRN(NET_STATUS_TITLE, "Rekey status"),
	.hint_fn = net_hint,
	.count = status_count, .item = status_item, .select = status_select, .body = status_body, .key = status_key,
};

// Roll call (otar.md 30): Check all members' answers, a row per member: its DMR ID and what it holds ("key 7 OK", "OK,
// next 8" with this radio's next keyset too, "behind (keyset 6)"), or where its turn is; above, how many are OK and
// this radio's keyset they are checked against. Back leaves it running
static uint16_t rc_count(void)
{
	ui_rc_view_t r;
	ui_svc_net_rollcall_view(&r);
	return r.members;
}

static void rc_item(uint16_t i, ui_item_t *it)
{
	ui_rc_member_t m;
	if (!ui_svc_net_rollcall_member(i, &m))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	net_name(&b, m.id);
	sb_init(&b, it->value, sizeof it->value);
	switch (m.state) {
	// Short values, so the member's DMR ID beside them is never shortened (found on the bench: "4...  other key
	// (keyset 17)"). OK is this radio's keyset, which the body names
	case UI_RC_OK:
		if (m.next != 0) {
			sb_str_u(&b, TR(NET_RC_OK_NEXT, "OK, next "), m.next);
		} else {
			sb_str(&b, TR(NET_RC_OK, "OK"));
		}
		break;
	case UI_RC_BEHIND:
	case UI_RC_OTHER:
		sb_str_u(&b, m.state == UI_RC_BEHIND ? TR(NET_RC_BEHIND_AT, "behind: ") : TR(NET_RC_OTHER_AT, "other key: "), m.keyset);
		break;
	case UI_RC_NO_KEYS: sb_str(&b, TR(NET_RC_NO_KEYS, "no keys")); break;
	case UI_RC_REJOIN: sb_str(&b, TR(NET_RC_REJOIN, "must join again")); break;	// 32,767 rekeys or more behind
	case UI_RC_NO_ANSWER: sb_str(&b, TR(NET_ST_FAIL, "no answer")); break;
	case UI_RC_ASKING: sb_str(&b, TR(NET_RC_ASKING, "asking...")); break;
	default: sb_str(&b, TR(NET_ST_WAIT, "waiting")); break;
	}
}

static void rc_select(uint16_t i, bool hold)
{
	(void)hold;
	ui_rc_member_t m;
	if (ui_svc_net_rollcall_member(i, &m))
		net_member_open(m.id);
}

static const char *rc_body(void)
{
	ui_rc_view_t r;
	ui_svc_net_rollcall_view(&r);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (r.members == 0)
		return id_body;
	sb_u32(&b, r.ok, 1);
	sb_str_u(&b, TR(NET_REKEY_OF, " of "), r.members);
	sb_str(&b, TR(NET_RC_OF_OK, " OK"));
	if (r.on)
		sb_str(&b, TR(NET_RC_CHECKING, ", checking"));
	const radio_view_t *v = ui_view();
	if (v->otar.on) {
		sb_line(&b, TR(NET_THIS_RADIO, "This radio: "));
		sb_str_u(&b, TR(NM_KEYSET, "keyset "), v->otar.keyset);
	}
	return id_body;
}

static const ui_scr_def_t net_rollcall_screen = {
	.name = "net-rollcall", .flags = SF_LIST, .prefix = TRN(NET_RC_TITLE, "Roll call"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"), .empty = TRN(NET_RC_NONE, "Nothing checked yet"),
	.count = rc_count, .item = rc_item, .select = rc_select, .body = rc_body,
};

// Fleet status (otar.md 59): a row per member, its name and battery and key ("78% key 161"), or where its turn is;
// above, how many answered and this radio's build and key to compare with. OK opens the member (Get status there
// shows the rest). Back leaves it running
static uint16_t fl_count_rows(void)
{
	ui_fl_view_t r;
	ui_svc_net_fleet_view(&r);
	return r.members;
}

static void fl_item(uint16_t i, ui_item_t *it)
{
	ui_fl_member_t m;
	if (!ui_svc_net_fleet_member(i, &m))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	net_name(&b, m.id);
	sb_init(&b, it->value, sizeof it->value);
	switch (m.state) {
	case UI_FL_GOT:
		if (m.pct <= 100u) {
			sb_u32(&b, m.pct, 1);
			sb_str(&b, "% ");
		}
		if (m.keyset != 0) {
			sb_str_u(&b, TR(NET_FL_KEY, "key "), m.kid);
		} else {
			sb_str(&b, TR(NET_RC_NO_KEYS, "no keys"));
		}
		break;
	case UI_FL_NO_ANSWER: sb_str(&b, TR(NET_ST_FAIL, "no answer")); break;
	case UI_FL_ASKING: sb_str(&b, TR(NET_RC_ASKING, "asking...")); break;
	default: sb_str(&b, TR(NET_ST_WAIT, "waiting")); break;
	}
}

static void fl_select(uint16_t i, bool hold)
{
	(void)hold;
	ui_fl_member_t m;
	if (ui_svc_net_fleet_member(i, &m))
		net_member_open(m.id);
}

static const char *fl_body(void)
{
	ui_fl_view_t r;
	ui_svc_net_fleet_view(&r);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (r.members == 0)
		return id_body;
	sb_u32(&b, r.got, 1);
	sb_str_u(&b, TR(NET_REKEY_OF, " of "), r.members);
	sb_str(&b, TR(NET_FL_ANSWERED, " answered"));
	if (r.on)
		sb_str(&b, TR(NET_FL_ASKING, ", asking"));
	// The builds that differ from this radio's: a member left on an older build (found on the bench: TAG 2's build
	// still had the Last heard bug)
	if (r.other != 0) {
		sb_chr(&b, '\n');
		sb_u32(&b, r.other, 1);
		sb_str(&b, TR(NET_FL_OTHER_BUILD, " on another build"));
	}
	return id_body;
}

static const ui_scr_def_t net_fleet_screen = {
	.name = "net-fleet", .flags = SF_LIST, .prefix = TRN(NET_FL_TITLE, "Fleet status"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"), .empty = TRN(NET_FL_NONE, "Nothing asked yet"),
	.count = fl_count_rows, .item = fl_item, .select = fl_select, .body = fl_body,
};

static const ui_scr_def_t net_members_screen = {
	.name = "net-members", .flags = SF_LIST | SF_HINT_FN, .prefix = TRN(NET_MEMBERS_TITLE, "Roster"),
	.hint_fn = members_hint, .empty = TRN(NET_NO_MEMBERS, "No members"),
	.count = members_count, .item = members_item, .select = members_select, .body = members_body, .key = members_key,
	.enter = members_enter,
};

#if CONFIG_ZONE_SHARE
// Share zone to... on a radio in a net (otar.md 47.1): Every member, One member (the roster), or Any radio, in
// the clear as before (zone sharing's Share To). A net control's go sealed under each member's pair keys and are taken
// without asking; a member's under the net's key, offered to whoever gets it
enum { NZ_ALL, NZ_ONE, NZ_CLEAR, NZ_ROWS };

static bool net_zone_to(void)
{
	ui_net_view_t n;
	ui_svc_net_view(&n);
	if (!n.in_net || n.removed)
		return false;
	ui_push(SCR_NET_ZONE_TO, 0);
	return true;
}

// The send, and what it says: "Sending to 3 members", "Sent to the net", or why not
static void nz_go(uint32_t id, uint8_t pops)
{
	uint8_t total = 0;
	ui_net_view_t n;
	ui_svc_net_view(&n);
	uint8_t r = ui_svc_net_zone_send(ui_view(), share_zone, id, &total);
	switch (r) {
	case UI_NET_OK: {
		sbuf_t b;
		sb_init(&b, toast_msg, sizeof toast_msg);
		if (n.rank != 0)
			sb_str(&b, id == 0 ? TR(NZ_SENDING_ALL, "Sending to every member") :
			       TR(NZ_SENDING_ONE, "Sending to the member"));
		else
			sb_str(&b, id == 0 ? TR(NZ_SENT_NET, "Sent to the net, encrypted") :
			       TR(NZ_SENT_ONE, "Sent, encrypted"));
		while (pops-- > 0)
			ui_pop();	// the screens it took to get here, and the menu it came from, as Share To leaves it
		ui_toast(toast_msg);
		return;
	}
	case UI_NET_BUSY: ui_toast(TR(NZ_BUSY, "Still sending a zone")); break;
	case UI_NET_NOT_DMR: ui_toast(TR(SHARE_TOAST_GO_TO_DMR_CHANNEL, "Go to a DMR channel to send")); break;
	case UI_NET_NO_TG: ui_toast(TR(NET_WHY_TG, "Needs a talkgroup as the target")); break;
	case UI_NET_NOT_MANAGED: ui_toast(TR(NZ_NO_KEY, "No net key on this radio yet")); break;
	default: ui_toast(TR(TOAST_CANT_SEND_NOW, "Can't send now: try again")); break;
	}
}

static uint16_t nzt_count(void) { return NZ_ROWS; }

static void nzt_item(uint16_t i, ui_item_t *it)
{
	str_copy(it->label, sizeof it->label, i == NZ_ALL ? TR(NZ_ROW_ALL, "Every member") :
		 i == NZ_ONE ? TR(NZ_ROW_ONE, "One member") : TR(NZ_ROW_CLEAR, "Any radio (clear)"));
	item_num(it, (uint16_t)(i + 1u));
}

static void nzt_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i == NZ_ALL) {
		nz_go(0, 2);	// Send to the net and the menu under it
	} else if (i == NZ_ONE) {
		ui_push(SCR_NET_ZONE_PICK, 0);
	} else {
		ui_pop();	// Share To in its place, which leaves with the menu under it as before
		ui_push(SCR_SHARE_TO, 0);
	}
}

static const char *nzt_title(void) { return share_name; }

static const ui_scr_def_t net_zone_to_screen = {
	.name = "net-zone-to", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(NZ_TITLE, "Send to the net"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = nzt_count, .item = nzt_item, .select = nzt_select, .title = nzt_title,
};

// The roster's list, Add to roster first on a net control (members_item): its row to the member's index
static void nzp_select(uint16_t at, bool hold)
{
	(void)hold;
	uint32_t id;
	uint8_t rank, fp[3];
	bool nc = members_nc();
	uint16_t i = (uint16_t)(nc ? at - 1u : at);
	if ((nc && at == 0) || !ui_svc_net_member(i, &id, &rank, fp) || id == ui_view()->dmr.own_id ||
	    (ui_svc_net_member_flags(i) & UI_NET_M_REVOKED)) {
		ui_toast(TR(NM_WHY_MEMBER, "Not for this radio"));
		return;
	}
	nz_go(id, 3);	// the roster, Send to the net, the menu under it
}

// Send a zone (the Net screen, or a member's actions): which zone. From the Net screen it goes on to Send to the net;
// from a member it goes to that member at once
static uint32_t nzz_to;		// 0: the Net screen's; else the member's DMR ID

static void nz_pick_zone(uint32_t to)
{
	if (codeplug_zone_count() == 0) {
		ui_toast(TR(NZ_NO_ZONES, "No zones on this radio"));
		return;
	}
	nzz_to = to;
	ui_push(SCR_NET_ZONE_ZONES, 0);
}

static uint16_t nzz_count(void) { return codeplug_zone_count(); }

static void nzz_item(uint16_t i, ui_item_t *it)
{
	char name[CODEPLUG_NAME_LEN + 1];
	if (codeplug_zone_name(i, name))
		str_copy(it->label, sizeof it->label, name);
}

static void nzz_select(uint16_t i, bool hold)
{
	(void)hold;
	char name[CODEPLUG_NAME_LEN + 1];
	if (!codeplug_zone_name(i, name))
		return;
	if (nzz_to == 0) {
		share_send_to(i, 0, false, name);	// in a net: Send to the net
		return;
	}
	share_zone = i;
	strcpy(share_name, name);
	nz_go(nzz_to, 1);	// back to the member's actions
}

static const ui_scr_def_t net_zone_zones_screen = {
	.name = "net-zone-zones", .flags = SF_LIST, .prefix = TRN(NZ_ZONES_TITLE, "Send a zone"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"), .empty = TRN(NZ_NO_ZONES, "No zones on this radio"),
	.count = nzz_count, .item = nzz_item, .select = nzz_select,
};

static const ui_scr_def_t net_zone_pick_screen = {
	.name = "net-zone-pick", .flags = SF_LIST, .prefix = TRN(NET_MEMBERS_TITLE, "Roster"),
	.hint = TRN(NZ_PICK_HINT, "OK send  Back"), .empty = TRN(NET_NO_MEMBERS, "No members"),
	.count = members_count, .item = members_item, .select = nzp_select,
};
#endif

// Net log (otar.md 50): newest first, what happened and with whom, then when ("12/11/2026 17:11" UTC, shorter if need be)
static uint16_t netlog_count(void)
{
	ui_nl_entry_t e;
	uint16_t n = 0;
	while (n < 255u && ui_svc_net_log_item((uint8_t)n, &e))
		n++;
	return n;
}

static void netlog_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t kinds[UI_NL_KINDS] = {
		[UI_NL_NONE] = TRN(NL_NONE, "?"), [UI_NL_STARTED] = TRN(NL_STARTED, "Net started"),
		[UI_NL_JOINED] = TRN(NL_JOINED, "Joined the net"), [UI_NL_LEFT] = TRN(NL_LEFT, "Left the net"),
		[UI_NL_REKEY] = TRN(NL_REKEY, "Rekey sent"), [UI_NL_CHANGEOVER] = TRN(NL_CHANGEOVER, "Key "),
		[UI_NL_REVOKE] = TRN(NL_REVOKE, "Revoked "), [UI_NL_SREVOKE] = TRN(NL_SREVOKE, "Silent revoke "),
		[UI_NL_WIPE] = TRN(NL_WIPE, "Zeroize "), [UI_NL_WIPE_NET] = TRN(NL_WIPE_NET, "Sanitize the net"),
		[UI_NL_WIPED] = TRN(NL_WIPED, "Zeroized by "), [UI_NL_SILENCE] = TRN(NL_SILENCE_OFF, "Unsilenced "),
		[UI_NL_SILENCED] = TRN(NL_SILENCE_OFF, "Unsilenced "), [UI_NL_RANK] = TRN(NL_RANK, "Rank set "),
		[UI_NL_TAKE_OVER] = TRN(NL_TAKE_OVER, "Took over from "), [UI_NL_APPROVE] = TRN(NL_APPROVE, "Approved "),
		[UI_NL_EXPIRED] = TRN(NL_EXPIRED, "Keys expired"), [UI_NL_ALERT] = TRN(NL_ALERT, "Alert "),
		[UI_NL_TP_ASK] = TRN(NL_TP_ASK, "Asked "), [UI_NL_TP_YES] = TRN(NL_TP_YES, "Agreed by "),
		[UI_NL_TP_NO] = TRN(NL_TP_NO, "Refused by "), [UI_NL_TP_NONE] = TRN(NL_TP_NONE, "No answer "),
		[UI_NL_TP_ASKED] = TRN(NL_TP_ASKED, "Asked by "), [UI_NL_TP_AGREE] = TRN(NL_TP_AGREE, "I agreed "),
		[UI_NL_TP_REFUSE] = TRN(NL_TP_REFUSE, "I refused "), [UI_NL_STUN] = TRN(NL_UNSTUN, "Revive "),
		[UI_NL_STUNNED] = TRN(NL_STUNNED, "Stunned"), [UI_NL_REVIVED] = TRN(NL_REVIVED, "Revived"),
		[UI_NL_TRACK] = TRN(NL_TRACK, "Tracking set"), [UI_NL_FENCE] = TRN(NL_FENCE, "Area set"),
		[UI_NL_OUTSIDE] = TRN(NL_OUTSIDE, "Outside "), [UI_NL_INSIDE] = TRN(NL_INSIDE, "Back in "),
		[UI_NL_EMERG] = TRN(NL_EMERG, "EMERGENCY "), [UI_NL_LISTEN] = TRN(NL_LISTEN, "Listened to "),
		[UI_NL_KEYPAIR] = TRN(NL_KEYPAIR, "New key pair "),
	};
	ui_nl_entry_t e;
	if (!ui_svc_net_log_item((uint8_t)i, &e))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	bool whole = (e.arg & 1u) != 0;
	const char *what = tr(kinds[e.kind < UI_NL_KINDS ? e.kind : 0]);
	if ((e.kind == UI_NL_SILENCE || e.kind == UI_NL_SILENCED) && whole)
		what = TR(NL_SILENCE_ON, "Silenced ");
	if (e.kind == UI_NL_STUN && whole)
		what = TR(NL_STUN, "Stun ");
	else if (e.kind == UI_NL_EMERG && (e.arg & 2u))
		what = TR(NL_EMERG_OVER, "Emerg. over ");
	else if (e.kind == UI_NL_EMERG && whole)
		what = TR(NL_SILENT_ALARM, "Silent alarm ");
	else if (e.kind == UI_NL_SILENCED && (e.arg & 2u))
		what = whole ? TR(NL_STUNNED_BY, "Stunned by ") : TR(NL_SILENCE_OFF, "Unsilenced ");
	else if (e.kind == UI_NL_WIPE && (e.arg & 2u))
		what = TR(NL_KILL, "Kill ");	// otar.md 65.3
	else if (e.kind == UI_NL_WIPED && (e.arg & 2u))
		what = TR(NL_KILLED_BY, "Kill from ");
	else if (e.kind == UI_NL_WIPE && whole)
		what = TR(NL_SANITIZE, "Sanitize ");
	else if (e.kind == UI_NL_WIPED && whole)
		what = TR(NL_SANITIZED, "Sanitized by ");
	sb_str(&b, what);
	if (e.kind == UI_NL_CHANGEOVER)
		sb_u32(&b, e.arg, 1);
	else if (e.id != 0)
		net_name(&b, e.id);
	if (e.kind == UI_NL_WIPE_NET && whole)
		sb_str(&b, TR(NL_WHOLE, " (all)"));
	if ((e.kind == UI_NL_WIPED || e.kind == UI_NL_SILENCED) && (e.arg & 0x100u))
		sb_str(&b, TR(NL_REFUSED, ": no"));
	sb_init(&b, it->value, sizeof it->value);
	if (e.utc == 0 || e.utc < (uint32_t)OTAR_EPOCH_UNIX) {
		sb_str(&b, "--");
	} else {
		// UTC, as the radio's clock screens: "12/11/2026 17:11" where the row has room beside its name, else
		// "12/11 17:11", else the time today or the date before (text alternates, longest first: row_text)
		uint16_t y;
		uint8_t mo, d, h, mi;
		uint32_t min = (e.utc - (uint32_t)OTAR_EPOCH_UNIX) / 60u, now = ui_view()->otar.now_min;
		otar_civil(min, &y, &mo, &d, &h, &mi);
		bool today = now != 0 && now / 1440u == min / 1440u;
		sb_str(&b, TEXT_ALT_OPEN);
		for (uint8_t form = 0; form < 3; form++) {
			if (form != 0)
				sb_str(&b, TEXT_ALT_NEXT);
			if (form < 2 || !today) {
				sb_u32(&b, mo, 2);
				sb_chr(&b, '/');
				sb_u32(&b, d, 2);
			}
			if (form == 0) {
				sb_chr(&b, '/');
				sb_u32(&b, y, 4);
			}
			if (form < 2)
				sb_chr(&b, ' ');
			if (form < 2 || today) {
				sb_u32(&b, h, 2);
				sb_chr(&b, ':');
				sb_u32(&b, mi, 2);
			}
		}
		sb_str(&b, TEXT_ALT_CLOSE);
	}
}

static const ui_scr_def_t net_log_screen = {
	.name = "net-log", .flags = SF_LIST, .prefix = TRN(NET_LOG_TITLE, "Net log"),
	.hint = TRN(HINT_BACK, "Back"), .empty = TRN(NL_EMPTY, "Nothing yet"),
	.count = netlog_count, .item = netlog_item,
};

// Positions (otar.md 53): row 0 the net's tracking (OK steps Off, 5, 15, 60 minutes and tells every member), row 1
// the area around this radio (Off, 1, 5, 25 km; 53.1) and row 2 what a member outside it does (Alert, Zeroize); then
// each member's last position: name, then distance and direction from here and the fix's age, or why there is none
#define TRK_ROWS	3u
static const uint8_t trk_steps[] = { 0, 5, 15, 60 };
static const uint8_t fen_steps[] = { 0, 1, 5, 25 };
static uint16_t trkpos_count(void)
{
	ui_trk_view_t t;
	uint16_t n = TRK_ROWS;
	while (n < 64u && ui_svc_net_track_item((uint8_t)(n - TRK_ROWS), &t))
		n++;
	return n;
}
static void trkpos_item(uint16_t i, ui_item_t *it)
{
	sbuf_t b;
	if (i == 0) {
		str_copy(it->label, sizeof it->label, TR(TRK_ROW, "Tracking"));
		sb_init(&b, it->value, sizeof it->value);
		uint8_t m = ui_svc_net_track_mins();
		if (m == 0) {
			sb_str(&b, TR(NET_OFF, "Off"));
		} else {
			sb_u32(&b, m, 1);
			sb_str(&b, TR(TRK_MIN, " min"));
		}
		return;
	}
	if (i == 1 || i == 2) {
		uint16_t km;
		bool zero;
		ui_svc_net_fence_view(&km, &zero);
		str_copy(it->label, sizeof it->label, i == 1 ? TR(FEN_ROW, "Area") : TR(FEN_ROW_OUT, "Outside it"));
		sb_init(&b, it->value, sizeof it->value);
		if (i == 2) {
			sb_str(&b, zero ? TR(FEN_ZERO, "Zeroize") : TR(FEN_ALERT, "Alert"));
		} else if (km == 0) {
			sb_str(&b, TR(NET_OFF, "Off"));
		} else {
			sb_u32(&b, km, 1);
			sb_str(&b, TR(FEN_KM, " km here"));
		}
		return;
	}
	ui_trk_view_t t;
	if (!ui_svc_net_track_item((uint8_t)(i - TRK_ROWS), &t))
		return;
	sb_init(&b, it->label, sizeof it->label);
	net_name(&b, t.id);
	sb_init(&b, it->value, sizeof it->value);
	if (t.state == UI_LOC_OUTSIDE)
		sb_str(&b, TR(FEN_OUT_TAG, "OUT "));
	if ((t.state == UI_LOC_GOT || t.state == UI_LOC_OUTSIDE) && t.range) {
		sb_range(&b, t.dist_m, t.bearing);
		sb_chr(&b, ' ');
	} else if (t.state == UI_LOC_NO_FIX) {
		sb_str(&b, TR(NM_LOC_NO_FIX, "no fix"));
		sb_chr(&b, ' ');
	} else if (t.state == UI_LOC_REFUSED) {
		sb_str(&b, TR(NM_WIPE_REFUSED, "refused"));
		return;
	}
	sb_age(&b, (t.age_s < 4000000u ? t.age_s : 4000000u) * 1000u);
}
static void trkpos_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i == 1 || i == 2) {
		uint16_t km;
		bool zero;
		ui_svc_net_fence_view(&km, &zero);
		if (i == 1) {
			uint8_t k = 0;
			while (k < sizeof fen_steps && fen_steps[k] != km)
				k++;
			km = fen_steps[(k + 1u) % sizeof fen_steps];
		} else {
			zero = !zero;
		}
		uint8_t r = ui_svc_net_fence_set(km, zero);
		ui_toast(r == UI_NET_OK ? TR(TRK_TELLING, "Telling every member") :
			 r == UI_NET_NO_FIX ? TR(FEN_WHY_FIX, "No position here: GPS needed") :
			 r == UI_NET_NOT_NC ? TR(TRK_WHY_NOT_NC, "Net controls only") : TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
		ui_dirty();
		return;
	}
	if (i != 0)
		return;
	uint8_t m = ui_svc_net_track_mins(), k = 0;
	while (k < sizeof trk_steps && trk_steps[k] != m)
		k++;
	uint8_t next = trk_steps[(k + 1u) % sizeof trk_steps];
	uint8_t r = ui_svc_net_track_set(next);
	ui_toast(r == UI_NET_OK ? (next != 0 ? TR(TRK_TELLING, "Telling every member") : TR(TRK_OFF, "Tracking off: telling them")) :
		 r == UI_NET_NOT_NC ? TR(TRK_WHY_NOT_NC, "Net controls only") : TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
	ui_dirty();
}
static const ui_scr_def_t net_pos_screen = {
	.name = "net-positions", .flags = SF_LIST, .prefix = TRN(TRK_TITLE, "Positions"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = trkpos_count, .item = trkpos_item, .select = trkpos_select,
};

static const ui_scr_def_t net_keys_screen = {
	.name = "net-keys", .flags = SF_LIST | SF_NUMBERED | SF_HINT_FN, .prefix = TRN(NET_THIS_ROW, "This radio"),
	.hint_fn = nk_hint,
	.count = nk_count, .item = nk_item, .select = nk_select, .body = nk_body, .key = nk_key, .enter = nk_enter,
};

#if CONFIG_BT01 && CONFIG_BT01_RF
// The Net screen's words, then the Net keys screen's (the keys in use and coming), for a BT01 mic's Net page
// (ui_bt01_rf.c), in t
void ui_net_mic_text(char *t, size_t cap)
{
	str_copy(t, cap, net_body());
	size_t n = strlen(t);
	if (n + 2u < cap) {
		t[n++] = '\n';
		str_copy(t + n, cap - n, nk_body());
	}
}
#endif
#endif

#endif
