// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The emergency wipe for the UI (ui_svc.h, docs/spec/zeroize.md): the code and the settings rows over core/zeroize,
// and the wipe as a storage job on the housekeeping task, which restarts the radio when every step went
#include "config.h"
#if CONFIG_ZEROIZE
#include "ui/ui_svc.h"
#include "board.h"
#include "hal_time.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "zeroize/zeroize.h"

_Static_assert(UI_WIPE_FAIL_KEYS == ZEROIZE_FAIL_KEYS && UI_WIPE_FAIL_SETTINGS == ZEROIZE_FAIL_SETTINGS &&
	       UI_WIPE_FAIL_CODEPLUG == ZEROIZE_FAIL_CODEPLUG && UI_WIPE_FAIL_NATIVE == ZEROIZE_FAIL_NATIVE &&
	       UI_WIPE_FAIL_PURGE == ZEROIZE_FAIL_PURGE && UI_WIPE_FAIL_RADIO == ZEROIZE_FAIL_RADIO, "the same bits");

static volatile uint8_t state;		// UI_WIPE_*: set by the UI task, then by the job
static volatile uint8_t failed;
static volatile bool posted;		// the job is in the slot or running
static volatile bool untold;		// a wipe ended with a step failed and the UI hasn't asked since (ui_svc_wipe_poll)
static volatile bool keys_req;		// this wipe erases the keys only, whatever the scope setting (Clear all keys)
static volatile bool all_req;		// ... the keys and the codeplug, whatever the scope setting (a net control's WIPE)

bool ui_svc_wipe_code_set(const char code[4])
{
	return zeroize_code_set(code);
}

bool ui_svc_wipe_code_check(const char code[4])
{
	return zeroize_code_check(code);
}

static void wipe_job(void *ctx)
{
	(void)ctx;
	uint8_t f = zeroize_run(keys_req || (!all_req && zeroize_keys_only()));
	failed = f;
	if (f == 0) {
		state = UI_WIPE_DONE;
		if (board.system != NULL && board.system->reboot != NULL) {
			board.system->reboot(HAL_REBOOT_NORMAL);	// does not return when it works
		}
	} else {
		state = UI_WIPE_FAILED;
		untold = true;
	}
	posted = false;
}

// The job slot may hold another write (a channel save): the wipe goes in as soon as it is free. The mark first: the
// job may have run by the time the post returns
static void post(void)
{
	if (state == UI_WIPE_RUNNING && !posted) {
		posted = true;
		if (!storage_job_post(wipe_job, NULL)) {
			posted = false;
		}
	}
}

// Every UI tick (ui_app.c). A wipe waiting for the job slot is posted once the slot is free: until 2026-11-29 only
// the wipe's own screen and the OTAR engine asked again, and a wipe started elsewhere (the PIN screen's "Settings
// lost" wipe, the Nth wrong PIN) never ran when the slot was taken at that moment, though the radio said it was
// wiping. True once when there is something to say: a wipe ended with a step failed, or the start left a wipe owed
// unfinished (zeroize_unfinished). The wipe's own screen shows the first by itself
bool ui_svc_wipe_poll(void)
{
	static bool start_told;
	post();
	bool tell = untold;
	if (tell) {
		untold = false;		// (only what was seen: the job may set it again at any moment)
	}
	tell = tell || (!start_told && zeroize_unfinished());
	start_told = true;
	return tell;
}

static bool start(bool keys_only, bool all)
{
	if (!posted) {
		keys_req = keys_only;
		all_req = all;
		failed = 0;
		state = UI_WIPE_RUNNING;
		post();
	}
	return true;
}

bool ui_svc_wipe_start(void)
{
	settings_t *st = settings_begin();
	st->zz_why = SETTINGS_WHY_WIPE;		// said at the next start (zeroize.md 4.7)
	settings_end(0);
	return start(false, false);
}

// Why the keys were wiped, once (zeroize.md 4.7): SETTINGS_WHY_*, cleared as it is read; 0 nothing to say, and nothing
// while a wipe is still owed (the start runs it again)
uint8_t ui_svc_wipe_why(void)
{
	settings_t *st = settings_begin();
	uint8_t why = zeroize_owed() == 0 ? st->zz_why : 0u;
	if (why != 0)
		st->zz_why = 0;
	settings_end(why != 0 ? hal_millis() : 0);
	return why;
}

bool ui_svc_clear_keys_start(void)
{
	return start(true, false);
}

bool ui_svc_wipe_all_start(void)
{
	return start(false, true);
}

uint8_t ui_svc_wipe_state(uint8_t *out)
{
	post();
	*out = failed;
	return state;
}

// The settings rows (ui_svc_storage.c hands these ids here)
int32_t ui_svc_wipe_get(uint8_t id)
{
	switch (id) {
	case UI_SET_WIPE_CODE: return zeroize_code_is_set();
	case UI_SET_WIPE_SCOPE: return zeroize_keys_only();
	case UI_SET_WIPE_CONFIRM: return zeroize_confirm();
	default: return zeroize_tries();
	}
}

bool ui_svc_wipe_set(uint8_t id, int32_t value)
{
	switch (id) {
	case UI_SET_WIPE_CODE:
		if (value != 0) {
			return false;	// a code is set with its digits (ui_svc_wipe_code_set)
		}
		zeroize_code_clear();
		return true;
	case UI_SET_WIPE_SCOPE:
		zeroize_set_keys_only(value != 0);
		return true;
	case UI_SET_WIPE_CONFIRM:
		zeroize_set_confirm(value != 0);
		return true;
	default:
		if (value < 0 || value > (int32_t)ZEROIZE_TRIES_MAX) {
			return false;
		}
		zeroize_set_tries((uint8_t)value);
		return true;
	}
}
#endif
