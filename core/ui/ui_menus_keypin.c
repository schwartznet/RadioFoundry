// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN screens. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if CONFIG_KEY_PIN
// ======================= The key PIN (docs/spec/key-pin.md) =======================
// arg KP_ASK: typed to open a key screen (ui_kp_ask), then that screen in its place. KP_NEW: a new PIN, typed twice
// (Settings > Privacy > Key PIN while none is set, or Change). KP_MANAGE: Change PIN, Turn off. 4 to 8 digits shown as
// stars, BACK takes the last one back and with none typed leaves, OK takes them

static char kp_pin[KEYPIN_MAX], kp_pin2[KEYPIN_MAX];	// the digits typed; KP_NEW: the first entry, then the second
static uint8_t kp_len;		// digits in the entry being typed
static uint8_t kp_len1;		// KP_NEW: the first entry's length once OK took it, 0 while it is typed
static uint8_t kp_to_scr = SCR_COUNT;	// KP_ASK: where the right PIN goes (SCR_COUNT: back to the screen under it)
static uint16_t kp_to_arg, kp_to_focus;
static bool kp_to_focused;
static bool kp_to_import;	// KP_ASK: the right PIN starts a zone offer's import into zone kp_to_arg (kp_ask_import)
static bool kp_to_silence;	// KP_ASK: the right PIN ends radio silence (ui_kp_ask_silence)
static void (*kp_to_do)(void);	// KP_ASK: the right PIN does this, back on the screen under it (ui_kp_ask_then)
static char kp_text[64];	// the body
static char kp_toast[48];	// a wrong PIN's toast (its own: the body is built again at every draw)

// The key screens (ui_nav.h): Privacy and what it opens, and Tools > Net > Key fill and what it opens. The emergency wipe's
// screen (typed on Home or while locked) is not one, so the wipe never waits for a PIN; nor is the PIN typed to open them
bool ui_kp_guarded(uint8_t scr, uint16_t arg)
{
	switch (scr) {
	case SCR_GROUP:
		return arg < GROUPS && groups[arg].items == s_privacy;
	case SCR_KEY_PIN:
		return arg != KP_ASK;
	case SCR_WIPE:
		return arg == WIPE_ASK_KEYS_ONLY || arg == WIPE_RUN_KEYS_ONLY;	// Clear all keys
	case SCR_CONFIRM:	// Factory reset: it turns the PIN off and the keys stay (key-pin.md 5)
	case SCR_WIPE_CODE:
	case SCR_KEYS:
	case SCR_KEY_DETAIL:
	case SCR_KEY_GEN_PICK:
	case SCR_KEY_SEND:
	case SCR_KEY_FILL:
	case SCR_GROUP_KEY:
	case SCR_KEY_GEN:
	case SCR_NET_KEYS:
	case SCR_NET:
	case SCR_NET_MEMBERS:
	case SCR_NET_STATUS:
	case SCR_NET_MEMBER:
	case SCR_NET_LOCATION:
	case SCR_NET_MSTAT:
	case SCR_NET_ROLLCALL:
	case SCR_NET_GO:
	case SCR_NET_REKEY:
	case SCR_NET_SEND:
	case SCR_NET_POLICY:
	case SCR_NET_PIN:
	case SCR_KEY_FILL_MENU:
		return true;
	default:
		return false;
	}
}

uint16_t ui_kp_target(uint8_t scr, uint16_t arg)
{
	kp_to_scr = scr;
	kp_to_arg = arg;
	kp_to_focused = false;
	kp_to_import = false;
	kp_to_silence = false;
	kp_to_do = NULL;
	return KP_ASK;
}

void ui_kp_ask_then(void (*fn)(void))
{
	ui_kp_ask(SCR_COUNT, 0);
	kp_to_do = fn;
}

void ui_kp_ask(uint8_t scr, uint16_t arg)
{
	ui_push(SCR_KEY_PIN, ui_kp_target(scr, arg));
}

#if CONFIG_ZONE_SHARE
// The PIN screen over a zone offer's Import (zone-share.md 5.6): the right PIN goes back to the screen under it and
// starts the import into zone there, whole
static void kp_ask_import(uint16_t zone)
{
	ui_kp_ask(SCR_COUNT, zone);
	kp_to_import = true;
}
#endif

#if CONFIG_RADIO_SILENCE
void ui_kp_ask_silence(void)
{
	ui_kp_ask(SCR_COUNT, 0);
	kp_to_silence = true;
}
#endif

#if CONFIG_ZEROIZE
// A wipe the PIN screen starts (the Nth wrong PIN, key-pin.md 4.1; "Settings lost", 5.1) ends radio silence: its
// Off sits behind the PIN nobody has, and the keys-only wipe keeps the PIN. Without this a forgotten PIN left the
// whole wipe as the only way to make the radio answer again (radio-silence.md 4)
static void kp_silence_end(void)
{
#if CONFIG_RADIO_SILENCE
	if (ui_svc_setting_get(UI_SET_SILENCE) != 0) {
		ui_svc_setting_set(UI_SET_SILENCE, 0);
		ui_svc_apply(UI_SET_SILENCE, 0);
	}
#endif
}
#endif

void ui_kp_open_privacy(void)
{
	for (uint8_t g = 0; g < GROUPS; g++) {
		if (groups[g].items == s_privacy) {
			ui_push(SCR_GROUP, g);	// a key screen: ui_push asks for the PIN first
			return;
		}
	}
}

void ui_kp_focus(uint16_t focus)
{
	kp_to_focus = focus;
	kp_to_focused = true;
}

static void kp_forget(void)
{
	memset(kp_pin, 0, sizeof kp_pin);
	memset(kp_pin2, 0, sizeof kp_pin2);
	kp_len = kp_len1 = 0;
}

void ui_kp_forget(void)
{
	kp_forget();
}

static char *kp_entry(void)
{
	return (ui_frame()->arg == KP_NEW || ui_frame()->arg == KP_DURESS) && kp_len1 > 0 ? kp_pin2 : kp_pin;
}

// "30 s", "2 min": a wait, rounded up
static void kp_wait_text(sbuf_t *b, uint32_t ms)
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

// Manage: Change PIN, Turn off, and in a net build the duress PIN (otar.md 54): Duress PIN, On duress
#define KP_MANAGE_ROWS	(CONFIG_OTAR ? 4u : 2u)
static uint16_t kp_count(void) { return ui_frame()->arg == KP_MANAGE ? KP_MANAGE_ROWS : 1; }

static void kp_item(uint16_t i, ui_item_t *it)
{
	if (ui_frame()->arg == KP_MANAGE) {
#if CONFIG_OTAR
		if (i >= 2) {
			str_copy(it->label, sizeof it->label, i == 2 ? TR(KP_ROW_DURESS, "Duress PIN") : TR(KP_ROW_ON_DURESS, "On duress"));
			str_copy(it->value, sizeof it->value, i == 2 ? (ui_svc_duress_is_set() ? TR(KP_DURESS_SET, "Set") : TR(NET_OFF, "Off")) :
				 ui_svc_duress_zero() ? TR(FEN_ZERO, "Zeroize") : TR(FEN_ALERT, "Alert"));
			return;
		}
#endif
		str_copy(it->label, sizeof it->label, i == 0 ? TR(KP_ROW_CHANGE, "Change PIN") : TR(KP_ROW_OFF, "Turn off"));
		if (i == 1)
			it->flags |= UI_ITEM_WARN;
		return;
	}
	str_copy(it->label, sizeof it->label, ui_frame()->arg == KP_ASK ? TR(KP_LABEL_PIN, "PIN") :
		kp_len1 == 0 ? TR(KP_LABEL_NEW, "New PIN") : TR(KP_LABEL_AGAIN, "Again"));
	uint8_t k = 0;
	for (; k < kp_len; k++)
		it->value[k] = '*';
	if (kp_len < KEYPIN_MAX)
		it->value[k++] = '_';
	it->value[k] = 0;
	it->flags |= UI_ITEM_EDIT;
}

static const char *kp_body(void)
{
	sbuf_t b;
	sb_init(&b, kp_text, sizeof kp_text);
	switch (ui_frame()->arg) {
	case KP_ASK: {
		uint32_t wait = ui_svc_keypin_wait_ms();
		if (ui_svc_keypin_lost()) {
			// No PIN opens it (key-pin.md 5.1): the settings, and a PIN with them, were lost; the keys weren't
			sb_str(&b, TR(KP_BODY_LOST, "Settings lost: hold OK to zeroize"));
		} else if (wait != 0) {
			sb_str(&b, TR(KP_BODY_WAIT, "Too many wrong PINs. Wait "));
			kp_wait_text(&b, wait);
		} else {
			sb_str(&b, TR(KP_BODY_ASK, "Type the key PIN, then OK"));
		}
		break;
	}
	case KP_NEW:
		sb_str(&b, kp_len1 == 0 ? TR(KP_BODY_NEW, "4 to 8 digits, then OK. Asked before the key screens open") :
			TR(KP_BODY_AGAIN, "Type the PIN again, then OK"));
		break;
	case KP_DURESS:
		sb_str(&b, kp_len1 == 0 ? TR(KP_BODY_DURESS, "Opens as the PIN does and alarms your NC. 4-8 digits") :
			TR(KP_BODY_AGAIN, "Type the PIN again, then OK"));
		break;
	default:
		sb_str(&b, TR(KP_BODY_MANAGE, "Asked before the key screens open"));
		break;
	}
	return kp_text;
}

static const char *kp_hint(void)
{
	return ui_frame()->arg == KP_MANAGE ? TR(HINT_OK_PICK_BACK, "OK pick  Back") :
		TR(KP_HINT_TYPE, "0-9 type  OK  Back");
}

static const char *kp_title(void)
{
	return TR(KP_TITLE, "Key PIN");
}

// OK on KP_ASK: the PIN tried; right, the screen it was asked for opens in its place
static void kp_submit_ask(void)
{
	if (kp_len < KEYPIN_MIN) {
		ui_toast(TR(KP_TOAST_DIGITS, "The PIN has 4 to 8 digits"));
		return;
	}
	uint32_t wait;
	uint8_t r = ui_svc_keypin_try(kp_pin, kp_len, &wait);
	kp_forget();
	if (r == UI_KP_RIGHT) {
		uint8_t scr = kp_to_scr;
		uint16_t arg = kp_to_arg, focus = kp_to_focus;
		bool focused = kp_to_focused, import = kp_to_import, silence = kp_to_silence;
		void (*then)(void) = kp_to_do;
		kp_to_scr = SCR_COUNT;
		kp_to_focused = false;
		kp_to_import = false;
		kp_to_silence = false;
		kp_to_do = NULL;
		ui_kp_unlock();
		ui_pop();
		if (then != NULL)
			then();
		if (scr < SCR_COUNT) {
			ui_push(scr, arg);
			if (focused && ui_frame()->scr == scr)
				ui_frame()->focus = focus;
		}
#if CONFIG_ZONE_SHARE
		else if (import && offer_get()) {
			offer_import(arg);	// unlocked now: nothing more to ask, and the import takes every channel
		}
#else
		(void)import;
#endif
#if CONFIG_RADIO_SILENCE
		if (silence) {	// the side key's press, now allowed: as it does it (ui_app.c)
			ui_svc_setting_set(UI_SET_SILENCE, 0);
			ui_svc_apply(UI_SET_SILENCE, 0);
			ui_toast(TR(SILENCE_TOAST_OFF, "Radio silence off"));
		}
#else
		(void)silence;
#endif
		return;
	}
#if CONFIG_ZEROIZE
	if (r == UI_KP_WIPE) {
		// The last of "PIN wipe after" (key-pin.md 4.1): every key wiped, the channels kept, as Wipe all keys; the
		// radio restarts when it is done. Home meanwhile (the PIN screen has nothing left to open)
		ui_svc_beep(UI_BEEP_ERROR);
		kp_silence_end();
		(void)ui_svc_clear_keys_start();
		ui_go_home();
		ui_toast(TR(KP_TOAST_WIPED, "Too many wrong PINs: zeroizing"));
		return;
	}
#endif
	sbuf_t b;
	sb_init(&b, kp_toast, sizeof kp_toast);
	if (r == UI_KP_UNSAVED) {
		// The try couldn't be stored first, so the PIN wasn't looked at (key-pin.md 4): not "wrong"
		sb_str(&b, TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
	} else if (r == UI_KP_WAIT) {
		sb_str(&b, TR(KP_TOAST_WAIT, "Wait "));
		kp_wait_text(&b, wait);
	} else {
		sb_str(&b, TR(KP_TOAST_WRONG, "Wrong PIN"));
		if (wait != 0) {
			sb_str(&b, TR(KP_TOAST_WRONG_WAIT, ". Wait "));
			kp_wait_text(&b, wait);
		}
	}
	ui_svc_beep(UI_BEEP_ERROR);
	ui_toast(kp_toast);
}

#if CONFIG_OTAR
// OK on KP_DURESS: as KP_NEW, for the duress PIN (otar.md 54); never the key PIN itself
static void kp_submit_duress(void)
{
	if (kp_len < KEYPIN_MIN) {
		ui_toast(TR(KP_TOAST_DIGITS, "The PIN has 4 to 8 digits"));
		return;
	}
	if (kp_len1 == 0) {
		kp_len1 = kp_len;
		kp_len = 0;
		ui_dirty();
		return;
	}
	bool same = kp_len == kp_len1 && memcmp(kp_pin, kp_pin2, kp_len) == 0;
	uint8_t r = same ? ui_svc_duress_set(kp_pin, kp_len) : 1u;
	kp_forget();
	if (!same) {
		ui_toast(TR(KP_TOAST_DIFFER, "Not the same: type the PIN again"));
	} else if (r == 2u) {
		ui_toast(TR(KP_TOAST_DURESS_SAME, "Not the key PIN itself"));
	} else if (r != 0u) {
		ui_toast(TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
	} else {
		ui_frame()->arg = KP_MANAGE;
		ui_frame()->focus = 2;
		ui_toast(TR(KP_TOAST_DURESS_SET, "Duress PIN set"));
	}
	ui_dirty();
}
#endif

// OK on KP_NEW: the first entry taken, then the second compared with it and the PIN stored
static void kp_submit_new(void)
{
	if (kp_len < KEYPIN_MIN) {
		ui_toast(TR(KP_TOAST_DIGITS, "The PIN has 4 to 8 digits"));
		return;
	}
	if (kp_len1 == 0) {
		kp_len1 = kp_len;
		kp_len = 0;
		ui_dirty();
		return;
	}
	bool same = kp_len == kp_len1 && memcmp(kp_pin, kp_pin2, kp_len) == 0;
	bool stored = same && ui_svc_keypin_set(kp_pin, kp_len);
	kp_forget();
	if (!same) {
		ui_toast(TR(KP_TOAST_DIFFER, "Not the same: type the PIN again"));
	} else if (!stored) {
		ui_toast(TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
	} else {
		ui_kp_unlock();		// its owner, already past Privacy: not asked again until it locks
		ui_pop();
		ui_toast(TR(KP_TOAST_SET, "Key PIN set"));
		return;
	}
	ui_dirty();
}

static void kp_select(uint16_t i, bool hold)
{
	(void)hold;
	switch (ui_frame()->arg) {
	case KP_ASK:
		if (ui_svc_keypin_lost()) {
			// Settings lost with keys still stored (key-pin.md 5.1): OK held wipes the keys (the channels stay) and
			// the radio restarts with its key screens open, no PIN set. A press says so
			kp_forget();
			if (hold && ui_svc_keypin_lost_wipe()) {
#if CONFIG_ZEROIZE	// without the wipe nothing starts here (ui_svc_keypin_lost_wipe is false)
				kp_silence_end();
#endif
				ui_go_home();
				ui_toast(TR(KP_TOAST_LOST_WIPE, "Zeroizing. Don't switch off"));
			} else {
				ui_toast(TR(KP_TOAST_HOLD_WIPE, "Hold OK to zeroize"));
			}
			break;
		}
		kp_submit_ask();
		break;
	case KP_NEW:
		kp_submit_new();
		break;
#if CONFIG_OTAR
	case KP_DURESS:
		kp_submit_duress();
		break;
#endif
	default:
#if CONFIG_OTAR
		if (i == 2) {
			if (!ui_svc_duress_is_set()) {
				kp_forget();
				ui_frame()->arg = KP_DURESS;
				ui_frame()->focus = 0;
			} else if (!hold) {
				ui_toast(TR(KP_TOAST_HOLD_DURESS, "Hold OK to remove the duress PIN"));
			} else {
				ui_svc_duress_clear();
				ui_toast(TR(KP_TOAST_DURESS_OFF, "Duress PIN off"));
			}
			break;
		}
		if (i == 3) {
			ui_svc_duress_set_zero(!ui_svc_duress_zero());
			break;
		}
#endif
		if (i == 0) {
			kp_forget();
			ui_frame()->arg = KP_NEW;	// Change: a new PIN, typed twice, in this screen's place
			ui_frame()->focus = 0;
		} else if (!hold) {
			// Turn off removes the gate itself: OK held, not a press that followed another (ui.md 2.6)
			ui_toast(TR(KP_TOAST_HOLD_OFF, "Hold OK to turn the PIN off"));
		} else {
			ui_svc_keypin_clear();
			kp_forget();
			ui_pop();
			ui_toast(TR(KP_TOAST_OFF, "Key PIN off"));
			return;
		}
		break;
	}
	ui_dirty();
}

static bool kp_key(const input_event_t *ev)
{
	if (ui_frame()->arg == KP_MANAGE)
		return false;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && ev->gesture == GESTURE_PRESS) {
		if (kp_len < KEYPIN_MAX)
			kp_entry()[kp_len++] = (char)('0' + (ev->action - ACT_DIGIT_0));
		ui_dirty();
		return true;
	}
	if (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS) {
		if (kp_len > 0) {
			kp_entry()[--kp_len] = 0;	// takes the last digit back
		} else {
			kp_forget();		// none typed: leaves (the screen asked for stays shut)
			kp_to_scr = SCR_COUNT;
			ui_pop();
		}
		ui_dirty();
		return true;
	}
	return false;
}

static void kp_enter(void)
{
	kp_forget();
}

static const ui_scr_def_t key_pin_screen = {
	.name = "key-pin", .flags = SF_LIST | SF_HINT_FN, .prefix = TR_NONE, .title = kp_title, .hint_fn = kp_hint,
	.count = kp_count, .item = kp_item, .select = kp_select, .key = kp_key, .enter = kp_enter, .body = kp_body,
};
#endif

#endif
