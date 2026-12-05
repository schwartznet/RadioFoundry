// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Intruder alert (docs/spec/otar.md 49): a net control on the net's channel is told of a call to the net's talkgroup
// from a radio not on its roster, from a revoked member, or a call sent in the clear. Part of ui_svc_otar.c, which
// #includes this file at its end, so it shares the engine's state and helpers; compiled on its own it is empty.
#ifdef UI_SVC_OTAR_PART

#define IW_SLOTS	4u		// the radios said lately: the same radio for the same reason isn't said again ...
#define IW_AGAIN_MS	(10u * 60000u)	// ... for this long
#define IW_LOOK_MS	1500u		// a call is judged this far in: a late entry's privacy option and PI come in later

static struct {
	uint32_t cur;			// the caller of the call being heard, judged once (0: none)
	uint32_t src[IW_SLOTS];
	uint32_t at[IW_SLOTS];
	uint8_t why[IW_SLOTS];		// UI_NET_IW_*
	uint8_t next;			// the slot taken next
} iw;

// The call heard now, on a net control: a reason to say (UI_NET_IW_*) or 0
static __attribute__((noinline)) uint8_t iw_judge(const radio_dmr_call_t *c)
{
	otar_member_t m;
	if (!otar_roster_find(c->src, &m))
		return UI_NET_IW_UNKNOWN;
	if (m.flags & OTAR_M_REVOKED)
		return UI_NET_IW_REVOKED;
	return c->encrypted ? 0u : UI_NET_IW_CLEAR;
}

static __attribute__((noinline)) void iw_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	const radio_dmr_view_t *d = &v->dmr;
	bool rx = d->active && (d->state == RDMR_RX || d->state == RDMR_RX_OTHER);
	if (!rx) {
		iw.cur = 0;
		return;
	}
	const radio_dmr_call_t *c = &d->call;
	if (!(n->flags & OTAR_NET_IN) || (n->flags & OTAR_NET_REMOVED) || n->rank == 0 || c->src == 0 ||
	    c->src == iw.cur || d->call_ms < IW_LOOK_MS)
		return;
	iw.cur = c->src;	// one look per call: the roster's walk is a flash read
	if (c->src == d->own_id || !c->group || d->target_private || d->target_id == 0 || c->dst != d->target_id)
		return;
	if (!ui_svc_net_on_chan(v))
		return;	// the net's talkgroup is the net's on its own channel only (a net with none set: anywhere)
	uint8_t why = iw_judge(c);
	if (why == 0)
		return;
	for (unsigned i = 0; i < IW_SLOTS; i++)
		if (iw.src[i] == c->src && iw.why[i] == why && (uint32_t)(now - iw.at[i]) < IW_AGAIN_MS)
			return;
	unsigned s = iw.next;
	iw.next = (uint8_t)((iw.next + 1u) % IW_SLOTS);
	iw.src[s] = c->src;
	iw.why[s] = why;
	iw.at[s] = now;
	nl_add(UI_NL_ALERT, c->src, why);
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_INTRUDER;
	ev.id = c->src;
	ev.index = why;
	char nm[UI_NET_NAME_MAX];
	ui_svc_net_name(c->src, nm);	// a revoked member's name, else its DMR ID
	const char *who = why == UI_NET_IW_UNKNOWN && c->src_name[0] != 0 ? c->src_name : nm;
	size_t len = strlen(who);
	memcpy(ev.name, who, len < sizeof ev.name ? len : sizeof ev.name - 1u);
	(void)ui_notify(&ev);
}

#endif
