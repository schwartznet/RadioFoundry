// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key expiry (docs/spec/otar.md 46). Included by ui_svc_otar.c in place, after its engine's state; not a header of its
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
#define XP_APV_TRIES	5u			// Approve keys: the active key sent this often, 1, 2, 4, 8 min apart
#define XP_APV_FAILS	10u			// ... nothing sent this often in a row (a moment's failure) before it says refused
#define XP_APV_RETRY_MS	2000u			// ... tried again this long after one

static const uint16_t otar_xp_hours[OTAR_XP_CODES] = { 0u, 2u, 4u, 6u, 12u, 24u, 48u, 168u };

static bool roster_busy(void);
static uint8_t own_rank(void);
static uint32_t authority(void);
static void put_and_tell(const otar_member_t *m, bool to_it);
static uint32_t hello_jit(uint32_t own);
static void eng_scrub(void);

// A net control's slot: a member with a limit (its DMR ID, 0 a free slot), with its state (xp.st, XS_*). heard_ms: when
// heard since the start; until then the minutes of silence it had when the bits were saved before the start (its
// quarters)
#define XS_CODE		0x07u	// its limit's code
#define XS_HEARD	0x08u	// heard since the start (heard_ms, num)
#define XS_HELD		0x10u	// held for approval
#define XS_Q_SHIFT	5u	// quarters of its limit gone silent, as saved (2 bits)
#define XS_Q		0x60u
#define XS_KEEP		0x80u	// xp_sync: still on the roster with a limit
typedef struct {
	uint32_t id;
	uint32_t heard_ms, num;	// num: the number of the message last heard (a recording played back is never newer)
} xp_slot_t;

static struct {
	bool booted;
	// A member: its last contact since the start (heard, heard_ms), one not yet looked at by the tick (fresh), its
	// own limit as its roster entry says (code, cached by the codeplug's write count), its last HELLO for the limit
	bool heard, fresh, code_ok, ka;
	// A net control: slots made from the roster (nc_ok, at write count nc_ser), the saved bits taken (loaded), a
	// change not saved yet (dirty), a member heard since the minute was last saved (touch_due)
	bool nc_ok, loaded, dirty, touch_due;
	uint8_t code, code_ser, nc_ser, nc_total;	// members with a limit (past XP_N counted, not kept)
	uint32_t boot_ms;	// the engine's first tick: the start, for the silence before any contact
	uint32_t tick_at, heard_ms, ka_at;
	uint32_t at0;		// a net control: the minute its bits were saved before the start (otar_xp_touch then)
	uint32_t save_ms;	// ... and when it last looked at saving them
	uint16_t apv_bits;	// slots approved and not heard since: not held again until heard (bit per slot)
	// Approve keys: the net's active key to the member at once (apv_id, 0 none), until its ACK
	uint32_t apv_id, apv_num, apv_due;
	uint8_t apv_state, apv_tries;	// UI_APV_*
	uint8_t apv_fails;	// act_send sent nothing this many times in a row (a moment's failure, XP_APV_FAILS)
	bool apv_wait;
	xp_slot_t nc[XP_N];
	uint8_t st[XP_N];	// each slot's XS_* (beside it, not in it: no padding, no bit fields)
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
static uint32_t xp_bits(const settings_t *st) { return (uint32_t)st->otar_xp_bits[0] << 24 | xp_u24(&st->otar_xp_bits[1]); }
static void xp_put_bits(settings_t *st, uint32_t b)
{
	st->otar_xp_bits[0] = (uint8_t)(b >> 24);
	xp_put24(&st->otar_xp_bits[1], b);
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

// A net control's message taken (its number new) without counting as a contact: "held: needs approval" (46)
static bool xp_take_quiet(uint32_t src, uint32_t msgnum, uint32_t now)
{
	bool heard = xp.heard, fresh = xp.fresh;
	uint32_t at = xp.heard_ms;
	bool ok = take_msgnum(src, msgnum, now);
	xp.heard = heard;
	xp.fresh = fresh;
	xp.heard_ms = at;
	return ok;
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
		uint32_t b = xp_bits(st);
		if (xp.fresh && (b & SETTINGS_XP_EXPIRED)) {
			xp_put_bits(st, b & ~SETTINGS_XP_EXPIRED);	// in touch again: a later silence erases again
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
	uint32_t at = xp_u24(st->otar_xp_touch), b = xp_bits(st);
	settings_end(0u);
	bool expired = (b & SETTINGS_XP_EXPIRED) != 0;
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
	xp_put_bits(st, xp_bits(st) | SETTINGS_XP_EXPIRED);
	settings_end(now);
	radio_req_otar(RADIO_OTAR_FORGET, 0);
	eng_scrub();
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_EXPIRED;
	ev.index = otar_xp_hours[code];
	nl_add(UI_NL_EXPIRED, 0, ev.index);
	(void)ui_notify(&ev);
	return true;
}

// ---- A net control
//
// Its slots are its members with a limit, made when the codeplug changes (xp_sync). Saved per member, at its rank by
// DMR ID among them: held, and the quarters of its limit it had gone silent (rounded down), with the minute saved and a
// 4-bit check of the IDs. After a restart a slot not held starts that many quarters in, plus the time off: late by under a
// quarter of its limit, never early. Its exact time heard stays in RAM: 7 bytes of settings, not 68

static int xp_find(uint32_t id)
{
	for (unsigned i = 0; id != 0 && i < XP_N; i++)
		if (xp.nc[i].id == id)
			return (int)i;
	return -1;
}

static bool xp_limited(const otar_member_t *m, uint32_t own)
{
	return xp_code(m->flags) != 0 && m->rank == 0 && !(m->flags & OTAR_M_REVOKED) && m->id != own;
}

// One walk of the roster (no copy of it): each slot still limited marked and its code taken, a new member with a
// limit given a free slot, the members with a limit counted. A new one with no free slot (the slots full of members
// leaving) is missed: the next tick walks again, those slots freed
typedef struct {
	uint32_t own, now;
	uint8_t total;
	bool missed;
} xp_walk_t;

static bool xp_mark(const otar_member_t *m, void *ctx)
{
	xp_walk_t *w = ctx;
	if (!xp_limited(m, w->own))
		return true;
	if (w->total < 255u)
		w->total++;
	int i = xp_find(m->id);
	for (unsigned k = 0; i < 0 && k < XP_N; k++)
		if (xp.nc[k].id == 0) {
			i = (int)k;
			memset(&xp.nc[k], 0, sizeof xp.nc[k]);
			xp.nc[k].id = m->id;
			xp.st[k] = 0;
			xp.apv_bits &= (uint16_t)~(1u << k);
			if (xp.loaded) {	// a limit just set, or a take over: counted from now
				xp.st[k] = XS_HEARD;
				xp.nc[k].heard_ms = w->now;
			}
		}
	if (i < 0)
		w->missed = true;
	else
		xp.st[i] = (uint8_t)((xp.st[i] & ~XS_CODE) | XS_KEEP | xp_code(m->flags));
	return true;
}

// A slot's rank by DMR ID among those used: the bits it is saved in
static unsigned xp_rank(unsigned i)
{
	unsigned r = 0;
	for (unsigned k = 0; k < XP_N; k++)
		r += xp.nc[k].id != 0 && xp.nc[k].id < xp.nc[i].id;
	return r;
}

// The check of the slots' IDs: 4 bits, 0 for none
static uint32_t xp_chk(void)
{
	uint32_t h = 0;
	bool any = false;
	for (unsigned i = 0; i < XP_N; i++) {
		h += xp.nc[i].id * 0x9E3779B1u;
		any = any || xp.nc[i].id != 0;
	}
	h ^= h >> 16;
	h ^= h >> 8;
	h = (h ^ (h >> 4)) & 0xFu;
	return h != 0 || !any ? h : 1u;
}

static void xp_sync(uint32_t own, uint32_t now)
{
	xp_walk_t w;
	for (unsigned i = 0; i < XP_N; i++)
		xp.st[i] &= (uint8_t)~XS_KEEP;
	memset(&w, 0, sizeof w);
	w.own = own;
	w.now = now;
	(void)otar_roster_each(xp_mark, &w);
	bool freed = false;
	for (unsigned i = 0; i < XP_N; i++)
		if (!(xp.st[i] & XS_KEEP)) {
			freed = freed || xp.nc[i].id != 0;
			memset(&xp.nc[i], 0, sizeof xp.nc[i]);	// not limited any more, revoked or gone
			xp.st[i] = 0;
			xp.apv_bits &= (uint16_t)~(1u << i);
		}
	xp.nc_total = w.total;
	if (!xp.loaded) {
		// The first since the start: holds and quarters as saved, when the slots are the members they were saved for.
		// Otherwise a hold can't be told whose: every member with a limit held
		settings_t *st = settings_begin();
		uint32_t b = xp_bits(st);
		xp.at0 = xp_u24(st->otar_xp_touch);
		settings_end(0u);
		bool same = ((b & SETTINGS_XP_CHK_MASK) >> SETTINGS_XP_CHK_SHIFT) == xp_chk();
		for (unsigned i = 0; i < XP_N; i++) {
			uint8_t *f = &xp.st[i];
			unsigned r = xp_rank(i);
			uint8_t q = same ? (uint8_t)((b >> (SETTINGS_XP_Q_SHIFT + 2u * r)) & 3u) : 0u;
			if (xp.nc[i].id == 0)
				continue;
			if (same ? (b & SETTINGS_XP_HELD(r)) != 0 : (b & (SETTINGS_XP_HELD(XP_N) - 1u)) != 0)
				*f |= XS_HELD;
			*f = (uint8_t)((*f & ~XS_Q) | (q << XS_Q_SHIFT));
			xp.nc[i].heard_ms = q * xp_limit_min(*f & XS_CODE) / 4u;
		}
		xp.loaded = true;
	}
	xp.nc_ser = codeplug_kv_serial();
	xp.nc_ok = !(w.missed && freed);	// one missed gets a slot freed now at the next tick's walk; past XP_N, none
	xp.dirty = true;
}

static uint32_t xp_slot_silent(const radio_view_t *v, unsigned i, uint32_t now)
{
	bool heard = (xp.st[i] & XS_HEARD) != 0;
	uint32_t s = xp_silent_min(v, heard, xp.nc[i].heard_ms, xp.at0, now);
	return heard ? s : s + xp.nc[i].heard_ms;
}

// The bits from the slots, with the minute by a trusted clock: when they changed, or the minute moved XP_SAVE_MIN
static void xp_save(const radio_view_t *v, uint32_t now)
{
	uint32_t b = xp_chk() << SETTINGS_XP_CHK_SHIFT;
	for (unsigned i = 0; i < XP_N; i++) {
		unsigned r = xp_rank(i);
		b |= (uint32_t)((xp.st[i] & XS_Q) >> XS_Q_SHIFT) << (SETTINGS_XP_Q_SHIFT + 2u * r);
		if (xp.st[i] & XS_HELD)
			b |= SETTINGS_XP_HELD(r);
	}
	settings_t *st = settings_begin();
	b |= xp_bits(st) & SETTINGS_XP_EXPIRED;
	bool ch = b != xp_bits(st);
	uint32_t was = xp_u24(st->otar_xp_touch);
	if (ch)
		xp_put_bits(st, b);
	// The quarters hold at the minute saved with them: without a trusted clock none (no time off counted, late)
	uint32_t at = xp_clock(v) ? v->otar.now_min : 0u;
	if (ch || at >= was + XP_SAVE_MIN || at + XP_SAVE_MIN <= was) {
		xp_put24(st->otar_xp_touch, at);
		ch = ch || at != was;
	}
	// A contact still owed a minute when it couldn't move (under XP_SAVE_MIN since the last): saved at the next look
	xp.touch_due = xp.touch_due && xp_u24(st->otar_xp_touch) != at;
	settings_end(ch ? now : 0u);
	xp.dirty = false;
	xp.save_ms = now;
}

static bool xp_nc_tick(const radio_view_t *v, uint32_t now)
{
	if (!xp.nc_ok || xp.nc_ser != codeplug_kv_serial())
		xp_sync(v->dmr.own_id, now);
	bool held = false;
	for (unsigned i = 0; i < XP_N; i++) {
		uint8_t *f = &xp.st[i];
		uint32_t lim = xp_limit_min(*f & XS_CODE);
		if (lim == 0 || (*f & XS_HELD) || (xp.apv_bits & (1u << i)))
			continue;	// approved: let in when it is next heard, however long that takes
		uint32_t s = xp_slot_silent(v, i, now);
		uint8_t q = s >= lim ? 3u : (uint8_t)(s * 4u / lim);
		if (s >= lim) {
			*f |= XS_HELD;	// silent past its limit: no key goes to it until approved
			held = true;
		}
		if (q != ((*f & XS_Q) >> XS_Q_SHIFT)) {
			*f = (uint8_t)((*f & ~XS_Q) | (q << XS_Q_SHIFT));
			xp.dirty = true;
		}
	}
	// Saved on a change; the minute with them at most every XP_SAVE_MIN by a trusted clock, and only after a member was
	// heard (not each tick: the bits' ranks and check are worked out only then). With nobody heard since the minute
	// saved, the silence a restart counts from it (quarters plus the time off) is at most the true one, and a later
	// minute only makes it less: late, never early. Moving it then is a flash write for nothing, every 10 minutes
	// (found on the bench, 2026-12-05: 8 saves an hour on an idle net control)
	if (held || xp.dirty ||
	    (xp.touch_due && xp_clock(v) && (uint32_t)(now - xp.save_ms) >= XP_SAVE_MIN * 60000u))
		xp_save(v, now);
	return held;
}

// A member's message, its MAC checked under its entry (on_member): heard, when its number is newer than the last.
// Silent past its limit before it, it is held first: the HELLO that ends a long silence is answered with nothing
static void xp_start(uint32_t now);
static void xp_heard(const radio_view_t *v, uint32_t src, uint32_t num, uint32_t now)
{
	// Heard before the first tick since the start (or the codeplug's change): the slots made first, or it is lost
	xp_start(now);
	if (!xp.nc_ok || xp.nc_ser != codeplug_kv_serial())
		xp_sync(v->dmr.own_id, now);
	int i = xp_find(src);
	if (i < 0)
		return;
	xp_slot_t *e = &xp.nc[i];
	uint8_t *f = &xp.st[i];
	if ((*f & XS_HEARD) && num <= e->num)
		return;
	uint32_t lim = xp_limit_min(*f & XS_CODE);
	bool apv = (xp.apv_bits & (1u << i)) != 0;
	xp.apv_bits &= (uint16_t)~(1u << i);
	if (lim != 0 && !apv && !(*f & XS_HELD) && xp_slot_silent(v, (unsigned)i, now) >= lim) {
		*f |= XS_HELD;
		xp.dirty = true;
	}
	*f |= XS_HEARD;
	e->heard_ms = now;
	e->num = num;
	xp.touch_due = true;
}

// Member id held for approval here. Before the saved holds are taken (the first tick), any hold saved counts for all
static bool xp_held(uint32_t id)
{
	if (!xp.loaded) {
		if (own_rank() == 0)
			return false;
		settings_t *st = settings_begin();
		bool any = (xp_bits(st) & (SETTINGS_XP_HELD(XP_N) - 1u)) != 0;
		settings_end(0u);
		return any;
	}
	int i = xp_find(id);
	return i >= 0 && (xp.st[i] & XS_HELD);
}

// Not held any more, and heard now: approved, or joined again in person (ui_svc_net_member_added). Saved at the tick
static void xp_release(uint32_t id, uint32_t now)
{
	int i = xp_find(id);
	if (i < 0)
		return;
	xp_slot_t *e = &xp.nc[i];
	xp.st[i] = (uint8_t)((xp.st[i] & ~(XS_HELD | XS_Q)) | XS_HEARD);
	e->heard_ms = now;
	e->num = 0;
	xp.dirty = true;
}

// ---- Approve keys: the net's active key sent at once (a HELLO's catch-up, flagged now), its ACK waited for, tried
// again 1, 2, 4 and 8 minutes later. Until 2026-12-05 the member got it only at its next HELLO, up to 15 minutes on,
// or never if nobody pressed Request rekey on it (found on air). One that never answers still gets it by its HELLO

static bool xp_apv_waiting(void) { return xp.apv_wait; }
static uint32_t xp_apv_id(void) { return xp.apv_id; }
static uint8_t xp_apv_st(void) { return xp.apv_state; }

// The engine's tick, with the air free (quiet) and the message numbers ready: a try due, or its ACK's wait over
static bool xp_apv_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool can_send)
{
	if (xp.apv_id == 0 || xp.apv_state != UI_APV_SENDING)
		return false;
	if (xp.apv_wait) {
		if ((int32_t)(now - xp.apv_due) < 0)
			return false;
		xp.apv_wait = false;
		if (xp.apv_tries >= XP_APV_TRIES)
			xp.apv_state = UI_APV_NO_ANSWER;
		else
			xp.apv_due = now + (60000u << (xp.apv_tries - 1u));
		return true;
	}
	if (!can_send || (int32_t)(now - xp.apv_due) < 0)
		return false;
	uint32_t num = act_send(v, n, xp.apv_id, false, now);
	if (num == 0) {
		// Refused only for good: the member revoked or gone, or this radio manages no keys. Anything else is a
		// moment's failure (found on the bench 2026-12-06: twice in four approves nothing went, and "Approved, key
		// refused" though the member was fine; the key read or the pair keys can fail while the flash is busy), tried
		// again XP_APV_RETRY_MS on, up to XP_APV_FAILS times, before it says refused
		otar_member_t mm;
		otar_note_dbg(OTAR_DBG_APV, 0x40u);
		if (!v->otar.on || !otar_roster_find(xp.apv_id, &mm) || (mm.flags & OTAR_M_REVOKED) ||
		    ++xp.apv_fails > XP_APV_FAILS)
			xp.apv_state = UI_APV_REFUSED;
		else
			xp.apv_due = now + XP_APV_RETRY_MS;
		return true;
	}
	xp.apv_fails = 0;
	xp.apv_num = num;
	xp.apv_tries++;
	xp.apv_wait = true;
	xp.apv_due = now + ACK_WAIT_MS;
	return true;
}

static bool xp_apv_wants(uint32_t src) { return xp.apv_wait && src != 0 && src == xp.apv_id; }

// Its ACK: stored (or held already), the key sent; then the rekey run's next keyset, if one is open (approve put it off
// by an ACK's wait). True: it was this one's
static bool xp_apv_ack(const otar_msg_t *m, uint32_t src, uint32_t now)
{
	if (!xp_apv_wants(src) || m->echo != xp.apv_num)
		return false;
	xp.apv_wait = false;
	xp.apv_state = m->result == OTAR_ACK_STORED || m->result == OTAR_ACK_HELD ? UI_APV_SENT : UI_APV_REFUSED;
	otar_note_dbg(OTAR_DBG_APV, m->result);
	for (uint8_t i = 0; eng.rk != NULL && i < eng.rk->n; i++)
		if (eng.rk->m[i].id == src && eng.rk->m[i].state == UI_RK_WAIT)
			eng.rk->m[i].due = now;
	return true;
}

// ---- Hooks

// The engine's tick, in a net: a member's silence, a net control's members'
static void xp_start(uint32_t now)
{
	if (!xp.booted) {
		xp.booted = true;
		xp.boot_ms = now;
	}
}

static bool xp_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	xp_start(now);
	if ((uint32_t)(now - xp.tick_at) < XP_TICK_MS)
		return false;
	xp.tick_at = now;
	return n->rank == 0 ? xp_member_tick(v, n, now) : xp_nc_tick(v, now);
}

// Joining, starting or leaving a net (otar_seen_clear): the times and holds were the old net's
static void xp_clear(settings_t *st)
{
	memset(st->otar_xp_bits, 0, sizeof st->otar_xp_bits);
	memset(st->otar_xp_touch, 0, sizeof st->otar_xp_touch);
	xp.heard = xp.fresh = xp.code_ok = xp.nc_ok = false;
	xp.loaded = true;	// nothing saved to take: a slot made from here on counts from then
	xp.at0 = 0;
	memset(xp.nc, 0, sizeof xp.nc);
	memset(xp.st, 0, sizeof xp.st);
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
	if (code != 0 && xp_code(m.flags) == 0 && xp.nc_total >= XP_N)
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
	uint32_t now = hal_millis();
	xp_release(id, now);
	nl_add(UI_NL_APPROVE, id, 0);
	int i = xp_find(id);
	if (i >= 0)
		xp.apv_bits |= (uint16_t)(1u << i);	// off now and back after its limit: let in all the same
	xp.apv_id = id;
	xp.apv_state = UI_APV_SENDING;
	xp.apv_tries = 0;
	xp.apv_fails = 0;
	xp.apv_wait = false;
	xp.apv_due = now;
	// In an open rekey run: its REKEY after the active key's ACK (xp_apv_ack), or an ACK's wait on. Taken out of held
	// here, so the run doesn't send it first: a member behind the active key would refuse the active one after
	for (uint8_t k = 0; eng.rk != NULL && k < eng.rk->n; k++) {
		rk_member_t *mm = &eng.rk->m[k];
		if (mm->id == id && mm->state != UI_RK_OK && mm->state != UI_RK_SYNC) {
			mm->state = UI_RK_WAIT;
			mm->due = now + 2u * ACK_WAIT_MS;
		}
	}
	return UI_NET_OK;
}

uint8_t ui_svc_net_approve_state(uint32_t id) { return id != 0 && id == xp.apv_id ? xp.apv_state : (uint8_t)UI_APV_NONE; }

bool ui_svc_net_held(uint32_t id) { return own_rank() != 0 && xp_held(id); }

uint16_t ui_svc_net_held_count(void)
{
	uint16_t k = 0;
	for (unsigned i = 0; own_rank() != 0 && xp.loaded && i < XP_N; i++)
		k = (uint16_t)(k + ((xp.st[i] & XS_HELD) != 0));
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
static inline bool xp_take_quiet(uint32_t src, uint32_t msgnum, uint32_t now) { return take_msgnum(src, msgnum, now); }
static inline uint32_t xp_apv_id(void) { return 0; }
static inline uint8_t xp_apv_st(void) { return 0; }
static inline void xp_release(uint32_t id, uint32_t now) { (void)id; (void)now; }
static inline bool xp_apv_waiting(void) { return false; }
static inline bool xp_apv_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool can_send)
{
	(void)v; (void)n; (void)now; (void)can_send;
	return false;
}
static inline bool xp_apv_wants(uint32_t src) { (void)src; return false; }
static inline bool xp_apv_ack(const otar_msg_t *m, uint32_t src, uint32_t now)
{
	(void)m; (void)src; (void)now;
	return false;
}
static inline bool xp_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	(void)v; (void)n; (void)now;
	return false;
}
static inline void xp_clear(settings_t *st) { (void)st; }

#endif
