// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The ui_svc.h calls for key names and Privacy > Generate a key's systems (docs/spec/key-check.md 6,
// group-key-fill.md 8.2): the names of the page of stored keys the list reads, a rename by a storage job, the systems
// of a type, and the type 6 system a generate makes on a radio without one
#include "config.h"
#include "codeplug/key_store.h"

#if KEY_STORE
#include <string.h>
#include "ui_svc.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/key_name.h"
#include "storage/storage.h"

_Static_assert(UI_KEY_NAME_MAX == KEY_NAME_LEN + 1u, "a name and its terminator");
_Static_assert(UI_SVC_SYSTEMS == CODEPLUG_SYSTEMS_RUN, "every system number a radio runs");

// The names of the page of stored keys ui_svc_key holds (ui_svc_storage.c): filled with it, so a list's rows read no
// flash of their own
static struct {
	uint16_t first, n;
	char name[UI_SVC_KEYS_PAGE][KEY_NAME_LEN + 1];
} names;

void ui_svc_keys_page_names(uint16_t first, const struct key_entry_s *e, uint16_t n)
{
	names.first = first;
	names.n = n < UI_SVC_KEYS_PAGE ? n : (uint16_t)UI_SVC_KEYS_PAGE;
	key_name_window(e, names.n, names.name);
}

void ui_svc_key_name(uint16_t i, char out[UI_KEY_NAME_MAX])
{
	out[0] = 0;
	if (i >= names.first && i < names.first + names.n)
		memcpy(out, names.name[i - names.first], UI_KEY_NAME_MAX);
}

// A rename waiting for the housekeeping task
static struct {
	uint8_t system, alg;
	uint16_t key_id;
	char name[KEY_NAME_LEN + 1];
} ren;
static volatile bool ren_busy;	// the job holds ren: a second rename waits for it

static void rename_job(void *ctx)
{
	(void)ctx;
	(void)key_name_put(ren.system, ren.alg, ren.key_id, ren.name);
	ren_busy = false;
}

uint8_t ui_svc_key_name_set(uint8_t system, uint8_t alg, uint16_t key_id, const char *name)
{
	if (name == NULL || !key_name_ok(name))
		return UI_KN_BAD;
	// Full: said now, not lost in the job (a name removed always fits)
	if (name[0] != 0 && !key_name_room(system, alg, key_id))
		return UI_KN_FULL;
	if (ren_busy)
		return UI_KN_BUSY;
	ren.system = system;
	ren.alg = alg;
	ren.key_id = key_id;
	memset(ren.name, 0, sizeof ren.name);
	memcpy(ren.name, name, strlen(name));
	ren_busy = true;
	if (storage_job_post(rename_job, NULL))
		return UI_KN_OK;
	ren_busy = false;
	return UI_KN_BUSY;
}

#if CODEPLUG_MODE_RECORDS
uint8_t ui_svc_systems_of(uint8_t type, uint8_t *out)
{
	codeplug_system_t s;
	uint8_t block[CODEPLUG_SYS_HDR], n = 0;
	for (uint8_t i = 0; i < CODEPLUG_SYSTEMS_RUN; i++)
		if (codeplug_system(i, &s, block, 0) >= 0 && s.type == type)
			out[n++] = i;
	return n;
}

void ui_svc_system_name(uint8_t n, char *out)
{
	codeplug_system_t s;
	uint8_t block[CODEPLUG_SYS_HDR];
	memset(&s, 0, sizeof s);
	if (codeplug_system(n, &s, block, 0) < 0)
		s.name[0] = 0;
	memcpy(out, s.name, CODEPLUG_NAME_LEN);
	out[CODEPLUG_NAME_LEN] = 0;
}
#else
uint8_t ui_svc_systems_of(uint8_t type, uint8_t *out) { (void)type; (void)out; return 0; }
void ui_svc_system_name(uint8_t n, char *out) { (void)n; out[0] = 0; }
#endif

#if CONFIG_DMR_CHAN_PRIVACY
uint8_t ui_svc_priv_system_make(void)
{
	codeplug_system_t sys;
	uint8_t v[CODEPLUG_SYS_HDR];
	uint8_t free_n = CODEPLUG_SYSTEM_NONE;
	for (uint8_t n = 0; n < CODEPLUG_SYSTEMS_RUN; n++) {
		uint8_t id = 0;
		if (codeplug_system(n, &sys, v, 0) < 0) {
			if (free_n == CODEPLUG_SYSTEM_NONE && codeplug_kv_get((uint16_t)(CODEPLUG_KEY_SYSTEM + n), &id, 0) < 0)
				free_n = n;
			continue;
		}
		if (sys.type == CODEPLUG_SYSTYPE_DMR_KW_SCR)
			return n;
	}
	if (free_n == CODEPLUG_SYSTEM_NONE)
		return CODEPLUG_SYSTEM_NONE;
	// A type 6 system has no identity and an empty type block (channel-modes.md 4): the header alone
	memset(v, 0, sizeof v);
	v[0] = CODEPLUG_SYSTYPE_DMR_KW_SCR;
	v[1] = CODEPLUG_SYS_TX;
	v[2] = CODEPLUG_SHARE_WHOLE;
	memcpy(&v[12], "Privacy", 7);
	return codeplug_kv_set((uint16_t)(CODEPLUG_KEY_SYSTEM + free_n), v, sizeof v) ? free_n : CODEPLUG_SYSTEM_NONE;
}
#endif

#endif	// KEY_STORE
