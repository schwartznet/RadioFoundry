// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Lone worker's setting for the UI (UI_SET_LONE, docs/spec/lone-worker.md): minutes without a key before the radio asks
// "Are you OK?", 0 off. A fork codeplug record of one byte, read once, written by a storage job
#include "config.h"
#if CONFIG_LONE_WORKER
#include "ui/ui_svc.h"
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"

#define LONE_KEY	0x7E67u		// past the other fork records (0x7E60-0x7E66, the net policy's last)
#define LONE_MAX_MIN	60u

static uint8_t lone_min;
static bool lone_read;

static void lone_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(LONE_KEY, &lone_min, 1u);
}

int32_t ui_svc_lone_get(void)
{
	if (!lone_read) {
		uint8_t v = 0;
		lone_read = true;
		lone_min = codeplug_kv_get(LONE_KEY, &v, 1u) == 1 && v <= LONE_MAX_MIN ? v : 0u;
	}
	return lone_min;
}

bool ui_svc_lone_set(int32_t min)
{
	if (min < 0 || min > (int32_t)LONE_MAX_MIN)
		return false;
	(void)ui_svc_lone_get();
	if ((uint8_t)min == lone_min)
		return true;
	lone_min = (uint8_t)min;
	return storage_job_post(lone_job, NULL);
}
#endif
