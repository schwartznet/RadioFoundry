// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's UI service stubs: key fill, group key, OTAR net, key PIN, radio silence. Included by ui_sim.c in place, inside the file's top level;
// not a header of its own

#if CONFIG_KEY_FILL
// ---------------- key fill (ui_svc_keyfill.c): a believable session ----------------
// Random key presses until the pool is full (12 from the start, or the kf:full token), then the steps; the other
// radio's side comes from tokens: kf:peer (its next step: COMMIT or RPUB, then READY / DONE), kf:abort (its ABORT),
// kf:fail (no answer: a time-out), kf:rpt (this channel goes through a repeater)
#define KF_SIM_PRESSES	12
#define KF_SIM_CODE	482913u
#define KF_SIM_PEER	9991234u
static struct {
	bool on, low;
	ui_kf_view_t v;
	int seen;		// presses counted so far
	int32_t key;		// UI_KF_JOIN, UI_KF_ADD: a net session
	uint32_t dst;
} kf_sim;
#if CONFIG_OTAR
// ---------------- the net (ui_svc_otar.c's Net screen): a believable roster ----------------
// Start a net takes the pool's presses as key fill does (or net:full); a join that ends Stored makes this radio a
// member of net 1A2B with KF_SIM_PEER as net control 1; an add that ends Stored puts the member in the roster
static struct {
	bool in, starting, has_key;
	uint16_t id;
	uint8_t rank;
	int seen;
	uint8_t left;		// random presses still wanted
	uint8_t n;
	uint32_t ids[8];
	uint8_t ranks[8];
	uint8_t flags[8];
	bool wipe;
	uint8_t sched;
	uint32_t sched_at;
	uint32_t inv_id;
	uint32_t wipe_id;
	bool wipe_whole;	// the last wipe was of the whole radio (WIPE)
	bool wipe_kill;		// ... and a kill (KILL, otar.md 65.3)
	bool sil_off;		// Remote silence off
	uint32_t sil_id;	// a member's radio silence asked: answered at once, as asked
	bool sil_on;
	uint32_t sr_id;		// a silent revoke: done at once, the member revoked
	uint32_t apv_id;	// Approve keys: the member approved last, its key "sending" from then on (no air)
	uint8_t hello;
	bool share;		// Share location
	uint32_t loc_id;	// the member asked where it is: asking until loc:pos, loc:nofix, loc:refused or loc:none
	uint8_t loc_state;
	uint32_t loc_at;	// when it answered
	uint32_t gs_id;		// the member asked its status: asking until gs:got, gs:charging or gs:none
	uint8_t gs_state;
	bool gs_chg;		// gs:charging: its battery rising
	uint32_t gs_at;
	otar_chan_t chan;	// the net's channel (otar.md 7.8): "NET CH" from a start or a join, until Net channel
	bool away;		// netaway: the radio is tuned away from it
	bool pend;		// netpend: net control 2 says net control 1 is lost, waiting for this radio's answer
	bool busy;		// netbusy: a roster write is under way (a take over can't be accepted yet)
	bool held;		// netheld: the scheduled rekey is due and waits for a change over
	bool zone_run;		// a net control's zone run (otar.md 47.4): going until the flow ends
	char names[8][UI_NET_NAME_MAX];	// members' names (otar.md 45): "" its DMR ID
} net_sim;
// The net's policy and PIN (otar.md 58): set from the screens, or netpin:<8 digits> (a PIN set), netpolicy:<flags>
static struct {
	uint8_t flags, co;
	uint8_t lw, sv;		// lone worker and survival mode (otar.md 58.6), netopts:<lw>,<sv>
	uint16_t dslot_miss;	// members whose build can't take the net's data on the other slot (60), dslotmiss:<n>
	bool pin_set;
	char pin[OTAR_PIN_LEN];
	uint8_t wrong;
	uint32_t last_wrong;
} pol_sim;

// The net's channel a start or a join leaves: "NET CH" on 464.5 MHz
static void net_sim_chan(void)
{
	memset(&net_sim.chan, 0, sizeof net_sim.chan);
	net_sim.chan.rx_hz = 464500000u;
	net_sim.chan.tx_hz = 464500000u;
	net_sim.chan.cc_ts = 1u;
	memcpy(net_sim.chan.name, "NET CH", 6);
	net_sim.away = false;
}

static void net_sim_add(uint32_t id, uint8_t rank)
{
	for (uint8_t i = 0; i < net_sim.n; i++)
		if (net_sim.ids[i] == id)
			return;
	if (net_sim.n < 8) {
		net_sim.names[net_sim.n][0] = 0;
		net_sim.ids[net_sim.n] = id;
		net_sim.ranks[net_sim.n++] = rank;
	}
}

void ui_svc_net_view(ui_net_view_t *v)
{
	static const uint8_t fp[3] = { 0xAB, 0x12, 0xCD };
	memset(v, 0, sizeof *v);
	v->in_net = net_sim.in;
	v->net_id = net_sim.id;
	v->rank = net_sim.rank;
	v->has_key = net_sim.has_key;
	if (v->has_key)
		memcpy(v->fp, fp, 3);
	v->starting = net_sim.starting;
	v->presses = net_sim.starting ? net_sim.left : 0;
	// In a net its policy decides (otar.md 58.2)
	v->remote_wipe = net_sim.in ? !(pol_sim.flags & OTAR_POL_NO_ZEROIZE) : net_sim.wipe;
	v->remote_silence = net_sim.in ? !(pol_sim.flags & OTAR_POL_NO_SILENCE) : !net_sim.sil_off;
	v->remote_stun = net_sim.in ? !(pol_sim.flags & OTAR_POL_NO_STUN) : !net_sim.sil_off;
	v->share_location = net_sim.in ? !(pol_sim.flags & OTAR_POL_NO_LOCATE) : net_sim.share;
	v->sched_days = net_sim.sched;
	v->sched_at = net_sim.sched_at;
	v->sched_held = net_sim.held;
	v->hello = net_sim.hello;
	v->pend = net_sim.in && net_sim.pend;
	v->pend_from = 2;
	v->pend_lost = 1;
	v->senior = net_sim.in && net_sim.rank == 1;
	if (net_sim.in)
		v->chan = net_sim.chan;
}
void ui_svc_net_quick(ui_net_quick_t *q)
{
	q->in_net = net_sim.in;
	q->rank = net_sim.in ? net_sim.rank : 0u;
	q->starting = net_sim.starting;
	q->pend = net_sim.in && net_sim.pend;
}
static ui_roster_view_t ros_sim;
void ui_svc_net_policy_view(ui_pol_view_t *p)
{
	memset(p, 0, sizeof *p);
	p->flags = pol_sim.flags;
	p->co = pol_sim.co;
	p->co_min = otar_policy_co_min(pol_sim.co);
	p->pin_set = pol_sim.pin_set;
	p->pin_wait_ms = ui_svc_net_pin_wait_ms();
	p->sched = net_sim.sched;
	p->lw = pol_sim.lw;
	p->sv = pol_sim.sv;
	p->dslot = (pol_sim.flags & OTAR_POL_DSLOT) != 0;
}
uint16_t ui_svc_net_dslot_missing(uint32_t own) { (void)own; return net_sim.rank != 0 ? pol_sim.dslot_miss : 0u; }
bool ui_svc_net_dslot(void) { return net_sim.in && (pol_sim.flags & OTAR_POL_DSLOT) != 0; }
uint8_t ui_svc_net_set_opts(const radio_view_t *v, uint8_t lw, uint8_t sv)
{
	(void)v;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	pol_sim.lw = lw < OTAR_POL_LW_N ? lw : 0u;
	pol_sim.sv = sv < OTAR_POL_SV_N ? sv : 0u;
	ros_sim = (ui_roster_view_t){ .on = true, .pol_only = true };
	return UI_NET_OK;
}
// What the net sets on this radio while in it (the firmware's ui_svc_otar.c); ui_sim.c's settings ask them
int32_t ui_svc_net_lone(void) { return net_sim.in && pol_sim.lw != 0 ? (int32_t)otar_policy_lw_min(pol_sim.lw) : -1; }
int32_t ui_svc_net_surv(void) { return net_sim.in && pol_sim.sv != 0 ? (int32_t)pol_sim.sv : -1; }
uint8_t ui_svc_net_set_policy(const radio_view_t *v, uint8_t flags, uint8_t co)
{
	(void)v;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	pol_sim.flags = (uint8_t)(flags & OTAR_POL_FLAGS);
	pol_sim.co = co < OTAR_POL_CO_N ? co : pol_sim.co;
	ros_sim = (ui_roster_view_t){ .on = true, .pol_only = true };
	return UI_NET_OK;
}
uint8_t ui_svc_net_pin_set(const radio_view_t *v, const char *pin, uint8_t len)
{
	(void)v;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	if (!otar_pin_valid(pin, len))
		return UI_NET_BAD_PIN;
	memcpy(pol_sim.pin, pin, OTAR_PIN_LEN);
	pol_sim.pin_set = true;
	pol_sim.wrong = 0;
	return UI_NET_OK;
}
uint32_t ui_svc_net_pin_wait_ms(void)
{
	uint32_t d = otar_pin_delay_ms(pol_sim.wrong), gone = hal_millis() - pol_sim.last_wrong;
	return !pol_sim.pin_set || gone >= d ? 0u : d - gone;
}
uint8_t ui_svc_net_pin_try(const char *pin, uint8_t len, uint32_t *wait_ms)
{
	*wait_ms = 0;
	if (!pol_sim.pin_set)
		return UI_NP_NONE;
	if ((*wait_ms = ui_svc_net_pin_wait_ms()) != 0)
		return UI_NP_WAIT;
	if (otar_pin_valid(pin, len) && memcmp(pin, pol_sim.pin, OTAR_PIN_LEN) == 0) {
		pol_sim.wrong = 0;
		return UI_NP_RIGHT;
	}
	if (pol_sim.wrong < OTAR_PIN_WRONG_MAX)
		pol_sim.wrong++;
	pol_sim.last_wrong = hal_millis();
	*wait_ms = ui_svc_net_pin_wait_ms();
	return UI_NP_WRONG;
}
bool ui_svc_net_on_chan(const radio_view_t *v)
{
	(void)v;
	return !net_sim.away;
}
// Request keys: the net control answers at once, up to date (the sim's member manages its keys whatever the view says)
// Key check-in (otar.md 44): never in the sim
void ui_svc_net_hop_went(bool ok) { (void)ok; }
void ui_svc_net_hop_user(void) {}
bool ui_svc_net_hopping(uint32_t *since) { (void)since; return false; }
uint32_t input_idle_ms(void) { return 60000u; }	// the check-in's quiet test (ui_app.c)
// Survival mode (ui_menus_survival.c): the net needing this radio's position (netgps:on|off); the GPS module's power
// as ui_svc_apply left it is sim_gps_power (ui_sim.c)
bool ui_svc_net_needs_gps(void) { return sim_net_gps; }
uint8_t ui_svc_net_request_keys(const radio_view_t *v)
{
	(void)v;
	if (!net_sim.in || net_sim.rank != 0)
		return UI_NET_NO_MEMBER;
	net_sim.hello = UI_HELLO_CURRENT;
	return UI_NET_OK;
}
void ui_svc_net_start(uint32_t own)
{
	net_sim.starting = true;
	net_sim.seen = presses;
	net_sim.left = KF_SIM_PRESSES;	// the press that chose Start a net counts too, at the next tick, as on the radio
	net_sim.n = 0;
	net_sim_add(own, 1);
}
void ui_svc_net_cancel_start(void) { net_sim.starting = false; }
void ui_svc_net_leave(const radio_view_t *v)
{
	memset(&pol_sim, 0, sizeof pol_sim);	// the policy and its PIN go with the net (otar.md 58.5)
	net_sim.in = false;
	net_sim.rank = 0;
	net_sim.id = 0;
	net_sim.n = 0;
	memset(&net_sim.chan, 0, sizeof net_sim.chan);
	net_sim.away = false;
}
uint16_t ui_svc_net_members(void) { return net_sim.n; }
bool ui_svc_net_member(uint16_t i, uint32_t *id, uint8_t *rank, uint8_t fp[3])
{
	if (i >= net_sim.n)
		return false;
	*id = net_sim.ids[i];
	*rank = net_sim.ranks[i];
	fp[0] = (uint8_t)(0x10 + i);
	fp[1] = 0x2F;
	fp[2] = 0x3E;
	return true;
}
// Phase 4: ranks and revoking change the roster at once; a take over revokes the best-ranked net control above this
// radio (none while it is NC 1; netnc2 makes it NC 2 under the one it joined)
uint8_t ui_svc_net_member_flags(uint16_t i) { return i < net_sim.n ? net_sim.flags[i] : 0; }
static int sim_member(uint32_t id)
{
	for (uint8_t i = 0; i < net_sim.n; i++)
		if (net_sim.ids[i] == id)
			return i;
	return -1;
}
// Key expiry (otar.md 46): the limit set at once in the member's flags, as the engine's entry carries it; netxpheld
// holds a member, Approve releases it
uint8_t ui_svc_net_set_expiry(const radio_view_t *v, uint32_t id, uint8_t code)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	if (i < 0 || id == v->dmr.own_id || code >= 8u || net_sim.ranks[i] != 0 || (net_sim.flags[i] & UI_NET_M_REVOKED))
		return UI_NET_NO_MEMBER;
	net_sim.flags[i] = (uint8_t)((net_sim.flags[i] & ~UI_NET_M_XP_MASK) | (code << UI_NET_M_XP_SHIFT));
	return UI_NET_OK;
}
uint8_t ui_svc_net_approve(const radio_view_t *v, uint32_t id)
{
	(void)v;
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (i < 0 || !(net_sim.flags[i] & UI_NET_M_HELD))
		return UI_NET_NO_MEMBER;
	net_sim.flags[i] &= (uint8_t)~UI_NET_M_HELD;
	net_sim.apv_id = id;
	return UI_NET_OK;
}
uint8_t ui_svc_net_approve_state(uint32_t id) { return id != 0 && id == net_sim.apv_id ? UI_APV_SENDING : UI_APV_NONE; }
bool ui_svc_net_held(uint32_t id)
{
	int i = sim_member(id);
	return i >= 0 && (net_sim.flags[i] & UI_NET_M_HELD);
}
uint16_t ui_svc_net_held_count(void)
{
	uint16_t k = 0;
	for (uint8_t i = 0; i < net_sim.n; i++)
		k = (uint16_t)(k + ((net_sim.flags[i] & UI_NET_M_HELD) != 0));
	return k;
}
uint16_t ui_svc_net_expiry_hours(uint8_t code)
{
	static const uint16_t h[8] = { 0u, 2u, 4u, 6u, 12u, 24u, 48u, 168u };
	return code < 8u ? h[code] : 0u;
}
static int sim_take_over_who(void);
// As the engine: from the authority (no net control above this one that isn't removed), a rank below its own
uint8_t ui_svc_net_set_rank(const radio_view_t *v, uint32_t id, uint8_t rank)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (sim_take_over_who() >= 0)
		return UI_NET_NOT_FIRST;
	if (i < 0 || id == v->dmr.own_id || (rank != 0 && rank <= net_sim.rank) || rank > 4 || net_sim.flags[i])
		return UI_NET_NO_MEMBER;
	net_sim.ranks[i] = rank;
	return UI_NET_OK;
}
// Names (otar.md 45): as the engine, the senior net control alone names, any member on the roster, itself too
uint8_t ui_svc_net_set_name(const radio_view_t *v, uint32_t id, const char *name)
{
	(void)v;
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (sim_take_over_who() >= 0)
		return UI_NET_NOT_FIRST;
	size_t n = strlen(name);
	if (n >= UI_NET_NAME_MAX || (n != 0 && (name[0] == ' ' || name[n - 1] == ' ')))
		return UI_NET_BAD_NAME;
	for (size_t k = 0; k < n; k++)
		if (!(name[k] == ' ' || (name[k] >= '0' && name[k] <= '9') || ((name[k] | 0x20) >= 'a' && (name[k] | 0x20) <= 'z')))
			return UI_NET_BAD_NAME;
	if (i < 0)
		return UI_NET_NO_MEMBER;
	memcpy(net_sim.names[i], name, n + 1);
	return UI_NET_OK;
}
void ui_svc_net_name(uint32_t id, char out[UI_NET_NAME_MAX])
{
	int i = sim_member(id);
	if (i >= 0 && net_sim.names[i][0] != 0)
		memcpy(out, net_sim.names[i], UI_NET_NAME_MAX);
	else
		snprintf(out, UI_NET_NAME_MAX, "%lu", (unsigned long)id);
}
int ui_svc_net_member_index(uint32_t id) { return sim_member(id); }
uint8_t ui_svc_net_revoke(const radio_view_t *v, uint32_t id)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (i < 0 || id == v->dmr.own_id || net_sim.flags[i])
		return UI_NET_NO_MEMBER;
	if (net_sim.ranks[i] != 0 && net_sim.ranks[i] <= net_sim.rank)
		return UI_NET_HIGHER;
	net_sim.flags[i] = UI_NET_M_REVOKED;
	return UI_NET_OK;
}
static int sim_take_over_who(void)
{
	int best = -1;
	for (uint8_t i = 0; net_sim.rank >= 2 && i < net_sim.n; i++)
		if (net_sim.ranks[i] != 0 && net_sim.ranks[i] < net_sim.rank && !net_sim.flags[i] &&
		    (best < 0 || net_sim.ranks[i] < net_sim.ranks[best]))
			best = i;
	return best;
}
uint8_t ui_svc_net_take_over_who(void)
{
	int best = sim_take_over_who();
	return best < 0 ? 0 : net_sim.ranks[best];
}
uint8_t ui_svc_net_take_over(const radio_view_t *v, uint8_t *lost)
{
	(void)v;
	*lost = 0;
	if (net_sim.rank < 2)
		return UI_NET_NOT_NC;
	int best = sim_take_over_who();
	if (best < 0)
		return UI_NET_NO_LOST;
	*lost = net_sim.ranks[best];
	net_sim.flags[best] = UI_NET_M_REVOKED;
	return UI_NET_OK;
}
// A wipe is answered at once: wiped
uint8_t ui_svc_net_wipe(const radio_view_t *v, uint32_t id, bool whole)
{
	int i = sim_member(id);
	if (i < 0 || id == v->dmr.own_id)
		return UI_NET_NO_MEMBER;
	net_sim.wipe_id = id;
	net_sim.wipe_whole = whole;
	net_sim.wipe_kill = false;
	return UI_NET_OK;
}
bool ui_svc_net_wipe_whole(uint32_t id) { return id != 0 && id == net_sim.wipe_id && net_sim.wipe_whole; }
// Kill (otar.md 65.3): as a sanitize, marked
uint8_t ui_svc_net_kill(const radio_view_t *v, uint32_t id)
{
	uint8_t r = ui_svc_net_wipe(v, id, true);
	net_sim.wipe_kill = r == UI_NET_OK;
	return r;
}
bool ui_svc_net_wipe_kill(uint32_t id) { return id != 0 && id == net_sim.wipe_id && net_sim.wipe_kill; }
// Radio silence: answered at once, as asked
uint8_t ui_svc_net_silence(const radio_view_t *v, uint32_t id, bool on)
{
	int i = sim_member(id);
	if (i < 0 || id == v->dmr.own_id)
		return UI_NET_NO_MEMBER;
	net_sim.sil_id = id;
	net_sim.sil_on = on;
	return UI_NET_OK;
}
uint8_t ui_svc_net_silence_state(uint32_t id, bool *on)
{
	*on = net_sim.sil_on;
	return id != 0 && id == net_sim.sil_id ? (net_sim.sil_on ? UI_SIL_ON : UI_SIL_OFF) : UI_SIL_NONE;
}
void ui_svc_net_set_remote_silence(bool on) { net_sim.sil_off = !on; }
// A silent revoke: the throwaway key taken at once, the member revoked
uint8_t ui_svc_net_silent_revoke(const radio_view_t *v, uint32_t id)
{
	int i = sim_member(id);
	if (i < 0 || id == v->dmr.own_id)
		return UI_NET_NO_MEMBER;
	if (net_sim.flags[i] & UI_NET_M_REVOKED)
		return UI_NET_NO_MEMBER;
	net_sim.sr_id = id;
	net_sim.flags[i] |= UI_NET_M_REVOKED;
	return UI_NET_OK;
}
uint8_t ui_svc_net_silent_revoke_state(uint32_t id) { return id != 0 && id == net_sim.sr_id ? UI_SR_DONE : UI_SR_NONE; }
bool ui_svc_net_out_of_sync(uint32_t id) { (void)id; return false; }
uint8_t ui_svc_net_wipe_state(uint32_t id)
{
	return id != 0 && id == net_sim.wipe_id ? UI_ZZ_WIPED : UI_ZZ_NONE;
}
// A take over answered: accepted, net control 1 is revoked on this radio's roster
uint8_t ui_svc_net_accept(bool yes)
{
	if (!net_sim.pend)
		return UI_NET_NO_LOST;
	if (yes && net_sim.busy)
		return UI_NET_BUSY;
	net_sim.pend = false;
	for (uint8_t i = 0; yes && i < net_sim.n; i++)
		if (net_sim.ranks[i] == 1)
			net_sim.flags[i] = UI_NET_M_REVOKED;
	return UI_NET_OK;
}
void ui_svc_net_set_remote_wipe(bool on) { net_sim.wipe = on; }
// In a net the net decides (otar.md 40): the three permissions are the net's
bool ui_svc_net_decides(void) { return net_sim.in; }
// Sanitize the net: running until wn:done (every member asked; wn:done keeps the last as no answer, wn:all wiped all)
static ui_wn_view_t wn_sim;
static int wn_self;		// this radio's own wipe asked
uint8_t ui_svc_net_wipe_net(const radio_view_t *v, bool whole)
{
	(void)v;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	memset(&wn_sim, 0, sizeof wn_sim);
	wn_sim.on = true;
	wn_sim.whole = whole;
	wn_sim.total = (uint8_t)(net_sim.n > 0 ? net_sim.n - 1u : 0u);
	return UI_NET_OK;
}
void ui_svc_net_wipe_net_view(ui_wn_view_t *r) { *r = wn_sim; }
uint8_t ui_svc_net_wipe_net_self(void)
{
	if (!wn_sim.tried)
		return UI_NET_BUSY;
	wn_self++;
	return UI_NET_OK;
}
void ui_svc_net_set_share_location(bool on) { net_sim.share = on; }
// Get location: asking, then what the token says (sim_loc_token): a position 1.2 km north-east, its fix 40 s old
uint8_t ui_svc_net_locate(const radio_view_t *v, uint32_t id)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (i < 0 || id == v->dmr.own_id || net_sim.flags[i])
		return UI_NET_NO_MEMBER;
	if (net_sim.loc_state == UI_LOC_ASKING)
		return UI_NET_BUSY;
	net_sim.loc_id = id;
	net_sim.loc_state = UI_LOC_ASKING;
	return UI_NET_OK;
}
void ui_svc_net_locate_view(uint32_t id, ui_loc_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id == 0 || id != net_sim.loc_id)
		return;
	r->state = net_sim.loc_state;
	if (r->state != UI_LOC_GOT)
		return;
	r->lat = -338688512;
	r->lon = -1512093045;
	r->alt_m = 58;
	r->age_s = 40u + (hal_millis() - net_sim.loc_at) / 1000u;
	r->range = true;
	r->dist_m = 1240;
	r->bearing = 45;
}
static bool sim_loc_token(const char *arg)
{
	if (net_sim.loc_state != UI_LOC_ASKING)
		return false;
	net_sim.loc_state = strcmp(arg, "pos") == 0 ? UI_LOC_GOT : strcmp(arg, "nofix") == 0 ? UI_LOC_NO_FIX :
			    strcmp(arg, "refused") == 0 ? UI_LOC_REFUSED : UI_LOC_NO_ANSWER;
	net_sim.loc_at = hal_millis();
	changed();
	return true;
}
// Get status (otar.md 57): asking, then what the token says (sim_gs_token): a member at 78%, 8.04 V
uint8_t ui_svc_net_status(const radio_view_t *v, uint32_t id)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (i < 0 || id == v->dmr.own_id || net_sim.flags[i])
		return UI_NET_NO_MEMBER;
	if (net_sim.gs_state == UI_GS_ASKING)
		return UI_NET_BUSY;
	net_sim.gs_id = id;
	net_sim.gs_state = UI_GS_ASKING;
	return UI_NET_OK;
}
void ui_svc_net_status_view(uint32_t id, ui_gs_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id == 0 || id != net_sim.gs_id)
		return;
	r->state = net_sim.gs_state;
	if (r->state != UI_GS_ASKING)
		r->age_s = (hal_millis() - net_sim.gs_at) / 1000u;
	if (r->state != UI_GS_GOT)
		return;
	otar_status_t *s = &r->s;
	s->flags = OTAR_STS_LOC | OTAR_STS_WIPE | OTAR_STS_FIX | OTAR_STS_CLOCK | OTAR_STS_TREND | OTAR_STS_NEXT;
	s->bat_mv = 8040;
	s->bat_pct = 78;
	s->trend_10mv = net_sim.gs_chg ? 6 : -2;
	s->ptt_s = 340;
	s->rx_s = 42;
	s->rssi_dbm = -87;
	s->up_s = 8040;
	s->build = 0x2eb59142u;
	s->keyset = 41;
	s->kid = 117;
	s->clock_src = UTC_SRC_GPS;
	s->pos_src = POSITION_SRC_GPS;
	s->fix_age_s = 12;
}
static bool sim_gs_token(const char *arg)
{
	if (net_sim.gs_state != UI_GS_ASKING)
		return false;
	net_sim.gs_state = strcmp(arg, "none") == 0 ? UI_GS_NO_ANSWER : UI_GS_GOT;
	net_sim.gs_chg = strcmp(arg, "charging") == 0;
	net_sim.gs_at = hal_millis();
	changed();
	return true;
}
// TIME, the schedule, INVENTORY: the time goes out at once; a member asked holds keyset 1, the same key
// Send the time's results: the simulator has no air, so its one member took it at once
static ui_time_view_t time_sim;
uint8_t ui_svc_net_send_time(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (v->dmr.target_private || v->dmr.target_id == 0)
		return UI_NET_NO_TG;
	if (!v->otar.clock_ok || v->otar.clock_src != UTC_SRC_GPS)
		return UI_NET_NO_CLOCK;	// GPS only (otar.md 47)
	time_sim = (ui_time_view_t){ .shown = true, .sent = 1 };
	return UI_NET_OK;
}
void ui_svc_net_time_view(ui_time_view_t *r) { *r = time_sim; }
uint8_t ui_svc_net_set_schedule(const radio_view_t *v, uint8_t days)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (days != 0 && !v->otar.clock_ok)
		return UI_NET_NO_CLOCK;
	net_sim.sched = days;
	net_sim.sched_at = days != 0 ? v->otar.now_min + days * 1440u : 0;
	return UI_NET_OK;
}
uint8_t ui_svc_net_inventory(const radio_view_t *v, uint32_t id)
{
	int i = sim_member(id);
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (i < 0 || id == v->dmr.own_id || net_sim.flags[i])
		return UI_NET_NO_MEMBER;
	net_sim.inv_id = id;
	return UI_NET_OK;
}
void ui_svc_net_joined(void)
{
}

void ui_svc_net_seen_clear(uint32_t now)
{
	(void)now;
}

void ui_svc_noise_want(uint32_t now)
{
	(void)now;
}

void ui_svc_net_inventory_view(uint32_t id, ui_inv_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id == 0 || id != net_sim.inv_id)
		return;
	r->state = UI_INV_GOT;
	r->n = 1;
	r->keyset[0] = 1;
	r->same[0] = true;
}

// Check all members (otar.md 30): every member but this radio waiting, the first asking; tokens rc:ok (the one asked
// holds keyset 1, the same key), rc:next (... and next keyset 2), rc:behind (keyset 0), rc:other, rc:nokeys, rc:none
static struct {
	bool on;
	uint8_t n;
	ui_rc_member_t m[8];
} rc_sim;

static void rc_sim_next(void)
{
	for (uint8_t i = 0; i < rc_sim.n; i++)
		if (rc_sim.m[i].state == UI_RC_WAIT) {
			rc_sim.m[i].state = UI_RC_ASKING;
			return;
		}
	rc_sim.on = false;
}
uint8_t ui_svc_net_rollcall(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (rc_sim.on)
		return UI_NET_BUSY;
	memset(&rc_sim, 0, sizeof rc_sim);
	for (uint8_t i = 0; i < net_sim.n; i++)
		if (net_sim.ids[i] != v->dmr.own_id && !net_sim.flags[i])
			rc_sim.m[rc_sim.n++].id = net_sim.ids[i];
	if (rc_sim.n == 0)
		return UI_NET_NO_MEMBER;
	rc_sim.on = true;
	rc_sim_next();
	return UI_NET_OK;
}
void ui_svc_net_rollcall_view(ui_rc_view_t *r)
{
	memset(r, 0, sizeof *r);
	r->on = rc_sim.on;
	r->done = !rc_sim.on && rc_sim.n != 0;
	r->members = rc_sim.n;
	for (uint8_t i = 0; i < rc_sim.n; i++)
		r->ok = (uint8_t)(r->ok + (rc_sim.m[i].state == UI_RC_OK));
}
bool ui_svc_net_rollcall_member(uint16_t i, ui_rc_member_t *m)
{
	if (i >= rc_sim.n)
		return false;
	*m = rc_sim.m[i];
	return true;
}
// Fleet status (otar.md 59): every member but this radio and the revoked answers at once, the first 78% on key 161,
// the next on another build, the third not at all
static struct {
	bool on;
	uint8_t n;
	ui_fl_member_t m[OTAR_ROSTER_MAX];
} fl_sim;
uint8_t ui_svc_net_fleet(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	memset(&fl_sim, 0, sizeof fl_sim);
	for (uint8_t i = 0; i < net_sim.n; i++) {
		if (net_sim.ids[i] == v->dmr.own_id || net_sim.flags[i])
			continue;
		ui_fl_member_t *m = &fl_sim.m[fl_sim.n];
		m->id = net_sim.ids[i];
		m->state = fl_sim.n == 2u ? UI_FL_NO_ANSWER : UI_FL_GOT;
		m->pct = (uint8_t)(78u - 20u * fl_sim.n);
		m->keyset = 84;
		m->kid = 161;
		m->build = fl_sim.n == 1u ? 0x52a6e5d2u : 0x4ae42ba8u;
		fl_sim.n++;
	}
	return fl_sim.n == 0 ? UI_NET_NO_MEMBER : UI_NET_OK;
}
void ui_svc_net_fleet_view(ui_fl_view_t *r)
{
	memset(r, 0, sizeof *r);
	r->members = fl_sim.n;
	for (uint8_t i = 0; i < fl_sim.n; i++) {
		r->got = (uint8_t)(r->got + (fl_sim.m[i].state == UI_FL_GOT));
		r->other = (uint8_t)(r->other + (fl_sim.m[i].state == UI_FL_GOT && fl_sim.m[i].build == 0x52a6e5d2u));
	}
}
bool ui_svc_net_fleet_member(uint16_t i, ui_fl_member_t *m)
{
	if (i >= fl_sim.n)
		return false;
	*m = fl_sim.m[i];
	return true;
}
// The net log (otar.md 50): one of each kind, the longest names, for the layout check
static const ui_nl_entry_t nl_sim[] = {
	{ 1796500000u, 4674719u, 1u, UI_NL_WIPED }, { 1796490000u, 0u, 117u, UI_NL_CHANGEOVER },
	{ 1796480000u, 1234567u, UI_NET_IW_UNKNOWN, UI_NL_ALERT }, { 1796470000u, 4675810u, 0x101u, UI_NL_SILENCED },
	{ 1796460000u, 4674131u, 0u, UI_NL_SREVOKE }, { 1796450000u, 4674719u, 2u, UI_NL_RANK },
	{ 1796440000u, 0u, 60u, UI_NL_REKEY }, { 1796430000u, 4678512u, 0u, UI_NL_TAKE_OVER },
	{ 1796420000u, 4674131u, 0u, UI_NL_APPROVE }, { 1796410000u, 0u, 1u, UI_NL_WIPE_NET },
	{ 1796400000u, 0u, 24u, UI_NL_EXPIRED }, { 0u, 0u, 0x0E95u, UI_NL_JOINED },
};
uint8_t ui_svc_net_log_open(void) { return (uint8_t)(sizeof nl_sim / sizeof nl_sim[0]); }
bool ui_svc_net_log_item(uint8_t i, ui_nl_entry_t *e)
{
	if (i >= sizeof nl_sim / sizeof nl_sim[0])
		return false;
	*e = nl_sim[i];
	return true;
}
void ui_svc_net_log_close(void) {}
// Two-person rule (otar.md 51): "nettp" (sim_token) puts a question to this radio
static ui_tp_view_t tp_sim_q;
static bool tp_sim_on;
bool ui_svc_net_tp_question(ui_tp_view_t *q)
{
	*q = tp_sim_q;
	return tp_sim_on;
}
uint8_t ui_svc_net_tp_answer(const radio_view_t *v, bool yes)
{
	(void)v;
	(void)yes;
	if (!tp_sim_on)
		return UI_NET_NO_MEMBER;
	tp_sim_on = false;
	return UI_NET_OK;
}
void ui_svc_net_tp_view(ui_tp_view_t *s) { memset(s, 0, sizeof *s); }
// Stun (otar.md 52): as radio silence in the sim
uint8_t ui_svc_net_stun(const radio_view_t *v, uint32_t id, bool on)
{
	(void)v;
	(void)id;
	(void)on;
	return UI_NET_OK;
}
uint8_t ui_svc_net_stun_state(uint32_t id, bool *on)
{
	(void)id;
	*on = false;
	return UI_SIL_NONE;
}
bool ui_svc_net_stunned(void) { return false; }
// Secure emergency and the duress PIN (otar.md 54)
bool ui_svc_net_emergency(bool on) { return !(on && emergency_fail); }	// emfail:1: neither can go
uint8_t ui_svc_net_keypair_new(void) { return UI_NET_OK; }
uint8_t ui_svc_net_listen(const radio_view_t *v, uint32_t id, uint8_t secs) { (void)v; (void)id; (void)secs; return UI_NET_OK; }
uint8_t ui_svc_net_listen_state(uint32_t id) { (void)id; return UI_LS_NONE; }
void ui_svc_net_duress(bool zero) { (void)zero; }
static bool duress_sim_set, duress_sim_zero;
bool ui_svc_duress_is_set(void) { return duress_sim_set; }
uint8_t ui_svc_duress_set(const char *pin, uint8_t len) { (void)pin; (void)len; duress_sim_set = true; return 0; }
void ui_svc_duress_clear(void) { duress_sim_set = false; }
bool ui_svc_duress_zero(void) { return duress_sim_zero; }
void ui_svc_duress_set_zero(bool zero) { duress_sim_zero = zero; }
// Position tracking (otar.md 53): three members, one each way
uint8_t ui_svc_net_track_mins(void) { return 15; }
uint8_t ui_svc_net_track_set(uint8_t mins) { (void)mins; return UI_NET_OK; }
void ui_svc_net_fence_view(uint16_t *km, bool *zero) { *km = 25; *zero = true; }
uint8_t ui_svc_net_fence_set(uint16_t km, bool zero) { (void)km; (void)zero; return UI_NET_OK; }
bool ui_svc_net_track_item(uint8_t i, ui_trk_view_t *t)
{
	static const ui_trk_view_t sim[] = {
		{ 4674719u, UI_LOC_GOT, 0, 0, 125u, true, 12500u, 45u },
		{ 4675810u, UI_LOC_NO_FIX, 0, 0, 3600u, false, 0, 0 },
		{ 4674131u, UI_LOC_REFUSED, 0, 0, 30u, false, 0, 0 },
		{ 4678512u, UI_LOC_OUTSIDE, 0, 0, 65u, true, 26300u, 270u },
	};
	if (i >= sizeof sim / sizeof sim[0])
		return false;
	*t = sim[i];
	return true;
}
static bool rc_sim_token(const char *arg)
{
	for (uint8_t i = 0; i < rc_sim.n; i++) {
		ui_rc_member_t *m = &rc_sim.m[i];
		if (m->state != UI_RC_ASKING)
			continue;
		m->keyset = strcmp(arg, "behind") == 0 ? 0u : 1u;
		m->next = strcmp(arg, "next") == 0 ? 2u : 0u;
		m->state = strcmp(arg, "ok") == 0 || strcmp(arg, "next") == 0 ? UI_RC_OK :
			   strcmp(arg, "behind") == 0 ? UI_RC_BEHIND : strcmp(arg, "other") == 0 ? UI_RC_OTHER :
			   strcmp(arg, "nokeys") == 0 ? UI_RC_NO_KEYS : strcmp(arg, "rejoin") == 0 ? UI_RC_REJOIN : UI_RC_NO_ANSWER;
		rc_sim_next();
		changed();
		return true;
	}
	return false;
}

// Rekeying: Rekey now runs at once with key 2 to every member but this radio; tokens rk:ack (the next member ACKs) and
// rk:fail (it doesn't). Change over the net makes this radio's next key active
static struct {
	bool on;
	uint8_t n;
	uint32_t ids[8];
	uint8_t state[8];
	uint32_t changeover;
	bool cancel;		// Cancel the change (otar.md 7.9): rk:ack is then the next member's "dropped"
} rk_sim;

uint8_t ui_svc_net_rekey(const radio_view_t *v, uint16_t mins)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (!v->otar.on)
		return UI_NET_NOT_MANAGED;
	if (rk_sim.on && !rk_sim.cancel)
		return UI_NET_BUSY;
	memset(&rk_sim, 0, sizeof rk_sim);
	rk_sim.on = true;
	rk_sim.changeover = mins != 0 && v->otar.clock_ok ? v->otar.now_min + mins : 0;
	for (uint8_t i = 0; i < net_sim.n; i++)
		if (net_sim.ids[i] != v->dmr.own_id) {
			// A member held for approval (key expiry, otar.md 46) isn't sent the key: shown so
			rk_sim.state[rk_sim.n] = (net_sim.flags[i] & UI_NET_M_HELD) ? UI_RK_HELD : UI_RK_WAIT;
			rk_sim.ids[rk_sim.n++] = net_sim.ids[i];
		}
	radio_req_otar(RADIO_OTAR_NEXT, 2u | ((uint32_t)(rk_sim.changeover != 0 ? mins : 0u) << 8));
	return UI_NET_OK;
}
uint8_t ui_svc_net_change_over(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (!v->otar.has_next)
		return UI_NET_NO_NEXT;
	if (v->dmr.target_private || v->dmr.target_id == 0)
		return UI_NET_NO_TG;
	radio_req_otar(RADIO_OTAR_NOW, 0);
	rk_sim.on = false;
	return UI_NET_OK;
}
// Move the change and Cancel the change (otar.md 7.9): every member waiting again
uint8_t ui_svc_net_move(const radio_view_t *v, uint16_t mins)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (!rk_sim.on || rk_sim.cancel || !v->otar.has_next)
		return UI_NET_NO_NEXT;
	if (mins != 0 && !v->otar.clock_ok)
		return UI_NET_NO_CLOCK;
	rk_sim.changeover = mins != 0 ? v->otar.now_min + mins : 0;
	radio_req_otar(RADIO_OTAR_NEXT, 2u | ((uint32_t)mins << 8));
	memset(rk_sim.state, UI_RK_WAIT, sizeof rk_sim.state);
	return UI_NET_OK;
}
uint8_t ui_svc_net_cancel_change(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (!rk_sim.on || rk_sim.cancel || !v->otar.has_next)
		return UI_NET_NO_NEXT;
	rk_sim.cancel = true;
	radio_req_otar(RADIO_OTAR_CLEAR_NEXT, 0);
	memset(rk_sim.state, UI_RK_WAIT, sizeof rk_sim.state);
	return UI_NET_OK;
}
void ui_svc_net_rekey_view(ui_rekey_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (!rk_sim.on)
		return;
	r->on = true;
	r->cancel = rk_sim.cancel;
	r->kid = 2;
	r->members = rk_sim.n;
	r->changeover = rk_sim.changeover;
	for (uint8_t i = 0; i < rk_sim.n; i++)
		r->done = (uint8_t)(r->done + (rk_sim.state[i] == UI_RK_OK));
}
bool ui_svc_net_rekey_member(uint16_t i, uint32_t *id, uint8_t *state, uint8_t *tries)
{
	if (!rk_sim.on || i >= rk_sim.n)
		return false;
	*id = rk_sim.ids[i];
	*state = rk_sim.state[i];
	*tries = 1;
	return true;
}
// Send the roster: on at once, nothing sent (the simulator has no air)
void ui_svc_net_member_added(uint32_t id) { (void)id; }
uint8_t ui_svc_net_roster_send(uint32_t only)
{
	(void)only;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (rk_sim.on)
		return UI_NET_BUSY;
	memset(&ros_sim, 0, sizeof ros_sim);
	ros_sim.on = true;
	return UI_NET_OK;
}
void ui_svc_net_roster_view(ui_roster_view_t *r) { *r = ros_sim; }
// Net channel: net control 1 makes the channel on view the net's, the run on at once (the simulator has no air)
// Zones over the air (otar.md 47): a net control's run, a member's send; nothing goes on the air here
uint8_t ui_svc_net_zone_send(const radio_view_t *v, uint16_t zone, uint32_t id, uint8_t *total)
{
	(void)id;
	*total = 0;
	if (!net_sim.in)
		return UI_NET_NO_MEMBER;
	if (v->ch.mode != RADIO_MODE_DMR)
		return UI_NET_NOT_DMR;
	if (zone >= codeplug_zone_count())
		return UI_NET_NOT_AES;
	if (net_sim.rank != 0)
		net_sim.zone_run = true;
	*total = 1;
	return UI_NET_OK;
}
bool ui_svc_net_zone_sending(void) { return net_sim.zone_run; }
void ui_svc_net_zone_view(ui_nz_view_t *r)
{
	memset(r, 0, sizeof *r);
	r->on = net_sim.zone_run;
	if (r->on) {
		strcpy(r->name, "OPS");
		r->total = 3;
		r->done = r->got = 1;
	}
}

uint8_t ui_svc_net_set_channel(const radio_view_t *v)
{
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	if (v->ch.mode != RADIO_MODE_DMR)
		return UI_NET_NOT_DMR;
	if (rk_sim.on || ros_sim.on)
		return UI_NET_BUSY;
	memset(&net_sim.chan, 0, sizeof net_sim.chan);
	net_sim.chan.rx_hz = v->ch.rx_hz;
	net_sim.chan.tx_hz = v->ch.tx_hz;
	size_t n = strlen(v->ch.name);
	memcpy(net_sim.chan.name, v->ch.name, n < OTAR_CHAN_NAME ? n : OTAR_CHAN_NAME);
	net_sim.away = false;
	memset(&ros_sim, 0, sizeof ros_sim);
	ros_sim.on = true;
	ros_sim.chan_only = true;
	return UI_NET_OK;
}

// Move the net (otar.md 7.13): net control 1 sends the net to an AES channel on the keys it manages, the run on at once
uint8_t ui_svc_net_move_net(const radio_view_t *v, uint16_t num)
{
	static channel_t c;
	if (!net_sim.in || net_sim.rank == 0)
		return UI_NET_NOT_NC;
	if (net_sim.rank != 1)
		return UI_NET_NOT_FIRST;
	if (!v->otar.on)
		return UI_NET_NOT_MANAGED;
	if (!codeplug_channel(num, &c) || c.kind != CODEPLUG_KIND_DMR_AES || c.system != v->otar.system || c.aes_ref == 0)
		return UI_NET_NOT_AES;
	if (rk_sim.on || ros_sim.on)
		return UI_NET_BUSY;
	memset(&net_sim.chan, 0, sizeof net_sim.chan);
	net_sim.chan.rx_hz = c.rx_hz;
	net_sim.chan.tx_hz = c.tx_hz;
	net_sim.chan.cc_ts = (uint8_t)((c.color_code & 0x0Fu) | (c.timeslot == 2u ? OTAR_CHAN_TS2 : 0u));
	size_t n = strlen(c.name);
	memcpy(net_sim.chan.name, c.name, n < OTAR_CHAN_NAME ? n : OTAR_CHAN_NAME);
	memset(&ros_sim, 0, sizeof ros_sim);
	ros_sim.on = true;
	ros_sim.chan_only = true;
	ros_sim.move = true;
	return UI_NET_OK;
}

static bool rk_sim_token(const char *arg)
{
	if (!rk_sim.on)
		return false;
	for (uint8_t i = 0; i < rk_sim.n; i++) {
		if (rk_sim.state[i] == UI_RK_WAIT) {
			rk_sim.state[i] = strcmp(arg, "ack") == 0 ? UI_RK_OK : strcmp(arg, "refuse") == 0 ? UI_RK_REFUSED : UI_RK_FAIL;
			changed();
			return true;
		}
	}
	return false;
}

bool ui_svc_net_tick(const radio_view_t *v, uint32_t now)
{
	(void)v;
	(void)now;
	if (!net_sim.starting)
		return false;
	int n = presses >= net_sim.seen ? presses - net_sim.seen : presses;	// the flow's count may start over
	net_sim.seen = presses;
	if (net_sim.left > 0)
		net_sim.left = (uint8_t)(n >= net_sim.left ? 1 : net_sim.left - n);	// the last one: net:full
	if (net_sim.left == 0) {
		net_sim.starting = false;
		net_sim.in = true;
		net_sim.has_key = true;
		net_sim.id = 0x1A2B;
		net_sim.rank = 1;
		net_sim.share = true;	// Share location on at each start or join, as on the radio
		net_sim_chan();
	}
	return true;
}
#endif

uint8_t ui_svc_kf_start(int32_t key, uint32_t own, uint32_t dst, bool low)
{
	if (own == 0)
		return UI_KF_NO_ID;
	bool rx = key == -1 || key == UI_KF_JOIN;
	if (!rx && (dst == 0 || dst > CODEPLUG_DMR_ID_MAX || dst == own))
		return UI_KF_BAD_PEER;
#if CONFIG_OTAR
	if (key == UI_KF_ADD && (!net_sim.in || net_sim.rank == 0))
		return UI_KF_NOT_NC;
#endif
	memset(&kf_sim, 0, sizeof kf_sim);
	kf_sim.on = true;
	kf_sim.low = low;
	kf_sim.key = key;
	kf_sim.dst = dst;
	kf_sim.v.role = rx;
	kf_sim.v.own_id = own;
	kf_sim.v.peer_id = rx ? 0 : dst;
	kf_sim.v.presses = KF_SIM_PRESSES;
	kf_sim.seen = presses;
	if (low)
		radio_req_tx_low(true);
	return UI_KF_OK;
}

bool ui_svc_kf_view(ui_kf_view_t *out)
{
	memset(out, 0, sizeof *out);
	if (!kf_sim.on)
		return false;
	*out = kf_sim.v;
	return true;
}

static void kf_sim_over(void)
{
	if (kf_sim.low)
		radio_req_tx_low(false);
	kf_sim.low = false;
}

static void kf_sim_fail(uint8_t why, bool by_peer)
{
	kf_sim.v.state = KF_ST_FAILED;
	kf_sim.v.why = why;
	kf_sim.v.by_peer = by_peer;
	kf_sim_over();
}

void ui_svc_kf_confirm(bool same)
{
	if (!kf_sim.on || kf_sim.v.state != KF_ST_COMPARE)
		return;
	if (!same)
		kf_sim_fail(KF_WHY_MISMATCH, false);
	else
		kf_sim.v.state = kf_sim.v.role ? KF_ST_SENT_READY : KF_ST_WAIT_READY;
}

void ui_svc_kf_end(void)
{
	if (!kf_sim.on)
		return;
	kf_sim_over();
	memset(&kf_sim, 0, sizeof kf_sim);
}

bool ui_svc_kf_tick(const radio_view_t *v, uint32_t now)
{
	(void)v;
	(void)now;
	if (!kf_sim.on)
		return false;
	uint8_t was = kf_sim.v.presses;
	int n = presses >= kf_sim.seen ? presses - kf_sim.seen : presses;	// the flow's count may start over
	kf_sim.seen = presses;
	if (kf_sim.v.state == KF_ST_IDLE && kf_sim.v.presses > 0) {
		kf_sim.v.presses = (uint8_t)(n >= kf_sim.v.presses ? 0 : kf_sim.v.presses - n);
		if (kf_sim.v.presses == 0)
			kf_sim.v.state = kf_sim.v.role ? KF_ST_LISTEN : KF_ST_SENT_COMMIT;
		return true;
	}
	return was != kf_sim.v.presses;
}

static bool kf_sim_token(const char *arg)
{
	ui_kf_view_t *k = &kf_sim.v;
	if (strcmp(arg, "rpt") == 0) {
		view.ch.tx_hz = view.ch.rx_hz + 5000000u;
		changed();
		return true;
	}
	if (!kf_sim.on)
		return false;
	if (strcmp(arg, "full") == 0) {
		k->presses = 0;
		if (k->state == KF_ST_IDLE)
			k->state = k->role ? KF_ST_LISTEN : KF_ST_SENT_COMMIT;
	} else if (strcmp(arg, "abort") == 0) {
		kf_sim_fail(KF_WHY_CANCELED, true);
	} else if (strcmp(arg, "fail") == 0) {
		kf_sim_fail(KF_WHY_TIMEOUT, false);
	} else if (strcmp(arg, "peer") == 0) {
		static const uint8_t kcv[3] = { 0x95, 0x07, 0xA7 };
		switch (k->state) {
		case KF_ST_LISTEN:
			k->peer_id = KF_SIM_PEER;
			/* fall through */
		case KF_ST_SENT_COMMIT:
			k->state = KF_ST_COMPARE;
			k->code = KF_SIM_CODE;
			break;
		case KF_ST_SENT_READY:
		case KF_ST_WAIT_READY:
			k->state = KF_ST_DONE;
			k->result = KF_STORED;
			k->kcv_ok = true;
			memcpy(k->kcv, kcv, sizeof k->kcv);
#if CONFIG_OTAR
			if (kf_sim.key == UI_KF_JOIN) {
				net_sim.in = true;
				net_sim.has_key = true;
				net_sim.id = 0x1A2B;
				net_sim.rank = 0;
				net_sim.share = true;
				net_sim_chan();
				net_sim.n = 0;
				net_sim_add(KF_SIM_PEER, 1);
				net_sim_add(k->own_id, 0);
			} else if (kf_sim.key == UI_KF_ADD) {
				net_sim_add(kf_sim.dst, 0);
			}
#endif
			kf_sim_over();
			break;
		default:
			return false;
		}
	} else {
		return false;
	}
	changed();	// the screen draws the step
	return true;
}
#endif
#if CONFIG_GROUP_KEY_FILL
// ---------------- group key fill (ui_svc_groupkey.c): a believable session ----------------
// The channel is an AES one only after the gk:aes token. The other radios come from tokens: gk:got (a key from
// 4670502, key ID 5, arrives while listening), gk:copy (the sender's next copy goes on air), gk:fail (a copy fails),
// gk:timeout (the receive window runs out). gksaved = the key ID the last save stored under, 0 none. Generate a key
// shows its key at once, check 3C1A7E, to be saved as key 3; key 5 is the one already stored there
static struct {
	bool on;
	ui_gk_view_t v;
	uint32_t saved;		// the key ID saved + 1
} gk_sim;

// Privacy > Generate a key (group-key-fill.md 8.2): its key shown at once, check 5D2E91, to be saved as key 1 (5 is
// taken, as on the channel's); saved, it is the third stored key (kg_sim, ui_sim_keys.h) in system 4 when none was
// picked (the one the save makes)
static const struct { uint8_t type, alg; } kg_kinds[UI_KG_COUNT] = {
	[UI_KG_CHANNEL] = { CODEPLUG_SYSTYPE_DMR_AES, 0x25 }, [UI_KG_AES256] = { CODEPLUG_SYSTYPE_DMR_AES, 0x25 },
	[UI_KG_AES128] = { CODEPLUG_SYSTYPE_DMR_AES, 0x24 }, [UI_KG_ARC4] = { CODEPLUG_SYSTYPE_DMR_AES, 0x21 },
	[UI_KG_MOTO_BP] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 1 }, [UI_KG_ANY_BP] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 2 },
	[UI_KG_KW_SCR] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 3 }, [UI_KG_P25_AES] = { CODEPLUG_SYSTYPE_P25, 0x84 },
	[UI_KG_P25_ADP] = { CODEPLUG_SYSTYPE_P25, 0xAA },
};
static uint8_t kg_sim_system;

uint8_t ui_svc_gk_start(int32_t key, const radio_view_t *v)
{
	// Generate on a stored plain DMR channel: the save makes it an AES channel on a new system (group-key-fill.md 8.1)
	bool new_chan = key == UI_GK_GENERATE && v->ch.mode == RADIO_MODE_DMR && v->ch.kind == CODEPLUG_KIND_NONE &&
			!v->vfo && v->channel_number != 0;
	if (!new_chan && (v->ch.mode != RADIO_MODE_DMR || v->ch.kind != CODEPLUG_KIND_DMR_AES || v->ch.aes_ref == 0))
		return key == UI_GK_GENERATE ? UI_GK_WHY_GEN_CHANNEL : UI_GK_WHY_CHANNEL;
	if (key == UI_GK_GENERATE) {
		static const uint8_t gkcv[3] = { 0x3C, 0x1A, 0x7E };
		memset(&gk_sim.v, 0, sizeof gk_sim.v);
		gk_sim.on = true;
		gk_sim.v.gen = true;
		gk_sim.v.new_chan = new_chan;
		gk_sim.v.state = UI_GK_GOT;
		gk_sim.v.key_id = gk_sim.v.save_id = new_chan ? UI_AES_NEW_ID : 3;
		gk_sim.v.kcv_ok = true;
		memcpy(gk_sim.v.kcv, gkcv, sizeof gkcv);
		return UI_GK_WHY_NONE;
	}
	if (key >= 0 && (v->dmr.target_private || v->dmr.target_id == 0))
		return UI_GK_WHY_TARGET;
	if (v->dmr.own_id == 0)
		return UI_GK_WHY_NO_ID;
	static const uint8_t kcv[3] = { 0x95, 0x07, 0xA7 };
	memset(&gk_sim.v, 0, sizeof gk_sim.v);
	gk_sim.on = true;
	gk_sim.v.send = key >= 0;
	if (key >= 0) {
		gk_sim.v.state = UI_GK_SENDING;
		gk_sim.v.tg = v->dmr.target_id;
		gk_sim.v.key_id = 7;
		gk_sim.v.kcv_ok = true;
		memcpy(gk_sim.v.kcv, kcv, sizeof kcv);
	} else {
		gk_sim.v.state = UI_GK_LISTEN;
		gk_sim.v.left_s = 30u * 60u;
	}
	return UI_GK_WHY_NONE;
}

bool ui_svc_gk_view(ui_gk_view_t *out)
{
	memset(out, 0, sizeof *out);
	if (!gk_sim.on)
		return false;
	*out = gk_sim.v;
	return true;
}

void ui_svc_gk_save_id(uint8_t id)
{
	if (gk_sim.on && gk_sim.v.state == UI_GK_GOT) {
		gk_sim.v.save_id = id;
		gk_sim.v.replaces = gk_sim.v.gen && id == 5;
	}
}

void ui_svc_gk_save(void)
{
	if (!gk_sim.on || gk_sim.v.state != UI_GK_GOT)
		return;
	gk_sim.v.state = UI_GK_SAVED;
	gk_sim.saved = gk_sim.v.save_id + 1u;
	if (gk_sim.v.kind != UI_KG_CHANNEL) {
		kg_sim.saved = true;
		kg_sim.type = kg_kinds[gk_sim.v.kind].type;
		kg_sim.alg = kg_kinds[gk_sim.v.kind].alg;
		kg_sim.system = kg_sim_system;
		kg_sim.key_id = gk_sim.v.save_id;
		gk_sim.v.record = 2;
	}
}

void ui_svc_gk_drop(void)
{
	if (!gk_sim.on || gk_sim.v.state != UI_GK_GOT || gk_sim.v.gen)
		return;
	gk_sim.v.state = UI_GK_LISTEN;
	gk_sim.v.kcv_ok = false;
}

void ui_svc_gk_end(void)
{
	memset(&gk_sim.v, 0, sizeof gk_sim.v);
	gk_sim.on = false;
}

bool ui_svc_gk_tick(const radio_view_t *v, uint32_t now)
{
	(void)v;
	(void)now;
	return false;
}

void ui_svc_gk_zeroize(void) {}


bool ui_svc_kg_built(uint8_t kind)
{
	return kind != UI_KG_CHANNEL && kind < UI_KG_COUNT &&
	       (kg_kinds[kind].type != CODEPLUG_SYSTYPE_DMR_KW_SCR || CONFIG_DMR_CHAN_PRIVACY) &&
	       (kg_kinds[kind].type != CODEPLUG_SYSTYPE_P25 || CONFIG_P25);
}

uint8_t ui_svc_kg_systype(uint8_t kind) { return kind < UI_KG_COUNT ? kg_kinds[kind].type : 0; }

uint8_t ui_svc_gk_gen(uint8_t kind, uint8_t system)
{
	static const uint8_t kcv[3] = { 0x5D, 0x2E, 0x91 };
	if (gk_sim.on)
		return UI_GK_WHY_BUSY;
	if (!ui_svc_kg_built(kind) || (system == CODEPLUG_SYSTEM_NONE && kg_kinds[kind].type == CODEPLUG_SYSTYPE_P25))
		return UI_GK_WHY_KEY;
	memset(&gk_sim.v, 0, sizeof gk_sim.v);
	gk_sim.on = true;
	gk_sim.v.gen = true;
	gk_sim.v.kind = kind;
	gk_sim.v.state = UI_GK_GOT;
	gk_sim.v.key_id = gk_sim.v.save_id = 1;
	gk_sim.v.kcv_ok = true;
	memcpy(gk_sim.v.kcv, kcv, sizeof kcv);
	kg_sim_system = system == CODEPLUG_SYSTEM_NONE ? 4 : system;
	return UI_GK_WHY_NONE;
}

static bool gk_sim_token(const char *arg)
{
	ui_gk_view_t *g = &gk_sim.v;
	if (strcmp(arg, "aes") == 0) {
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		view.ch.aes_ref = 2;
		changed();
		return true;
	}
	if (!gk_sim.on)
		return false;
	if (strcmp(arg, "got") == 0 && g->state == UI_GK_LISTEN) {
		static const uint8_t kcv[3] = { 0x95, 0x07, 0xA7 };
		g->state = UI_GK_GOT;
		g->sender = 4670502u;
		g->key_id = 5;
		g->save_id = 5;
		g->kcv_ok = true;
		memcpy(g->kcv, kcv, sizeof kcv);
	} else if (strcmp(arg, "copy") == 0 && g->state == UI_GK_SENDING) {
		if (++g->copies >= 4)
			g->state = UI_GK_SENT;
	} else if (strcmp(arg, "fail") == 0 && g->state == UI_GK_SENDING) {
		g->state = UI_GK_FAILED;
		g->why = UI_GK_WHY_SEND;
	} else if (strcmp(arg, "timeout") == 0 && g->state == UI_GK_LISTEN) {
		g->state = UI_GK_FAILED;
		g->why = UI_GK_WHY_TIMEOUT;
	} else {
		return false;
	}
	changed();
	return true;
}
#endif
