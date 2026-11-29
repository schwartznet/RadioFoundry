// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN for the UI (ui_svc.h, docs/spec/key-pin.md): core/keypin on the UI task's clock
#include "config.h"
#if CONFIG_KEY_PIN
#include "ui/ui_svc.h"
#include "hal_time.h"
#include "keypin/keypin.h"
#include "storage/storage.h"

// Also true once the settings were lost with keys still stored (key-pin.md 5.1): every gate that asks this locks,
// the PIN screen says why (ui_svc_keypin_lost) and no PIN opens it
bool ui_svc_keypin_is_set(void)
{
	return keypin_is_set() || keypin_lost();
}

bool ui_svc_keypin_lost(void)
{
	return keypin_lost();
}

#if CONFIG_ZEROIZE
bool ui_svc_keypin_lost_wipe(void)
{
	// A settings area found as another firmware's (or ours, damaged past reading) takes no write, the wipe's
	// neither: claimed first, by the housekeeping task before the wipe's first step (settings_poll, or the wipe
	// itself). The owner asked for it with OK held under "Settings lost"
	(void)storage_claim_request();
	return ui_svc_clear_keys_start();
}
#endif

bool ui_svc_keypin_set(const char *pin, uint8_t len)
{
	return keypin_set(pin, len);
}

void ui_svc_keypin_clear(void)
{
	keypin_clear();
}

uint8_t ui_svc_keypin_try(const char *pin, uint8_t len, uint32_t *wait_ms)
{
	uint32_t now = hal_millis();
	keypin_result_t r = keypin_try(pin, len, now);
	*wait_ms = keypin_wait_ms(now);
	return r == KEYPIN_RIGHT ? UI_KP_RIGHT : r == KEYPIN_WAIT ? UI_KP_WAIT :
	       r == KEYPIN_UNSAVED ? UI_KP_UNSAVED : r == KEYPIN_WIPE ? UI_KP_WIPE : UI_KP_WRONG;
}

int32_t ui_svc_keypin_wipe_get(void)
{
	return keypin_wipe_after();
}

bool ui_svc_keypin_wipe_set(int32_t n)
{
	return n >= 0 && n <= 255 && keypin_set_wipe_after((uint8_t)n);
}

uint32_t ui_svc_keypin_wait_ms(void)
{
	return keypin_wait_ms(hal_millis());
}

uint8_t ui_svc_keypin_wrong(void)
{
	return keypin_wrong();
}
#endif
