// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Lone worker (docs/spec/lone-worker.md), included by ui_menus.c: no key, knob or PTT for the minutes Settings > Talk >
// Lone worker sets, and the radio asks "Are you OK?" for LW_ASK_MS, beeping and vibrating; any key answers and the
// time starts again; no answer sends the emergency the emergency key sends (the DMR alarm, and in a net the encrypted
// one with the fix, otar.md 54). Paused under radio silence (it must not give the radio away on its own) and while an
// emergency is on. Part of ui_menus.c, which #includes this file, so it shares that file's static helpers; compiled
// on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART
#if CONFIG_LONE_WORKER

#define LW_ASK_MS	30000u	// "Are you OK?" this long before the emergency
#define LW_BEEP_MS	2000u	// a beep and a buzz this often while it asks
#define LW_KEY_MS	2000u	// a key on the screen is its key handler's to take: the tick waits this long for it
#define LW_FAIL_BEEP_MS	10000u	// nothing could be sent: a beep and a buzz this often until a key
#define LW_RETRY_MS	60000u	// ... and the emergency tried again this often (the channel may have changed)

enum { LW_WATCH, LW_ASK, LW_SENT };
static struct {
	uint8_t st;
	uint32_t at;		// LW_ASK: when it started asking; LW_SENT: when the emergency went
	uint32_t beep;		// the last beep while asking (LW_SENT failed: the last alarm)
	uint32_t retry;		// LW_SENT failed: the last try
	uint32_t from;		// the watch counts from here at the earliest: a pause's end (the emergency over, radio
				// silence off, the setting turned on) or an answer, though the last key was long before
	bool failed;		// LW_SENT: nothing could be sent
	bool paused;		// paused at the last pass: the first pass after it starts the watch (from); the passes
				// come seldom while the screen is dark, so not a time stamped while paused
} lw;
static char lw_text[64];

static bool lw_paused(void)
{
	if (ui_svc_setting_get(UI_SET_LONE) <= 0)
		return true;
#if CONFIG_RADIO_SILENCE
	if (ui_svc_setting_get(UI_SET_SILENCE) != 0)
		return true;
#endif
	return ui_svc_emergency_active();
}

// Answered (a key on the screen, or PTT): watching again from now
static void lw_answered(void)
{
	lw.st = LW_WATCH;
	lw.from = ui_st.now_ms;
	ui_toast(TR(LONE_TOAST_OK, "OK: lone worker timer restarted"));
}

// True: something went (the DMR alarm, or the net's)
static bool lw_send(void)
{
	bool net = false;
#if CONFIG_OTAR
	net = ui_svc_net_emergency(true);	// in a net, its net control told too, encrypted (otar.md 54)
#endif
	if (ui_svc_emergency(true))
		ui_toast(TR(LONE_TOAST_SENT, "Lone worker: EMERGENCY sent: hold Emergency to cancel"));
	else if (net)
		ui_toast(TR(LONE_TOAST_SENT_NET, "Lone worker: alarm sent to net control"));
	else {
		ui_toast(TR(EMERG_WHY_NEEDS_DMR_AND_ID, "Emergency needs a DMR channel and ID"));
		return false;
	}
	return true;
}

uint8_t ui_lone_tick(uint8_t top, uint32_t now)
{
	uint32_t idle = input_key_idle_ms();
	// The question left under another screen (an emergency alarm heard, a banner's screen) and answered or sent since:
	// gone as soon as it is on top again, not shown at 0 s
	if (lw.st != LW_ASK && top == SCR_LONE)
		ui_pop();
	if (lw_paused()) {
		if (lw.st == LW_ASK && top == SCR_LONE)
			ui_pop();
		lw.st = LW_WATCH;
		lw.paused = true;
		return 0;
	}
	if (lw.paused) {
		lw.paused = false;
		lw.from = now;
	}
	if (lw.st == LW_WATCH) {
		uint32_t quiet = idle < (uint32_t)(now - lw.from) ? idle : (uint32_t)(now - lw.from);
		if (quiet < (uint32_t)ui_svc_setting_get(UI_SET_LONE) * 60000u)
			return 0;
		lw.st = LW_ASK;
		lw.at = lw.beep = now;
		ui_push(SCR_LONE, 0);
		return UI_LONE_WAKE | UI_LONE_ALERT;
	}
	uint32_t since = now - lw.at;
	if (lw.st == LW_SENT) {
		if (idle < since) {
			lw.st = LW_WATCH;	// a key after the emergency: watching again
			lw.from = now;
			return 0;
		}
		// Nothing went (an FM channel, no DMR ID): not left silent (found in review). An alarm here every
		// LW_FAIL_BEEP_MS, and the emergency tried again every LW_RETRY_MS, until a key
		if (!lw.failed)
			return 0;
		uint8_t r = UI_LONE_WAKE;	// awake: a dark screen's passes are too seldom for the alarm
		if ((uint32_t)(now - lw.beep) >= LW_FAIL_BEEP_MS) {
			lw.beep = now;
			r = UI_LONE_WAKE | UI_LONE_ALERT;
		}
		if ((uint32_t)(now - lw.retry) >= LW_RETRY_MS) {
			lw.retry = now;
			lw.failed = !lw_send();
			r = UI_LONE_WAKE | UI_LONE_ALERT;
		}
		return r;
	}
	// A key on the screen: its handler takes it (and the key does nothing else); the tick sees the key first, so it
	// waits for the handler. PTT, or a key the screen doesn't get, after LW_KEY_MS
	if (idle < since && top == SCR_LONE && idle < LW_KEY_MS)
		return UI_LONE_WAKE | UI_LONE_DRAW;
	if (idle < since) {
		if (top == SCR_LONE)
			ui_pop();
		lw_answered();
		return UI_LONE_WAKE;
	}
	if (since >= LW_ASK_MS) {
		if (top == SCR_LONE)
			ui_pop();
		lw.st = LW_SENT;
		lw.at = lw.beep = lw.retry = now;
		lw.failed = !lw_send();
		return UI_LONE_WAKE | UI_LONE_ALERT;
	}
	uint8_t r = UI_LONE_WAKE | UI_LONE_DRAW;
	if ((uint32_t)(now - lw.beep) >= LW_BEEP_MS) {
		lw.beep = now;
		r |= UI_LONE_ALERT;
	}
	return r;
}

static uint16_t lone_count(void) { return 0; }

static void lone_item(uint16_t i, ui_item_t *it)
{
	(void)i;
	(void)it;
}

static const char *lone_body(void)
{
	uint32_t since = lw.st == LW_ASK ? (uint32_t)(ui_st.now_ms - lw.at) : 0u;
	uint32_t left = since < LW_ASK_MS ? (LW_ASK_MS - since + 999u) / 1000u : 0u;
	sbuf_t b;
	sb_init(&b, lw_text, sizeof lw_text);
	sb_str(&b, TR(LONE_BODY_ASK, "Are you OK? Emergency in "));
	sb_u32(&b, left, 1);
	sb_str(&b, " s");
	return lw_text;
}

static const char *lone_hint(void) { return TR(LONE_HINT, "Any key: I'm OK"); }

static bool lone_key(const input_event_t *ev)
{
	if (ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_LONG || ev->action == ACT_ENC_STEP) {
		ui_pop();
		lw_answered();
	}
	ui_dirty();
	return true;		// the answer only: the key does nothing else
}

static const ui_scr_def_t lone_screen = {
	.name = "lone-worker", .flags = SF_LIST | SF_HINT_FN,
	.prefix = TRN(SET_LABEL_LONE, "Lone worker"), .hint_fn = lone_hint, .empty = TR_NONE,
	.count = lone_count, .item = lone_item, .key = lone_key, .body = lone_body,
};
#endif

#endif
