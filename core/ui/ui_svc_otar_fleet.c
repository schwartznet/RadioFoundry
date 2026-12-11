// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Fleet status (docs/spec/otar.md 59): the OTAR engine's half. Part of ui_svc_otar.c, which #includes this file at its
// end (after Get status, whose question it asks), so it shares the engine's state and helpers; compiled on its own
// (the build compiles every .c here) it is empty.
//   the net control  Net > Fleet status asks every member but itself and the revoked for its status (STATUS_Q, 57),
//                    one at a time through Get status's question, each member asked once before one that didn't
//                    answer is asked again (FL_TRIES in all), and keeps a line per member: battery, build, keyset and
//                    key, when it last heard anything, when it answered. A Get status asked by hand meanwhile waits
//                    its turn (the question is one at a time). The table is on the heap, FL_MEMBER_SIZE octets a
//                    member, from the first run until the net is left
#ifdef UI_SVC_OTAR_PART

#define FL_TRIES	2u
#define FL_HAND_MS	60000u	// a Get status asked by hand: its answer shown this long before the run asks again

typedef struct {
	uint32_t id;
	uint32_t build;		// GOT: the member's commit, 8 hex digits as a number (0 not known)
	uint32_t got_at;	// GOT or NO_ANSWER: when (ms)
	uint32_t rx_s;		// GOT: seconds since it last received, as it answered (OTAR_STS_NONE)
	uint16_t keyset;	// GOT: its active keyset (low 16 bits; keysets go round below 32,768)
	uint16_t mv;		// GOT: its battery, mV (0 not known)
	uint8_t pct;		// GOT: OTAR_STS_PCT_NONE not known
	uint8_t kid;
	uint8_t state;		// UI_FL_*
	uint8_t tries;
} fl_member_t;

typedef struct {
	bool on;		// running; once done the answers stay until the next run or the net is left
	uint8_t n;
	uint8_t cur;		// the member asked now, 0xFF none
	bool hand;		// a Get status asked by hand during the run
	uint32_t hand_at;	// ... answered or not, at (0 not yet)
	fl_member_t m[];
} fleet_t;

static fleet_t *fleet;

static void fl_free(void)
{
	if (fleet != NULL)
		vPortFree(fleet);
	fleet = NULL;
}

// One step: the answer to the member asked, or the next member asked
static __attribute__((noinline)) bool fl_step(const radio_view_t *v, uint32_t now)
{
	fleet_t *fl = fleet;
	if (fl == NULL || !fl->on)
		return false;
	if (fl->cur != 0xFF) {
		fl_member_t *mm = &fl->m[fl->cur];
		if (gs.id == mm->id && gs.state == UI_GS_ASKING)
			return false;
		otar_status_t s;
		if (gs.id == mm->id && gs.state == UI_GS_GOT && otar_status_unpack(gs.stat, &s)) {
			mm->state = UI_FL_GOT;
			mm->build = s.build;
			mm->rx_s = s.rx_s;
			mm->keyset = (uint16_t)s.keyset;
			mm->kid = s.kid;
			mm->mv = s.bat_mv;
			mm->pct = s.bat_pct;
		} else {
			mm->state = mm->tries < FL_TRIES ? UI_FL_WAIT : UI_FL_NO_ANSWER;	// asked again after the others
		}
		mm->got_at = now != 0 ? now : 1u;
		fl->cur = 0xFF;
		return true;
	}
	if (gs.state == UI_GS_ASKING) {
		fl->hand = true;
		fl->hand_at = 0;
		return false;	// a Get status asked by hand: its answer first
	}
	// ... and left on its member's screen a while: the next question would replace it at once (found in review)
	if (fl->hand) {
		if (fl->hand_at == 0)
			fl->hand_at = now != 0 ? now : 1u;
		if ((uint32_t)(now - fl->hand_at) < FL_HAND_MS)
			return false;
		fl->hand = false;
	}
	int best = -1;
	for (uint8_t i = 0; i < fl->n; i++)
		if (fl->m[i].state == UI_FL_WAIT && (best < 0 || fl->m[i].tries < fl->m[best].tries))
			best = i;
	if (best < 0) {
		fl->on = false;		// done: each member answered or was asked FL_TRIES times
		return true;
	}
	fl_member_t *mm = &fl->m[best];
	mm->tries++;
	if (ui_svc_net_status(v, mm->id) != UI_NET_OK) {
		mm->state = UI_FL_NO_ANSWER;	// revoked or gone from the roster since the run began
		return true;
	}
	mm->state = UI_FL_ASKING;
	fl->cur = (uint8_t)best;
	return true;
}

typedef struct {
	fleet_t *fl;
	uint8_t max;
	uint32_t own;
} fl_fill_t;

static bool fl_count(const otar_member_t *m, void *ctx)
{
	fl_fill_t *f = ctx;
	if (m->id != f->own && !(m->flags & OTAR_M_REVOKED) && f->max < OTAR_ROSTER_MAX - 1u)
		f->max++;
	return true;
}

static bool fl_fill(const otar_member_t *m, void *ctx)
{
	fl_fill_t *f = ctx;
	if (m->id != f->own && !(m->flags & OTAR_M_REVOKED) && f->fl->n < f->max)
		f->fl->m[f->fl->n++] = (fl_member_t){ .id = m->id, .state = UI_FL_WAIT };
	return f->fl->n < f->max;
}

uint8_t ui_svc_net_fleet(const radio_view_t *v)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (fleet != NULL && fleet->on)
		return UI_NET_BUSY;	// running: its progress shows; once done, another starts
	// Sized to the roster as it is now: a member added later waits for the next run
	fl_fill_t f = { NULL, 0, v->dmr.own_id };
	(void)otar_roster_each(fl_count, &f);
	if (f.max == 0)
		return UI_NET_NO_MEMBER;
	fl_free();
	fleet = pvPortMalloc(sizeof *fleet + (size_t)f.max * sizeof fleet->m[0]);
	if (fleet == NULL)
		return UI_NET_BUSY;
	memset(fleet, 0, sizeof *fleet + (size_t)f.max * sizeof fleet->m[0]);
	fleet->cur = 0xFF;
	f.fl = fleet;
	(void)otar_roster_each(fl_fill, &f);
	fleet->on = true;
	return UI_NET_OK;
}

void ui_svc_net_fleet_view(ui_fl_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (fleet == NULL)
		return;
	r->on = fleet->on;
	r->members = fleet->n;
	bool dirty;
	uint32_t own = otar_build_id(&dirty);
	for (uint8_t i = 0; i < fleet->n; i++) {
		const fl_member_t *f = &fleet->m[i];
		if (f->state != UI_FL_GOT)
			continue;
		r->got++;
		if (f->build != 0 && own != 0 && f->build != own)
			r->other++;	// a member left on an older (or newer) build
	}
}

bool ui_svc_net_fleet_member(uint16_t i, ui_fl_member_t *m)
{
	memset(m, 0, sizeof *m);
	if (fleet == NULL || i >= fleet->n)
		return false;
	const fl_member_t *f = &fleet->m[i];
	m->id = f->id;
	m->state = f->state;
	m->build = f->build;
	m->keyset = f->keyset;
	m->kid = f->kid;
	m->mv = f->mv;
	m->pct = f->pct;
	m->rx_s = f->rx_s;
	m->age_s = f->got_at != 0 ? (uint32_t)(hal_millis() - f->got_at) / 1000u : 0u;
	return true;
}

#endif	// UI_SVC_OTAR_PART
