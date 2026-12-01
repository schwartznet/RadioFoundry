// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe: Wipe code and the wipe screen. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if CONFIG_ZEROIZE
// ======================= Settings > Privacy > Wipe code (docs/spec/zeroize.md 2) =======================
// Four digits, typed twice; the radio keeps a salted hash (ui_svc_wipe_code_set). The digits typed are shown as stars

#define WC_LEN		4
static char wc_digits[2 * WC_LEN];	// the code, then the same again
static uint8_t wc_len;

static void wc_forget(void)
{
	memset(wc_digits, 0, sizeof wc_digits);
	wc_len = 0;
}

static uint16_t wc_count(void) { return ui_svc_setting_get(UI_SET_WIPE_CODE) ? 2 : 1; }

static void wc_item(uint16_t i, ui_item_t *it)
{
	if (i == 1) {
		str_copy(it->label, sizeof it->label, TR(WIPE_ROW_CLEAR, "Clear code"));
		it->flags |= UI_ITEM_WARN;
		return;
	}
	str_copy(it->label, sizeof it->label, wc_len < WC_LEN ? TR(WIPE_LABEL_NEW_CODE, "New code") :
		TR(WIPE_LABEL_AGAIN, "Again"));
	uint8_t typed = wc_len < WC_LEN ? wc_len : (uint8_t)(wc_len - WC_LEN);
	for (uint8_t k = 0; k < WC_LEN; k++)
		it->value[k] = k < typed ? '*' : '-';
	it->value[WC_LEN] = 0;
	if (wc_len > 0)
		it->flags |= UI_ITEM_EDIT;
}

static const char *wc_body(void)
{
	return wc_len < WC_LEN ? TR(WIPE_BODY_TYPE, "Type 4 digits. Then on Home, or while locked, they and # zeroize the radio") :
		TR(WIPE_BODY_AGAIN, "Type the 4 digits again");
}

static void wc_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i == 1) {
		ui_svc_setting_set(UI_SET_WIPE_CODE, 0);
		wc_forget();
		ui_pop();
		ui_toast(TR(WIPE_TOAST_CLEARED, "Zeroize code cleared"));
		return;
	}
	wc_forget();		// OK starts over
	ui_dirty();
}

static bool wc_key(const input_event_t *ev)
{
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && ev->gesture == GESTURE_PRESS) {
		ui_frame()->focus = 0;
		wc_digits[wc_len++] = (char)('0' + (ev->action - ACT_DIGIT_0));
		if (wc_len == 2 * WC_LEN) {
			bool same = memcmp(wc_digits, &wc_digits[WC_LEN], WC_LEN) == 0;
			bool stored = same && ui_svc_wipe_code_set(wc_digits);
			wc_forget();
			if (!same) {
				ui_toast(TR(WIPE_TOAST_DIFFER, "Not the same: type the code again"));
			} else if (!stored) {
				ui_toast(TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
			} else {
				ui_pop();
				ui_toast(TR(WIPE_TOAST_SET, "Zeroize code set"));
				return true;
			}
		}
		ui_dirty();
		return true;
	}
	if (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS && wc_len > 0) {
		wc_digits[--wc_len] = 0;	// takes the last digit back
		ui_dirty();
		return true;
	}
	return false;
}

static void wc_enter(void)
{
	wc_forget();
}

static const ui_scr_def_t wipe_code_screen = {
	.name = "wipe-code", .flags = SF_LIST, .prefix = TRN(WIPE_TITLE_CODE, "Zeroize code"),
	.hint = TRN(WIPE_HINT_CODE, "0-9 type  Back"),
	.count = wc_count, .item = wc_item, .select = wc_select, .key = wc_key, .enter = wc_enter, .body = wc_body,
};

// ======================= The emergency wipe (docs/spec/zeroize.md 3, 4) =======================
// arg WIPE_ASK: the confirmation, OK wipes and any other key goes back; WIPE_RUN: the wipe going, then what failed.
// WIPE_ASK_KEYS_ONLY and WIPE_RUN_KEYS_ONLY: the same for Settings > Privacy > Clear all keys (zeroize.md 3.2). Its keys
// come here before the key lock (ui_app.c): a wipe typed on a locked radio is confirmed and followed without unlocking

// The emergency wipe's kind, read as it opens (a sanitize resets the setting before the screen says it is done):
// zeroize is the keys alone, sanitize everything (otar.md 12)
static bool wipe_sanitize;

void ui_wipe_open(bool confirm)
{
	wipe_sanitize = !ui_svc_setting_get(UI_SET_WIPE_SCOPE);
	ui_push(SCR_WIPE, confirm ? WIPE_ASK : WIPE_RUN);
	if (!confirm)
		ui_svc_wipe_start();
}

static bool wipe_asking(void)
{
	return ui_frame()->arg == WIPE_ASK || ui_frame()->arg == WIPE_ASK_KEYS_ONLY;
}

static bool wipe_keys_only(void)
{
	return ui_frame()->arg == WIPE_ASK_KEYS_ONLY || ui_frame()->arg == WIPE_RUN_KEYS_ONLY;
}

static bool wipe_zeroize(void)
{
	return wipe_keys_only() || !wipe_sanitize;
}

// Start (or try again) the wipe this screen is for
static void wipe_go(void)
{
	if (wipe_keys_only()) {
		ui_frame()->arg = WIPE_RUN_KEYS_ONLY;
		ui_svc_clear_keys_start();
	} else {
		ui_frame()->arg = WIPE_RUN;
		ui_svc_wipe_start();
	}
}

static uint8_t wipe_now(uint8_t *failed)
{
	*failed = 0;
	return wipe_asking() ? UI_WIPE_IDLE : ui_svc_wipe_state(failed);
}

static uint16_t wipe_count(void)
{
	uint8_t f, st = wipe_now(&f);
	return wipe_asking() || st == UI_WIPE_FAILED ? 1 : 0;
}

static void wipe_item(uint16_t i, ui_item_t *it)
{
	(void)i;
	str_copy(it->label, sizeof it->label, !wipe_asking() ? TR(WIPE_ROW_AGAIN, "Try again") :
		wipe_keys_only() ? TR(WIPE_ROW_CLEAR_KEYS, "Zeroize") :
		wipe_zeroize() ? TR(WIPE_ROW_NOW_KEYS, "Zeroize now") : TR(WIPE_ROW_NOW, "Sanitize now"));
	it->flags |= UI_ITEM_WARN;
}

static char wipe_text[96];

static const char *wipe_body(void)
{
	uint8_t f, st = wipe_now(&f);
	sbuf_t b;
	sb_init(&b, wipe_text, sizeof wipe_text);
	if (ui_frame()->arg == WIPE_ASK_KEYS_ONLY) {
		sb_str(&b, TR(WIPE_ASK_CLEAR_KEYS, "Zeroize every key now? Channels stay"));
	} else if (ui_frame()->arg == WIPE_ASK) {
		sb_str(&b, wipe_zeroize() ? TR(WIPE_ASK_KEYS, "Zeroize now?") :
			TR(WIPE_ASK_ALL, "Sanitize now? Keys and codeplug"));
	} else if (st == UI_WIPE_FAILED) {
		// Every step ran; these didn't finish (spec 4.5)
		static const tr_id_t parts[] = { TRN(WIPE_PART_KEYS, "keys area"), TRN(WIPE_PART_SETTINGS, "settings"),
			TRN(WIPE_PART_CODEPLUG, "codeplug"), TRN(WIPE_PART_NATIVE, "native area"),
			TRN(WIPE_PART_PURGE, "old copies"), TRN(WIPE_PART_RADIO, "radio RAM") };
		sb_str(&b, TR(WIPE_BODY_INCOMPLETE, "Not finished:"));
		const char *sep = " ";
		for (unsigned k = 0; k < sizeof parts / sizeof parts[0]; k++) {
			if (f & (1u << k)) {
				sb_str(&b, sep);
				sb_str(&b, tr(parts[k]));
				sep = ", ";
			}
		}
	} else if (st == UI_WIPE_DONE) {
		sb_str(&b, wipe_zeroize() ? TR(WIPE_BODY_KEYS_DONE, "Zeroized. Restarting") :
			TR(WIPE_BODY_DONE, "Sanitized. Restarting"));
	} else {
		sb_str(&b, wipe_zeroize() ? TR(WIPE_BODY_RUNNING, "Zeroizing. Don't switch off") :
			TR(WIPE_BODY_RUNNING_ALL, "Sanitizing. Don't switch off"));
	}
	return wipe_text;
}

static const char *wipe_hint(void)
{
	uint8_t f, st = wipe_now(&f);
	return ui_frame()->arg == WIPE_ASK_KEYS_ONLY ? TR(WIPE_HINT_CLEAR, "Hold OK zeroizes  Others cancel") :
		ui_frame()->arg == WIPE_ASK ? (wipe_zeroize() ? TR(WIPE_HINT_CONFIRM, "OK zeroizes  Others cancel") :
					       TR(WIPE_HINT_CONFIRM_ALL, "OK sanitizes  Others cancel")) :
		st == UI_WIPE_FAILED ? TR(WIPE_HINT_FAILED, "OK again  Back") : "";
}

static bool wipe_key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_LONG;
	uint8_t f, st = wipe_now(&f);
	if (wipe_asking()) {
		// Wipe all keys from the menu takes OK held (ui.md 2.6): "OK, OK" on Privacy erased every key. The
		// emergency wipe's own confirmation stays a press: its code was typed first, and it must be quick
		bool keys = ui_frame()->arg == WIPE_ASK_KEYS_ONLY;
		if (ev->action == ACT_SELECT && ev->gesture == (keys ? GESTURE_LONG : GESTURE_PRESS)) {
			wipe_go();
		} else if (keys && ev->action == ACT_SELECT) {
			if (ev->gesture == GESTURE_PRESS)
				ui_toast(TR(WIPE_HINT_CLEAR, "Hold OK zeroizes  Others cancel"));	// the hint row may be off
		} else if (press || ev->action == ACT_ENC_STEP) {
			ui_pop();	// anything else cancels
		}
		ui_dirty();
		return true;
	}
	if (st == UI_WIPE_FAILED && ev->gesture == GESTURE_PRESS) {
		if (ev->action == ACT_SELECT)
			wipe_go();
		else if (ev->action == ACT_BACK)
			ui_pop();
	}
	ui_dirty();
	return true;		// nothing else while it runs, nor leaves its result unread
}

// Zeroize all is named for itself: "Emergency Wipe" over it read as if the channels went too. The emergency one by
// its kind: zeroize (the keys) or sanitize (everything)
static const char *wipe_title(void)
{
	return wipe_keys_only() ? TR(SET_LABEL_CLEAR_KEYS, "Zeroize all") :
	       wipe_zeroize() ? TR(WIPE_TITLE_KEYS, "Emergency zeroize") : TR(WIPE_TITLE, "Emergency sanitize");
}

static const ui_scr_def_t wipe_screen = {
	.name = "wipe", .flags = SF_LIST | SF_HINT_FN, .prefix = TR_NONE, .title = wipe_title,
	.hint_fn = wipe_hint,
	.count = wipe_count, .item = wipe_item, .key = wipe_key, .body = wipe_body,
};
#endif

#endif
