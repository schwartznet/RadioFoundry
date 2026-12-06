// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's small settings for the UI, one codeplug record: byte 0 lone worker's minutes without a key (UI_SET_LONE,
// docs/spec/lone-worker.md, 0 off), byte 1 survival mode (UI_SET_SURVIVAL, docs/spec/survival-mode.md: 0 off, 1 on,
// 2 auto). Read once, written by a storage job. A record of one byte (lone worker's builds) holds lone worker's alone
#include "config.h"
#if CONFIG_LONE_WORKER || CONFIG_SURVIVAL
#include <string.h>
#include "ui/ui_svc.h"
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"

#define OPTS_KEY	0x7E67u		// past the other fork records (0x7E60-0x7E66, the net policy's last)
#define OPTS_LEN	2u
#define LONE_MAX_MIN	60u
#define SURV_MAX	2u

static uint8_t opts[OPTS_LEN];
static bool opts_read;

static void opts_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(OPTS_KEY, opts, OPTS_LEN);
}

static void opts_load(void)
{
	if (opts_read)
		return;
	opts_read = true;
	uint8_t v[OPTS_LEN];
	memset(v, 0, sizeof v);
	if (codeplug_kv_get(OPTS_KEY, v, OPTS_LEN) < 1)
		memset(v, 0, sizeof v);
	opts[0] = v[0] <= LONE_MAX_MIN ? v[0] : 0u;
	opts[1] = v[1] <= SURV_MAX ? v[1] : 0u;
}

static bool opts_set(unsigned i, int32_t v, int32_t max)
{
	if (v < 0 || v > max)
		return false;
	opts_load();
	if ((uint8_t)v == opts[i])
		return true;
	uint8_t was = opts[i];
	opts[i] = (uint8_t)v;
	if (storage_job_post(opts_job, NULL))
		return true;
	opts[i] = was;	// not saved: as before, so trying again posts again (found in review: it said saved)
	return false;
}

#if CONFIG_LONE_WORKER
int32_t ui_svc_lone_get(void)
{
	opts_load();
	return opts[0];
}

bool ui_svc_lone_set(int32_t min) { return opts_set(0, min, (int32_t)LONE_MAX_MIN); }
#endif

#if CONFIG_SURVIVAL
int32_t ui_svc_surv_get(void)
{
	opts_load();
	return opts[1];
}

bool ui_svc_surv_set(int32_t v) { return opts_set(1, v, (int32_t)SURV_MAX); }
#endif
#endif
