// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The key PIN for the UI (ui_svc.h, docs/spec/key-pin.md): core/keypin on the UI task's clock
#include "config.h"
#if CONFIG_KEY_PIN
#include "ui/ui_svc.h"
#include "hal_time.h"
#include "keypin/keypin.h"
#include "storage/storage.h"
#if CONFIG_OTAR
#include <string.h>
#include "codeplug/codeplug_kv.h"
#include "settings/settings.h"
#include "support/entropy.h"
#include "support/hkdf.h"	// crypto_equal, crypto_wipe

// The duress PIN (otar.md 54): a fork codeplug record, salt (4), its hash as the key PIN's (16), flags (1: bit 0
// zeroize the net's keys); all zero: none. Read once, written by a storage job
#define DURESS_KEY	0x7E64u	// past the member and key names (0x7E00-0x7E5F)
#define DURESS_LEN	21u
static uint8_t duress_rec[DURESS_LEN];
static int8_t duress_known = -1;	// -1 not read yet

static void duress_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(DURESS_KEY, duress_rec, DURESS_LEN);
}

static bool duress_load(void)
{
	if (duress_known < 0) {
		if (codeplug_kv_get(DURESS_KEY, duress_rec, DURESS_LEN) != (int)DURESS_LEN)
			memset(duress_rec, 0, sizeof duress_rec);
		bool any = false;
		for (unsigned i = 4; i < 20u; i++)
			any = any || duress_rec[i] != 0;
		duress_known = any ? 1 : 0;
	}
	return duress_known == 1;
}

bool ui_svc_duress_is_set(void) { return duress_load(); }
bool ui_svc_duress_zero(void) { return duress_load() && (duress_rec[20] & 1u) != 0; }

uint8_t ui_svc_duress_set(const char *pin, uint8_t len)
{
	if (len < KEYPIN_MIN || len > KEYPIN_MAX)
		return 3;
	// Never the key PIN itself: typed, it would open as the PIN and alarm as well
	if (keypin_is_set()) {
		const settings_t *s = settings_peek();
		uint32_t salt = s->kp_salt;
		uint8_t want[KEYPIN_HASH_LEN];
		memcpy(want, s->kp_hash, sizeof want);
		settings_peek_end();
		uint8_t got[KEYPIN_HASH_LEN];
		keypin_hash(salt, pin, len, got);
		bool same = crypto_equal(got, want, KEYPIN_HASH_LEN);
		crypto_wipe(got, sizeof got);
		crypto_wipe(want, sizeof want);
		if (same)
			return 2;
	}
	if (storage_job_busy())
		return 1;
	(void)duress_load();
	uint8_t zero = duress_rec[20];
	uint32_t salt = 0;
	entropy_take((uint8_t *)&salt, sizeof salt);
	duress_rec[0] = (uint8_t)(salt >> 24);
	duress_rec[1] = (uint8_t)(salt >> 16);
	duress_rec[2] = (uint8_t)(salt >> 8);
	duress_rec[3] = (uint8_t)salt;
	keypin_hash(salt, pin, len, &duress_rec[4]);
	duress_rec[20] = zero;
	duress_known = 1;
	return storage_job_post(duress_job, NULL) ? 0u : 1u;
}

void ui_svc_duress_clear(void)
{
	memset(duress_rec, 0, sizeof duress_rec);
	duress_known = 0;
	(void)storage_job_post(duress_job, NULL);
}

void ui_svc_duress_set_zero(bool zero)
{
	(void)duress_load();
	duress_rec[20] = zero ? 1u : 0u;
	(void)storage_job_post(duress_job, NULL);
}

// The duress PIN typed (constant-time compare)
static bool duress_match(const char *pin, uint8_t len)
{
	if (!duress_load() || len < KEYPIN_MIN || len > KEYPIN_MAX)
		return false;
	uint32_t salt = ((uint32_t)duress_rec[0] << 24) | ((uint32_t)duress_rec[1] << 16) |
			((uint32_t)duress_rec[2] << 8) | duress_rec[3];
	uint8_t got[KEYPIN_HASH_LEN];
	keypin_hash(salt, pin, len, got);
	bool same = crypto_equal(got, &duress_rec[4], KEYPIN_HASH_LEN);
	crypto_wipe(got, sizeof got);
	return same;
}
#endif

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
#if CONFIG_OTAR
	// The duress PIN (otar.md 54): opens as the PIN does, counts no wrong try, and sends the silent emergency
	if (duress_match(pin, len)) {
		*wait_ms = 0;
		ui_svc_net_duress(ui_svc_duress_zero());
		return UI_KP_RIGHT;
	}
#endif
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
