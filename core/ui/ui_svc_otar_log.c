// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Net log (docs/spec/otar.md 50): what this radio did in its net and what was done to it, with the time, kept in a
// fork codeplug record so a restart keeps it. Part of ui_svc_otar.c, which #includes this file at its end, so it
// shares the engine's state and helpers; compiled on its own it is empty.
//   nl_add      an entry: into RAM (NL_PEND), saved by a storage job at once, but for the hourly rekey's two (rekey sent,
//               key changed): those when NL_PEND are waiting or NL_SAVE_MS after the first, about one write an hour
//               (otar.md 36: a key every hour for years)
//   the screen  Net > Net log: ui_svc_net_log_open loads the record (and what waits) into the heap, newest first
#ifdef UI_SVC_OTAR_PART

#define NL_KEY		0x7E61u		// the fork codeplug record, past the member and key names (0x7E00-0x7E5F)
#define NL_MAX		32u		// entries kept: the oldest goes
#define NL_ENT		10u		// UTC seconds (4, 0: no clock), kind (1), DMR ID (3), argument (2)
#define NL_HEAD		2u		// [0] entries, [1] the next one written
#define NL_REC		(NL_HEAD + NL_MAX * NL_ENT)
#define NL_PEND		6u
#define NL_SAVE_MS	(10u * 60000u)
#define NL_VIEW_MS	10000u

static struct {
	uint8_t pend[NL_PEND][NL_ENT];
	uint8_t n;		// entries waiting in pend
	bool urgent;		// ... one of them saved at once
	uint32_t first;		// when the first waiting one came
	uint16_t kid;		// the active key last seen (a changeover is logged when it moves); 0: not seen yet
	volatile bool saving;	// a save posted, not yet written
	uint8_t *view;		// the screen's copy (NL_REC, newest first from [NL_HEAD]), NULL when closed
	uint8_t view_n;
	uint32_t view_at;	// last read: the copy is freed NL_VIEW_MS later (no screen leave hook in every build)
} nl;

static void nl_put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

static void nl_add(uint8_t kind, uint32_t id, uint16_t arg)
{
	uint32_t now = hal_millis();
	if (nl.n == NL_PEND) {
		memmove(nl.pend[0], nl.pend[1], (NL_PEND - 1u) * NL_ENT);	// the storage held up past six: the oldest
		nl.n--;								// waiting goes
	}
	uint8_t *e = nl.pend[nl.n];
	int64_t s = 0;
	uint8_t src;
	uint32_t t = utc_clock_now(now, &s, &src) && s > 0 && s < 0xFFFFFFFFll ? (uint32_t)s : 0u;
	e[0] = (uint8_t)(t >> 24);
	e[1] = (uint8_t)(t >> 16);
	e[2] = (uint8_t)(t >> 8);
	e[3] = (uint8_t)t;
	e[4] = kind;
	nl_put24(&e[5], id);
	e[8] = (uint8_t)(arg >> 8);
	e[9] = (uint8_t)arg;
	if (nl.n == 0)
		nl.first = now;
	nl.n++;
	ui_svc_net_log_close();	// the screen's copy read again, with this one
	// Saved at once but for the hourly rekey's two (the bench lost a silence on and off to a restart within the 10
	// minutes): the rest are a user's actions and commands, rare, and what a log is read for
	nl.urgent = nl.urgent || (kind != UI_NL_REKEY && kind != UI_NL_CHANGEOVER);
}

// The record as stored, or empty (a record of another shape counts as none)
static int nl_read(uint8_t *b)
{
	int n = codeplug_kv_get(NL_KEY, b, NL_REC);
	if (n != (int)NL_REC || b[0] > NL_MAX || b[1] >= NL_MAX) {
		memset(b, 0, NL_REC);
		return 0;
	}
	return b[0];
}

static void nl_append(uint8_t *b, const uint8_t *e)
{
	memcpy(&b[NL_HEAD + b[1] * NL_ENT], e, NL_ENT);
	b[1] = (uint8_t)((b[1] + 1u) % NL_MAX);
	if (b[0] < NL_MAX)
		b[0]++;
}

// Housekeeping task: the record read, the waiting entries (ctx: a count, then the entries) added, written
static void nl_job(void *ctx)
{
	uint8_t *p = ctx;
	uint8_t *b = pvPortMalloc(NL_REC);
	if (b != NULL) {
		(void)nl_read(b);
		for (unsigned i = 0; i < p[0]; i++)
			nl_append(b, &p[1 + i * NL_ENT]);
		(void)codeplug_kv_set(NL_KEY, b, NL_REC);
		vPortFree(b);
	}
	vPortFree(p);
	nl.saving = false;
}

// Once after the start: the roster moved from its old keys (otar.md 18), the names' keys cleaned of other records
// (otar.md 56.1)
static void nl_clean_job(void *ctx)
{
	(void)ctx;
	(void)otar_roster_migrate();
	(void)otar_names_clean();
}

// Once per UI tick: a changeover seen, the waiting entries saved when it is time
static void nl_tick(const radio_view_t *v, uint32_t now)
{
	static bool cleaned;
	if (!cleaned && !storage_job_busy())
		cleaned = storage_job_post(nl_clean_job, NULL);
	uint16_t kid = v->otar.on && v->otar.has_kid ? (uint16_t)(0x8000u | v->otar.kid) : 0u;
	if (kid != 0 && nl.kid != 0 && kid != nl.kid)
		nl_add(UI_NL_CHANGEOVER, 0, (uint16_t)(kid & 0x7FFFu));
	if (kid != 0)
		nl.kid = kid;
	if (nl.view != NULL && (uint32_t)(now - nl.view_at) >= NL_VIEW_MS)
		ui_svc_net_log_close();
	if (nl.n == 0 || nl.saving || storage_job_busy() ||
	    !(nl.urgent || nl.n >= NL_PEND || (uint32_t)(now - nl.first) >= NL_SAVE_MS))
		return;
	uint8_t *p = pvPortMalloc(1u + NL_PEND * NL_ENT);
	if (p == NULL)
		return;
	p[0] = nl.n;
	memcpy(&p[1], nl.pend, nl.n * NL_ENT);
	nl.saving = true;
	if (!storage_job_post(nl_job, p)) {
		nl.saving = false;
		vPortFree(p);
		return;
	}
	nl.n = 0;
	nl.urgent = false;
}

// Leaving the net: the log stays (who removed this radio is in it); Sanitize erases the codeplug and the log with it

uint8_t ui_svc_net_log_open(void)
{
	ui_svc_net_log_close();
	uint8_t *b = pvPortMalloc(NL_REC);
	if (b == NULL)
		return 0;
	(void)nl_read(b);
	for (unsigned i = 0; i < nl.n; i++)
		nl_append(b, nl.pend[i]);
	// Newest first, from [NL_HEAD]
	uint8_t *o = pvPortMalloc(NL_REC);
	if (o == NULL) {
		vPortFree(b);
		return 0;
	}
	unsigned n = b[0];
	for (unsigned i = 0; i < n; i++) {
		unsigned at = (b[1] + NL_MAX - 1u - i) % NL_MAX;
		memcpy(&o[NL_HEAD + i * NL_ENT], &b[NL_HEAD + at * NL_ENT], NL_ENT);
	}
	vPortFree(b);
	nl.view = o;
	nl.view_n = (uint8_t)n;
	nl.view_at = hal_millis();
	return nl.view_n;
}

void ui_svc_net_log_close(void)
{
	if (nl.view != NULL)
		vPortFree(nl.view);
	nl.view = NULL;
	nl.view_n = 0;
}

bool ui_svc_net_log_item(uint8_t i, ui_nl_entry_t *e)
{
	if (nl.view == NULL)
		(void)ui_svc_net_log_open();
	nl.view_at = hal_millis();
	if (nl.view == NULL || i >= nl.view_n)
		return false;
	const uint8_t *p = &nl.view[NL_HEAD + i * NL_ENT];
	e->utc = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
	e->kind = p[4];
	e->id = ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
	e->arg = (uint16_t)((p[8] << 8) | p[9]);
	return true;
}

#endif
