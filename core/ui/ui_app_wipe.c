// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Keys on a key screen while the key PIN is locked, and the emergency wipe's key sequence. Part of ui_app.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_APP_PART

#if CONFIG_KEY_PIN
// A key screen on top while the key PIN is locked (it locked again with the screen open: the key lock, 5 minutes
// without a key): Back does what it does, so the user can always leave; any other key asks for the PIN first and does
// nothing else (key-pin.md 6). True: taken
static bool kp_key(const input_event_t *ev)
{
	if (keypin_open() || !ui_kp_guarded(stack[sp].scr, stack[sp].arg) ||
	    (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS) || !ui_svc_keypin_is_set())
		return false;
	if (ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_LONG || ev->action == ACT_ENC_STEP)
		ui_kp_ask(SCR_COUNT, 0);
	return true;
}
#endif

#if CONFIG_ZEROIZE
// The emergency wipe's key sequence (docs/spec/zeroize.md 3): four digits and # on Home (and in Find, which the first
// digit opens in channel mode), or on any screen while the keys are locked. The digits are never taken: they do what
// they do, so no other sequence behaves differently. # is taken only after the wipe code. True: taken
static bool wipe_seq_key(const input_event_t *ev)
{
	if (stack[sp].scr == SCR_WIPE && ui_scr[SCR_WIPE] != NULL) {
#if CONFIG_KEY_PIN
		if (kp_key(ev))
			return true;	// Clear all keys left open when the key PIN locked again: the PIN first, Back still cancels
#endif
		return ui_scr[SCR_WIPE]->key(ev);	// its confirmation and result, before the key lock
	}
	bool where = ui_st.locked || sp == 0 || (wipe_seq.n > 0 && sp == 1 && stack[1].scr == SCR_FIND);
	int d = digit_of(ev);
	if (where && d >= 0 && ev->gesture == GESTURE_PRESS) {
		zeroize_seq_digit(&wipe_seq, (char)('0' + d));
		return false;
	}
	if (!where || ev->action != ACT_CONTEXT || ev->gesture != GESTURE_PRESS) {
		zeroize_seq_reset(&wipe_seq);	// any other key, a long press, another screen: from the start again
		return false;
	}
	char code[ZEROIZE_CODE_LEN];
	if (!zeroize_seq_end(&wipe_seq, code) || ui_svc_setting_get(UI_SET_WIPE_CODE) == 0)
		return false;
	bool match = ui_svc_wipe_code_check(code);
	memset(code, 0, sizeof code);
	bool confirm = true;
	if (!match) {
		int32_t tries = ui_svc_setting_get(UI_SET_WIPE_TRIES);
		if (!ui_st.locked || tries <= 0 || ++wipe_wrong < tries)
			return false;	// # does what it does (the VFO entry, Find, the lock's toast)
		confirm = false;	// the nth wrong code while locked: at once
	} else {
		confirm = ui_svc_setting_get(UI_SET_WIPE_CONFIRM) != 0;
	}
	wipe_wrong = 0;
	if (!ui_st.locked) {
		ui_go_home();		// Find closes, the frequency typed goes: the code was neither
		entry_cancel();
	}
	ui_wipe_open(confirm);
	return true;
}
#endif

#endif
