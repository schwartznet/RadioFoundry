// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key expiry (docs/spec/otar.md 45). Included by ui_svc_otar.c in place, after its engine's state; not a header of its
// own. A net control gives a member a limit (its roster entry's OTAR_M_XP_MASK, sent to the net). The member, out of
// touch with its net longer than that, erases the net's keys (RADIO_OTAR_FORGET, as Leave does) and says so. The net
// control, not hearing it that long, holds it: no rekey run's key, no catch-up, until its user approves it
//
// Silence is counted on the millisecond clock, which never jumps: since the last contact when there was one since the
// start, else since the start plus the time off before it. That part needs a trusted clock (GPS, a net control's TIME,
// or the backed clock seen counting) and the minute of the last contact saved by one; a backed clock's gap over
// XP_RTC_GAP_MAX is taken for a clock gone wrong (otar.md 44, 2026-12-01) and left out. Without a trusted clock only
// the time since the start counts: late, never early

#if CONFIG_OTAR_EXPIRY

#define XP_N		SETTINGS_XP_N
#define XP_SAVE_MIN	10u			// a contact's minute saved again once it moved this far
#define XP_RTC_GAP_MAX	(31u * 1440u)		// a backed clock's time off past this is a clock gone wrong
#define XP_TICK_MS	1000u
#define XP_KA_GAP_MS	300000u			// a member's own HELLO for its limit (xp_member_tick) at most this often
#define XP_M_SENT	(OTAR_M_REVOKED | OTAR_M_XP_MASK)	// the flags a ROSTER carries

static const uint16_t otar_xp_hours[OTAR_XP_CODES] = { 0u, 2u, 4u, 6u, 12u, 24u, 48u, 168u };

static bool roster_busy(void);
static uint8_t own_rank(void);
static uint32_t authority(void);
static void put_and_tell(const otar_member_t *m, bool to_it);
static uint32_t hello_jit(uint32_t own);
static void eng_scrub(void);

static struct {
	bool booted;
	uint32_t boot_ms;	// the engine's first tick: the start, for the silence before any contact
	uint32_t tick_at;
	// A member: its last contact since the start (heard, heard_ms), one not yet looked at by the tick (fresh), its
	// own limit as its roster entry says (code, cached by the codeplug's write count), its last HELLO for the limit
	bool heard, fresh, code_ok, ka;
	uint8_t code, code_ser;
	uint32_t heard_ms, ka_at;
	// A net control: each otar_xp_nc entry's limit (from the roster), and the member last heard since the start: when,
	// and that message's number (a recording played back is never newer)
	bool nc_ok;
	uint8_t nc_ser;
	struct {
		uint8_t code;
		bool heard;
		uint32_t heard_ms, num;
	} nc[XP_N];
	// The roster's members with a limit (xp_scan), off the UI task's stack
	struct {
		uint32_t own;
		uint16_t total;
		uint8_t n;
		uint32_t id[XP_N];
		uint8_t code[XP_N];
	} sc;
} xp;

static uint8_t xp_code(uint8_t flags) { return (uint8_t)((flags & OTAR_M_XP_MASK) >> OTAR_M_XP_SHIFT); }
static uint32_t xp_limit_min(uint8_t code) { return code < OTAR_XP_CODES ? otar_xp_hours[code] * 60u : 0u; }
static uint32_t xp_u24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static void xp_put24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 16);
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)v;
}

// A clock silence may be counted by across a power-off: GPS, a net control's TIME, the backed clock seen counting
// (radio_aes_otar.c). Not one set by hand
static bool xp_clock(const radio_view_t *v)
{
	return v->otar.clock_ok && v->otar.now_min != 0 &&
	       (v->otar.clock_src == UTC_SRC_GPS || v->otar.clock_src == UTC_SRC_NET || v->otar.clock_src == UTC_SRC_RTC);
}

// Minutes of silence: since heard_ms when heard since the start; else since the start, plus the time off before it
// since minute at (0: none saved) by a trusted clock
static uint32_t xp_silent_min(const radio_view_t *v, bool heard, uint32_t heard_ms, uint32_t at, uint32_t now)
{
	if (heard)
		return (uint32_t)(now - heard_ms) / 60000u;
	uint32_t up = (uint32_t)(now - xp.boot_ms) / 60000u;
	if (at == 0 || !xp_clock(v) || v->otar.now_min <= up)
		return up;
	uint32_t start = v->otar.now_min - up;
	if ((int32_t)(start - at) <= 0)
		return up;	// a clock behind the minute saved: nothing more than the start's
	uint32_t off = start - at;
	if (v->otar.clock_src == UTC_SRC_RTC && off > XP_RTC_GAP_MAX)
		return up;	// a backed clock gone wrong (found on air, 2026-12-01: three years ahead)
	return up + off;
}

// The minute of a contact at heard_ms, saved in at (3 octets) by a trusted clock once it moved XP_SAVE_MIN: forward by
// any of them, back (a minute a wrong backed clock saved) only by GPS or a net control's TIME. True: changed
static bool xp_stamp(const radio_view_t *v, uint8_t *at, uint32_t heard_ms, uint32_t now)
{
	uint32_t ago = (uint32_t)(now - heard_ms) / 60000u;
	if (v->otar.now_min <= ago)
		return false;
	uint32_t c = v->otar.now_min - ago, was = xp_u24(at);
	bool good = v->otar.clock_src == UTC_SRC_GPS || v->otar.clock_src == UTC_SRC_NET;
	if (was != 0 && !(c >= was + XP_SAVE_MIN) && !(good && c + XP_SAVE_MIN <= was))
		return false;
	xp_put24(at, c);
	return true;
}

// ---- A member

// A contact with the net: a net control's message, its MAC checked and its number new (take_msgnum_at). Any task-free
// path that takes one: an answered HELLO, a REKEY, the time, the roster, the net's channel
static void xp_touch(uint32_t now)
{
	xp.heard = true;
	xp.fresh = true;
	xp.heard_ms = now;
}

// This radio's own limit, from its entry (a net control sends a member its own entry when it has a limit)
static uint8_t xp_own_code(uint32_t own)
{
	uint8_t ser = codeplug_kv_serial();
	if (!xp.code_ok || xp.code_ser != ser) {
		otar_member_t *m = &eng.ros_d;	// scratch, as say_hello's
		xp.code = otar_roster_find(own, m) && m->rank == 0 && !(m->flags & OTAR_M_REVOKED) ? xp_code(m->flags) : 0u;
		xp.code_ser = ser;
		xp.code_ok = true;
	}
	return xp.code;
}

static bool xp_member_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	settings_t *st;
	if (xp.fresh || (xp.heard && xp_clock(v))) {
		st = settings_begin();
		bool ch = false;
		if (xp.fresh && (st->otar_xp_mflags & SETTINGS_XP_EXPIRED)) {
			st->otar_xp_mflags &= (uint8_t)~SETTINGS_XP_EXPIRED;	// in touch again: a later silence erases again
			ch = true;
		}
		xp.fresh = false;
		if (xp.heard && xp_clock(v))
			ch = xp_stamp(v, st->otar_xp_touch, xp.heard_ms, now) || ch;
		settings_end(ch ? now : 0u);
	}
	if (n->rank != 0 || (n->flags & OTAR_NET_REMOVED))
		return false;
	uint8_t code = xp_own_code(v->dmr.own_id);
	uint32_t lim = xp_limit_min(code);
	if (lim == 0)
		return false;
	st = settings_begin();
	uint32_t at = xp_u24(st->otar_xp_touch);
	bool expired = (st->otar_xp_mflags & SETTINGS_XP_EXPIRED) != 0;
	settings_end(0u);
	uint32_t s = xp_silent_min(v, xp.heard, xp.heard_ms, at, now);
	// Half its limit gone on the net's channel without a word from the net (a net without a schedule, or between
	// rekeys): it asks for the key by itself, and the answer is a contact. Off the net's channel the key check-in
	// (44) is its contact; one that can't go is out of touch, as the limit means
	if (!expired && s >= lim / 2u && !eng.hello.on && v->otar.on && eng.hop.st == HOP_NONE &&
	    ui_svc_net_on_chan(v) && (!xp.ka || (uint32_t)(now - xp.ka_at) >= XP_KA_GAP_MS)) {
		xp.ka = true;
		xp.ka_at = now;
		eng.hello.on = true;
		eng.hello.asked = false;
		eng.hello.n = 0;
		eng.hello.due = now + hello_jit(v->dmr.own_id);
	}
	if (expired || s < lim)
		return false;
	// Past it: the net's keys erased, as Leave erases them (39), the radio still in the net; said once
	st = settings_begin();
	st->otar_xp_mflags |= SETTINGS_XP_EXPIRED;
	settings_end(now);
	radio_req_otar(RADIO_OTAR_FORGET, 0);
	eng_scrub();
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_EXPIRED;
	ev.index = otar_xp_hours[code];
	(void)ui_notify(&ev);
	return true;
}

// ---- A net control

static bool xp_scan(const otar_member_t *m, void *ctx)
{
	(void)ctx;
	uint8_t c = xp_code(m->flags);
	if (c == 0 || m->rank != 0 || (m->flags & OTAR_M_REVOKED) || m->id == xp.sc.own)
		return true;
	if (xp.sc.n < XP_N) {
		xp.sc.id[xp.sc.n] = m->id;
		xp.sc.code[xp.sc.n++] = c;
	}
	xp.sc.total++;
	return true;
}

// The roster's members with a limit, into xp.sc; their count (more than XP_N are counted, not kept)
static uint16_t xp_roster(uint32_t own)
{
	memset(&xp.sc, 0, sizeof xp.sc);
	xp.sc.own = own;
	(void)otar_roster_each(xp_scan, NULL);
	return xp.sc.total;
}

static int xp_slot(const settings_t *st, uint32_t id)
{
	for (unsigned i = 0; id != 0 && i < XP_N; i++)
		if (xp_u24(st->otar_xp_nc[i]) == id)
			return (int)i;
	return -1;
}

// otar_xp_nc made the roster's: an entry for each member with a limit, counted from now when it is new (a limit just
// set, or a backup net control that took over); none for a member without one any more, revoked, or gone
static void xp_sync(const radio_view_t *v, uint32_t now)
{
	(void)xp_roster(v->dmr.own_id);
	settings_t *st = settings_begin();
	bool ch = false;
	for (unsigned i = 0; i < XP_N; i++) {
		uint32_t id = xp_u24(st->otar_xp_nc[i]);
		uint8_t code = 0;
		for (unsigned k = 0; id != 0 && k < xp.sc.n; k++)
			if (xp.sc.id[k] == id)
				code = xp.sc.code[k];
		if (id != 0 && code == 0) {
			memset(st->otar_xp_nc[i], 0, sizeof st->otar_xp_nc[i]);
			ch = true;
		}
		if (code == 0)
			memset(&xp.nc[i], 0, sizeof xp.nc[i]);
		xp.nc[i].code = code;
	}
	for (unsigned k = 0; k < xp.sc.n; k++) {
		if (xp_slot(st, xp.sc.id[k]) >= 0)
			continue;
		int f = -1;
		for (unsigned i = 0; f < 0 && i < XP_N; i++)
			if (xp_u24(st->otar_xp_nc[i]) == 0)
				f = (int)i;
		if (f < 0)
			break;
		uint8_t *e = st->otar_xp_nc[f];
		xp_put24(e, xp.sc.id[k]);
		xp_put24(e + 3, xp_clock(v) ? v->otar.now_min : 0u);
		e[6] = 0;
		xp.nc[f].code = xp.sc.code[k];
		xp.nc[f].heard = true;
		xp.nc[f].heard_ms = now;
		xp.nc[f].num = 0;
		ch = true;
	}
	settings_end(ch ? now : 0u);
	xp.nc_ser = codeplug_kv_serial();
	xp.nc_ok = true;
}

static bool xp_nc_tick(const radio_view_t *v, uint32_t now)
{
	if (!xp.nc_ok || xp.nc_ser != codeplug_kv_serial())
		xp_sync(v, now);
	bool clk = xp_clock(v), ch = false, held = false;
	settings_t *st = settings_begin();
	for (unsigned i = 0; i < XP_N; i++) {
		uint8_t *e = st->otar_xp_nc[i];
		uint32_t lim = xp_limit_min(xp.nc[i].code);
		if (xp_u24(e) == 0 || lim == 0)
			continue;
		if (xp.nc[i].heard && clk)
			ch = xp_stamp(v, e + 3, xp.nc[i].heard_ms, now) || ch;
		if (!(e[6] & SETTINGS_XP_HELD) && xp_silent_min(v, xp.nc[i].heard, xp.nc[i].heard_ms, xp_u24(e + 3), now) >= lim) {
			e[6] |= SETTINGS_XP_HELD;	// silent past its limit: no key goes to it until approved
			ch = held = true;
		}
	}
	settings_end(ch ? now : 0u);
	return held;
}

// A member's message, its MAC checked under its entry (on_member): heard, when its number is newer than the last.
// Silent past its limit before it, it is held first: the HELLO that ends a long silence is answered with nothing
static void xp_heard(const radio_view_t *v, uint32_t src, uint32_t num, uint32_t now)
{
	settings_t *st = settings_begin();
	int i = xp_slot(st, src);
	bool ch = false;
	if (i >= 0 && !(xp.nc[i].heard && num <= xp.nc[i].num)) {
		uint8_t *e = st->otar_xp_nc[i];
		uint32_t lim = xp_limit_min(xp.nc[i].code);
		if (lim != 0 && !(e[6] & SETTINGS_XP_HELD) &&
		    xp_silent_min(v, xp.nc[i].heard, xp.nc[i].heard_ms, xp_u24(e + 3), now) >= lim) {
			e[6] |= SETTINGS_XP_HELD;
			ch = true;
		}
		xp.nc[i].heard = true;
		xp.nc[i].heard_ms = now;
		xp.nc[i].num = num;
	}
	settings_end(ch ? now : 0u);
}

// Member id held for approval here
static bool xp_held(uint32_t id)
{
	settings_t *st = settings_begin();
	int i = xp_slot(st, id);
	bool held = i >= 0 && (st->otar_xp_nc[i][6] & SETTINGS_XP_HELD);
	settings_end(0u);
	return held;
}

// Not held any more, and heard now: approved, or joined again in person (ui_svc_net_member_added)
static void xp_release(uint32_t id, uint32_t now)
{
	settings_t *st = settings_begin();
	int i = xp_slot(st, id);
	bool ch = false;
	if (i >= 0) {
		ch = (st->otar_xp_nc[i][6] & SETTINGS_XP_HELD) != 0;
		st->otar_xp_nc[i][6] &= (uint8_t)~SETTINGS_XP_HELD;
		xp.nc[i].heard = true;
		xp.nc[i].heard_ms = now;
		xp.nc[i].num = 0;
	}
	settings_end(ch ? now : 0u);
}

// ---- Hooks

// The engine's tick, in a net: a member's silence, a net control's members'
static bool xp_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if (!xp.booted) {
		xp.booted = true;
		xp.boot_ms = now;
	}
	if ((uint32_t)(now - xp.tick_at) < XP_TICK_MS)
		return false;
	xp.tick_at = now;
	return n->rank == 0 ? xp_member_tick(v, n, now) : xp_nc_tick(v, now);
}

// Joining, starting or leaving a net (otar_seen_clear): the times and holds were the old net's
static void xp_clear(settings_t *st)
{
	memset(st->otar_xp_touch, 0, sizeof st->otar_xp_touch);
	st->otar_xp_mflags = 0;
	memset(st->otar_xp_nc, 0, sizeof st->otar_xp_nc);
	xp.heard = xp.fresh = xp.code_ok = xp.nc_ok = false;
	memset(xp.nc, 0, sizeof xp.nc);
}

// ---- The UI's calls (ui_svc_fork.h)

uint8_t ui_svc_net_set_expiry(const radio_view_t *v, uint32_t id, uint8_t code)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;	// the entries' limits are the authority's, as ranks are (on_roster)
	if (roster_busy())
		return UI_NET_BUSY;	// a one-entry run goes during a rekey run, between its REKEYs (ros_step)
	otar_member_t m;
	if (code >= OTAR_XP_CODES || id == v->dmr.own_id || !otar_roster_find(id, &m) || m.rank != 0 ||
	    (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (xp_code(m.flags) == code)
		return UI_NET_OK;
	if (code != 0 && xp_code(m.flags) == 0 && xp_roster(v->dmr.own_id) >= XP_N)
		return UI_NET_FULL;
	m.flags = (uint8_t)((m.flags & ~OTAR_M_XP_MASK) | (code << OTAR_M_XP_SHIFT));
	put_and_tell(&m, true);	// to every member and to it: its own entry carries its limit
	return UI_NET_OK;
}

uint8_t ui_svc_net_approve(const radio_view_t *v, uint32_t id)
{
	(void)v;
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (!xp_held(id))
		return UI_NET_NO_MEMBER;
	xp_release(id, hal_millis());
	return UI_NET_OK;
}

bool ui_svc_net_held(uint32_t id) { return own_rank() != 0 && xp_held(id); }

uint16_t ui_svc_net_held_count(void)
{
	if (own_rank() == 0)
		return 0;
	uint16_t k = 0;
	settings_t *st = settings_begin();
	for (unsigned i = 0; i < XP_N; i++)
		k = (uint16_t)(k + (xp_u24(st->otar_xp_nc[i]) != 0 && (st->otar_xp_nc[i][6] & SETTINGS_XP_HELD)));
	settings_end(0u);
	return k;
}

uint16_t ui_svc_net_expiry_hours(uint8_t code) { return code < OTAR_XP_CODES ? otar_xp_hours[code] : 0u; }

#else

#define XP_M_SENT	OTAR_M_REVOKED
static inline void xp_touch(uint32_t now) { (void)now; }
static inline void xp_heard(const radio_view_t *v, uint32_t src, uint32_t num, uint32_t now)
{
	(void)v; (void)src; (void)num; (void)now;
}
static inline bool xp_held(uint32_t id) { (void)id; return false; }
static inline void xp_release(uint32_t id, uint32_t now) { (void)id; (void)now; }
static inline bool xp_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	(void)v; (void)n; (void)now;
	return false;
}
static inline void xp_clear(settings_t *st) { (void)st; }

#endif
