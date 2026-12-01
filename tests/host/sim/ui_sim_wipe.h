// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe's stubs (ui_svc.h, zeroize.md). Included by ui_sim.c in place, inside the file's top level;
// not a header of its own

// The emergency wipe (ui_svc.h, docs/spec/zeroize.md): the code kept as typed (the firmware keeps a salted hash), a
// wipe counted and done at once, or failed with the bits wipefail: set
static char sim_wipe_code[4];
static uint32_t sim_wipes;
static uint8_t sim_wipe_state, sim_wipe_fail;
bool ui_svc_wipe_code_set(const char code[4])
{
	memcpy(sim_wipe_code, code, sizeof sim_wipe_code);
	sim_late[UI_SET_WIPE_CODE - UI_SET_RAM_COUNT] = 1;
	return true;
}
bool ui_svc_wipe_code_check(const char code[4])
{
	return ui_svc_setting_get(UI_SET_WIPE_CODE) != 0 && memcmp(code, sim_wipe_code, sizeof sim_wipe_code) == 0;
}
static uint32_t sim_key_clears;
static bool sim_wipe_untold;	// a wipe failed, or wipeunfinished: said once by the UI's tick (ui_svc_wipe_poll)
bool ui_svc_clear_keys_start(void)
{
	sim_key_clears++;
	sim_wipe_state = sim_wipe_fail != 0 ? UI_WIPE_FAILED : UI_WIPE_DONE;
	sim_wipe_untold = sim_wipe_fail != 0;
	return true;
}
bool ui_svc_wipe_start(void)
{
	sim_wipes++;
	sim_wipe_state = sim_wipe_fail != 0 ? UI_WIPE_FAILED : UI_WIPE_DONE;
	sim_wipe_untold = sim_wipe_fail != 0;
	return true;
}
bool ui_svc_wipe_poll(void)
{
	bool tell = sim_wipe_untold;
	sim_wipe_untold = false;
	return tell;
}
uint8_t ui_svc_wipe_state(uint8_t *failed)
{
	*failed = sim_wipe_state == UI_WIPE_FAILED ? sim_wipe_fail : 0;
	return sim_wipe_state;
}

// The key PIN (ui_svc.h, docs/spec/key-pin.md): kept as typed (the firmware keeps a salted hash); the back-off by the
// firmware's own rule (keypin.h) on the simulated clock, and a try in keypin_try's order (core/keypin/keypin.c):
// counted as wrong and stored before the PIN is compared, not compared when that save fails (kpsavefail)
static char sim_kp[KEYPIN_MAX];
static uint8_t sim_kp_len, sim_kp_wrong;	// sim_kp_len 0: no PIN
static uint8_t sim_kp_stored;			// the wrong count the simulated flash holds
static uint32_t sim_kp_last;			// the last wrong try
static bool sim_kp_save_fails;			// kpsavefail: the settings save fails from now on
static bool sim_kp_lost;			// kplost: settings lost, keys still stored (key-pin.md 5.1)
bool ui_svc_keypin_is_set(void) { return sim_kp_len != 0 || sim_kp_lost; }
bool ui_svc_keypin_lost(void) { return sim_kp_lost; }
bool ui_svc_keypin_lost_wipe(void) { return ui_svc_clear_keys_start(); }
bool ui_svc_keypin_set(const char *pin, uint8_t len)
{
	if (!keypin_valid(pin, len))
		return false;
	memcpy(sim_kp, pin, len);
	sim_kp_len = len;
	sim_kp_wrong = sim_kp_stored = 0;
#if CONFIG_KEY_PIN
	keypin_note(true);
#endif
	return true;
}
void ui_svc_keypin_clear(void)
{
	memset(sim_kp, 0, sizeof sim_kp);
	sim_kp_len = sim_kp_wrong = sim_kp_stored = 0;
#if CONFIG_KEY_PIN
	keypin_note(false);
#endif
}
uint32_t ui_svc_keypin_wait_ms(void) { return keypin_wait_left(sim_kp_wrong, sim_kp_last, now_ms); }
uint8_t ui_svc_keypin_wrong(void) { return sim_kp_wrong; }
uint8_t ui_svc_keypin_try(const char *pin, uint8_t len, uint32_t *wait_ms)
{
	uint8_t r;
	uint8_t before = sim_kp_wrong;
	if (ui_svc_keypin_wait_ms() != 0) {
		r = UI_KP_WAIT;
	} else {
		// Counted, then stored, then compared
		sim_kp_wrong = sim_kp_wrong < KEYPIN_WRONG_MAX ? (uint8_t)(sim_kp_wrong + 1u) : sim_kp_wrong;
		if (!sim_kp_save_fails)
			sim_kp_stored = sim_kp_wrong;
		if (sim_kp_stored != sim_kp_wrong) {
			sim_kp_wrong = before;	// not stored: not compared, not counted
			r = UI_KP_UNSAVED;
		} else if (sim_kp_len != 0 && len == sim_kp_len && memcmp(pin, sim_kp, len) == 0) {
			sim_kp_wrong = 0;	// stored at the next settings poll
			sim_kp_stored = 0;
			r = UI_KP_RIGHT;
		} else {
			sim_kp_last = now_ms;
			r = UI_KP_WRONG;
			// PIN wipe after (key-pin.md 4.1, keypin_try): the Nth wrong one in a row; the count starts again
			int32_t limit = ui_svc_setting_get(UI_SET_KP_WIPE);
			if (limit != 0 && sim_kp_wrong >= limit) {
				sim_kp_wrong = sim_kp_stored = 0;
				r = UI_KP_WIPE;
			}
		}
	}
	*wait_ms = ui_svc_keypin_wait_ms();
	return r;
}
