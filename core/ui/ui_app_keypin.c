// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe's key sequence state and the key PIN's lock (key-pin.md 3). Part of ui_app.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_APP_PART

#if CONFIG_ZEROIZE
static zeroize_seq_t wipe_seq;		// the emergency wipe's key sequence (docs/spec/zeroize.md 3)
static uint8_t wipe_wrong;		// wrong codes typed while locked, since the keys were last unlocked
#endif
#if CONFIG_KEY_PIN
#define KP_IDLE_MS	(5u * 60u * 1000u)	// the key PIN locks again after this long without a key press
// Unlocked or not is keypin.c's (keypin_open, RAM only), so the host paths on other tasks read it too (key-pin.md 3, 10)
bool ui_kp_unlocked(void) { return keypin_open(); }
void ui_kp_unlock(void) { keypin_unlock(); }
static bool kp_set(void) { return ui_svc_keypin_is_set(); }
static uint32_t kp_key_ms;	// the last key press that isn't PTT: the key PIN's idle lock counts from it
// The key PIN locked again (5 minutes, the key lock) with a key screen on top: the radio goes Home, so the stored
// keys' check values or the member list don't stay on the display of a radio that says it is locked. Until 2026-11-29
// the screen stayed and only its keys asked for the PIN. Not the wipe's screen: a wipe confirmed or running is
// followed to its end there, and its question still asks for the PIN at the next key (kp_key)
static void kp_hide(void)
{
	if (sp != 0 && stack[sp].scr != SCR_WIPE && ui_svc_keypin_is_set() &&
	    (ui_kp_guarded(stack[sp].scr, stack[sp].arg) || stack[sp].scr == SCR_KEY_PIN))
		ui_go_home();
}
#else
static bool kp_set(void) { return false; }
#endif

#endif
