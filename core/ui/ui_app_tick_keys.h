// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// app_tick's emergency wipe, key fill and group key steps (a wipe posted or unfinished, the backlight). Included by ui_app.c in place, inside app_tick;
// not a header of its own

#if CONFIG_ZEROIZE
	// A wipe waiting for the job slot is posted from here, and one that didn't finish is said where it has no screen
	// of its own to say so: started by the PIN screen or a net control, or owed at the start (zeroize.md 4.5, 4.6)
	if (ui_svc_wipe_poll() && stack[sp].scr != SCR_WIPE) {
		ui_toast(TR(WIPE_TOAST_UNFINISHED, "Zeroize unfinished: service the radio"));
		wake_req = true;
	}
	// The first tick after a start: why the keys are gone, said once (4.7). Found on the bench: after the PIN's wipe
	// the radio came up with NO KEY and nothing said why
	static bool why_told;
	if (!why_told) {
		why_told = true;
		uint8_t why = ui_svc_wipe_why();
		if (why != 0) {
			ui_toast(why == SETTINGS_WHY_PIN ? TR(WIPE_WHY_PIN, "Zeroized: too many wrong PINs") :
				 why == SETTINGS_WHY_NET ? TR(WIPE_WHY_NET, "Zeroized by net control") :
				 TR(WIPE_WHY_WIPE, "Zeroized"));
			wake_req = true;
		}
	}
#endif
#if CONFIG_OTAR
	// A net just started asks for its PIN; a take over waiting is shown over the screen open (otar.md 58.1)
	if (ui_net_poll(stack[sp].scr))
		wake_req = true;
#endif
#if CONFIG_LONE_WORKER
	// Lone worker (docs/spec/lone-worker.md): no key for its minutes asks "Are you OK?", then sends the emergency
	uint8_t lone = ui_lone_tick(stack[sp].scr, now_ms);
	if (lone & UI_LONE_WAKE)
		wake_req = true;
	if (lone & UI_LONE_DRAW)
		dirty = true;
	if (lone & UI_LONE_ALERT) {
		ui_svc_beep(UI_BEEP_CALL_ALERT);
		vibrate(UI_VIBE_EMERGENCY);
	}
#endif
#if CONFIG_SURVIVAL
	// Survival mode (docs/spec/survival-mode.md): on or off by its setting and the battery; the GPS by the net's needs
	if (ui_surv_tick() & UI_SURV_DRAW)
		dirty = true;
#endif
#if CONFIG_KEY_FILL
	// The key fill session runs in svc_tick; its screen keeps the backlight on (key-fill.md 9)
	if (stack[sp].scr == SCR_KEY_FILL)
		wake_req = true;
#endif
#if CONFIG_GROUP_KEY_FILL
	// So does the group key session's (group-key-fill.md 7)
	if (stack[sp].scr == SCR_GROUP_KEY || stack[sp].scr == SCR_KEY_GEN)
		wake_req = true;
	// Privacy > Generate a key: a key saved opens its details (group-key-fill.md 8.2)
	if (stack[sp].scr == SCR_KEY_GEN)
		ui_kg_poll();
#endif
