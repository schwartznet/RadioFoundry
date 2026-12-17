// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The ui_svc.h calls for Net keys (docs/spec/otar.md 8): what the screen checks in the codeplug before it asks the
// radio task for a change
#include "config.h"

#if CONFIG_OTAR
#include <string.h>
#include <stddef.h>
#include "ui_svc.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "dmr/dmrAes.h"
#include "otar/otar_api.h"
#include "otar/otar_crypto.h"
#include "otar/otar_keys.h"
#include "otar/otar_msg.h"
#include "otar/otar_net.h"
#include "dmr/call/dmr_lc.h"
#include "radio/radio.h"
#include "radio/scan.h"
#include "radio/silence.h"
#include "input/input.h"	// input_inject_ptt: remote listen (otar.md 55)
#if CONFIG_POSITION
#include "position/position.h"
#endif
#include "support/kcv.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "support/entropy.h"
#include "support/hkdf.h"
#include "support/utc_clock.h"
#include "hal_time.h"
#include "FreeRTOS.h"
#if CONFIG_ZEROIZE
#include "task.h"
#include "zeroize/zeroize.h"
#endif

#if CONFIG_ZONE_SHARE
// Zones over the air (otar.md 47): ui_svc_otar_zone.c, included at the end of this file
static bool nz_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air);
static bool nz_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now);
static void nz_hello(uint32_t id, uint32_t now);
static bool nz_rx(const radio_view_t *v, const otar_net_t *n, uint32_t now);
static bool nz_busy(void);
static void nz_forget(void);
static void nz_left(void);
static void nz_stop(void);
static void nz_reap(void);
#endif
static void iw_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now);	// intruder alert (otar.md 49)
static void nl_add(uint8_t kind, uint32_t id, uint16_t arg);	// net log (otar.md 50)
static void nl_tick(const radio_view_t *v, uint32_t now);
static uint8_t tp_gate(const radio_view_t *v, uint8_t action, uint32_t target);	// two-person rule (otar.md 51)
static void stun_set(bool on);	// stun (otar.md 52)
static bool stun_bit(void);
static void stun_tick(void);
static bool trk_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air);	// tracking (otar.md 53)
static void on_track(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
		     uint32_t now);
static void trk_position(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
			 uint32_t now);
static void trk_hello(uint32_t id, uint32_t now);
static void trk_forget(void);
static void on_fence(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
		     uint32_t now);	// the area (otar.md 53.1)
static void fen_look(const radio_view_t *v, uint32_t now);
static bool em_step(const radio_view_t *v, const otar_net_t *n, uint32_t now);	// secure emergency (otar.md 54)
static bool em_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now);
static void on_emergency(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
			 uint32_t now);
static bool ls_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air);	// remote listen (otar.md 55)
static bool kp_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air);	// key pair rotation (56)
static bool kp_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now);
static void on_keypair(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
		       uint32_t now);
static bool net_busy(void);
static bool kp_wants(void);
static bool ls_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now);
static void on_listen(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
		      uint32_t now);
static struct {
	bool due;		// a stun answered, applied with the silence once its ACK has gone (on_silence)
	bool boot;		// the settings looked at since the start (stun_tick)
} stn;
static bool tp_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool air);
static bool tp_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now);
static void tp_on_consent(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
			  uint32_t now);
// Get status (otar.md 57): ui_svc_otar_status.c, included at the end of this file
static void gs_track(const radio_view_t *v, uint32_t now);
static void gs_on_query(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
			uint32_t now);
static void gs_on_status(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n,
			 uint32_t now);
static bool gs_step(const radio_view_t *v, const otar_net_t *n, uint32_t now, bool go);
static bool gs_busy(void);
static bool gs_waits(uint32_t src);
static bool gs_waits_num(uint32_t src, uint32_t echo);
static void gs_oos(bool skipped, uint32_t now);
static void gs_send_failed(uint32_t now);
static void gs_reset(void);
static void gs_forget(uint32_t id);
// Fleet status (otar.md 59, ui_svc_otar_fleet.c)
static bool fl_step(const radio_view_t *v, uint32_t now);
static void fl_free(void);

bool ui_svc_aes_key_there(uint8_t system, uint8_t kid)
{
	uint8_t k[DMR_AES_KEY_BYTES];
	bool there = codeplug_traffic_key(system, DMR_AES_ALG_AES256, kid, k, sizeof k) == (int)sizeof k;
	dmrAesWipe(k, sizeof k);
	return there;
}

// Stored keys: a traffic key erased by hand (otar.md 39), its record only
static uint16_t erase_rec;
static void erase_rec_job(void *ctx)
{
	(void)ctx;
	if (erase_rec >= CODEPLUG_KEY_TRAFFIC && erase_rec < CODEPLUG_KEY_ZONE_TAG)
		(void)codeplug_kv_remove(erase_rec);
}

bool ui_svc_key_erase(uint16_t record)
{
	erase_rec = record;
	return storage_job_post(erase_rec_job, NULL);
}

#define SCRUB_TRIES	4u	// the settings ring's scrub after a Leave: tried at once, then 2 s, 10 s and 60 s later
_Static_assert(SCRUB_TRIES == 4u, "the waits between the tries are by the tries left (ui_svc_net_tick)");
#define SCRUB_OWED_MS	600000u	// ... and once more this often while it is still owed (OTAR_NET_SCRUB)

// ---- The Net screen (otar.md 5, 6) ----
static struct {
	bool fp_ok;
	uint8_t fp[3];
	uint8_t fp_of[8];		// the first octets of the private key the fingerprint is of
	bool starting;
	uint32_t own;
	// The roster's writes waiting for the housekeeping task (net_job: 1 put member, 2 clear)
	bool want_clear, want_put;
	// ... and the settings ring's scrub after a Leave or a revoke (net_job 3): the tries left, 0 none wanted
	uint8_t want_scrub;
	volatile uint8_t scrub_res;	// the job's scrub: 0 not run, 1 done, 2 busy (nothing touched), 3 failed
	uint32_t scrub_at;		// the next try not before this (ui_svc_net_tick)
	bool scrub_boot;		// a scrub owed from before the restart (OTAR_NET_SCRUB) was looked for
	uint8_t job;
	volatile bool job_running;
	volatile bool put_done, put_ok;	// the last put: done, and stored
	otar_member_t member;
	// ... and with it member's name (otar.md 45): name_put, the name stored too ("" its DMR ID)
	bool name_put;
	char name[OTAR_NAME_LEN + 1];
	// A page of the roster for the Members screen, kept until the codeplug changes or a second passes
	bool page_ok;
	uint8_t page_serial;
	uint32_t page_at;
	uint16_t page_first, page_n, page_total;
	otar_member_t page[6];
	bool chan_due;		// started or joined a net: the channel on view becomes the net's (otar.md 7.8)
	bool start_keygen;	// a net just started (start_now): the engine makes its first keyset (otar.md 6.1, engine_tick)
#if CONFIG_DMR
	// The net's names into the contact list (otar.md 62, net_job 5): a name stored (gal_new, set by the job), then
	// after GAL_SETTLE_MS with no other, on a quiet radio not on a check-in
	volatile bool gal_new;
	bool gal_due;
	uint32_t gal_at, gal_own;
#endif
} net;

#define GAL_SETTLE_MS	15000u	// the names of a run or a join come 1.7 s apart: the contacts written once, after

// ---- The net's policy and its PIN (otar.md 58) ----
// The codeplug record (otar_net.h) as of the codeplug's serial, read again when the codeplug changed and no change of
// this radio's own waits to be written (a write of the roster changes the serial too, and the record read then would
// be the one before the change)
static struct {
	bool ok;
	uint8_t serial;
	bool rec;			// the record is there (or a change of this radio's own waits): a net with a policy
	otar_policy_t p;
	bool want_put;			// a change waits for its storage job (net_job 4)
	otar_policy_t job;		// ... the copy the job writes (the UI task may change p meanwhile)
	volatile bool put_failed;	// the last write failed: tried again
	uint32_t last_wrong_ms;		// the last wrong PIN's uptime: after a restart the wait counts from the start
	bool run_due;			// a change for the net, sent once no other run goes on
} pol;

static const otar_policy_t *pol_cur(void)
{
	uint8_t s = codeplug_kv_serial();
	if (!pol.want_put && !(net.job_running && net.job == 4u) && (!pol.ok || pol.serial != s)) {
		pol.rec = otar_policy_get(&pol.p);
		pol.serial = s;
		pol.ok = true;
	}
	return &pol.p;
}

// p is this radio's policy from now, written by the housekeeping task
static void pol_store(const otar_policy_t *p)
{
	pol.p = *p;
	pol.ok = true;
	pol.rec = true;
	pol.want_put = true;
}

// A net left, started or joined: the default and no PIN (the record goes with the roster, otar_roster_clear)
static void pol_reset(void)
{
	crypto_wipe(&pol.p, sizeof pol.p);
	otar_policy_default(&pol.p);
	pol.ok = true;
	pol.rec = false;
	pol.serial = codeplug_kv_serial();
	pol.want_put = false;
	pol.run_due = false;
	pol.last_wrong_ms = 0;
}

// In a net and not removed: the net decides this radio's three permissions, by its policy (otar.md 40.1, 58.2)
static bool in_net_decides(void)
{
	return (SETTINGS_FIELD(otar_net.flags) & (OTAR_NET_IN | OTAR_NET_REMOVED)) == OTAR_NET_IN;
}

// Whether a net control may zeroize or sanitize this radio, ask where it is, turn its radio silence on or off: the
// net's policy in a net, else the user's own switch
static bool may_zeroize(void)
{
	return in_net_decides() ? !(pol_cur()->flags & OTAR_POL_NO_ZEROIZE) : SETTINGS_FIELD(otar_wipe) == 1u;
}

static bool may_locate(void)
{
	return in_net_decides() ? !(pol_cur()->flags & OTAR_POL_NO_LOCATE) : SETTINGS_FIELD(otar_loc_off) == 0u;
}

static bool may_silence(void)
{
	return in_net_decides() ? !(pol_cur()->flags & OTAR_POL_NO_SILENCE) :
	       (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_OFF) == 0u;
}

// Stun (otar.md 52): the net's Remote stun (65.5); a radio not in a net keeps its Remote silence's answer, as before
static bool may_stun(void)
{
	return in_net_decides() ? !(pol_cur()->flags & OTAR_POL_NO_STUN) : may_silence();
}

// ---- The net's channel (otar.md 7.8) ----
// The channel on view as a net channel: false off DMR (then *c is none)
static bool chan_of(const radio_view_t *v, otar_chan_t *c)
{
	memset(c, 0, sizeof *c);
	if (v->ch.mode != RADIO_MODE_DMR || v->ch.rx_hz == 0)
		return false;
	c->rx_hz = v->ch.rx_hz;
	c->tx_hz = v->ch.tx_hz;
	c->cc_ts = (uint8_t)((v->ch.color_code & 0x0Fu) | (v->ch.timeslot == 2u ? OTAR_CHAN_TS2 : 0u));
	size_t n = strlen(v->ch.name);
	memcpy(c->name, v->ch.name, n < OTAR_CHAN_NAME ? n : OTAR_CHAN_NAME);
	return true;
}

static void chan_get(otar_chan_t *c)
{
	settings_t *st = settings_begin();
	*c = st->otar_chan;
	settings_end(0);
}

static void chan_put(const otar_chan_t *c, uint32_t now)
{
	settings_t *st = settings_begin();
	st->otar_chan = *c;
	settings_end(now);	// saved only when it changed
}

bool ui_svc_net_on_chan(const radio_view_t *v)
{
	otar_chan_t c, here;
	chan_get(&c);
	return c.rx_hz == 0 ||
	       (chan_of(v, &here) && here.rx_hz == c.rx_hz && here.tx_hz == c.tx_hz && here.cc_ts == c.cc_ts);
}

static void net_read(otar_net_t *n)
{
	settings_t *st = settings_begin();
	*n = st->otar_net;
	settings_end(0);
}

static const uint8_t zero[X25519_LEN];	// no key: a private key never made, a TEK or a pair key wiped
_Static_assert(X25519_LEN == OTAR_KEY_LEN, "one all-zero block for both");

static bool has_key(const otar_net_t *n)
{
	return !crypto_equal(n->priv, zero, X25519_LEN);
}

// X25519's workspace (640 bytes), reserved rather than from the heap: a net control's check of a member's ACK needs it,
// and a heap short of one such block would drop the ACK silently, the member showing "no answer" (suspected on the
// bench, 2026-11-27, gone after a restart). Only the UI task uses it, one call at a time; x25519 wipes it before return
static x25519_ws_t x_ws;

// The fingerprint of this radio's public key, worked out once per key (X25519 takes a moment)
static void fingerprint(const otar_net_t *n)
{
	if (net.fp_ok && memcmp(net.fp_of, n->priv, sizeof net.fp_of) == 0)
		return;
	uint8_t pub[X25519_LEN];
	x25519_public(pub, n->priv, &x_ws);
	otar_fingerprint(pub, net.fp);
	memcpy(net.fp_of, n->priv, sizeof net.fp_of);
	net.fp_ok = true;
}

static void eng_view(ui_net_view_t *v);
static uint32_t authority(void);
static uint32_t authority_rank(uint8_t *rank);
static bool xp_held(uint32_t id);	// key expiry (otar.md 46; ui_svc_otar_xp.h)
static bool take_msgnum(uint32_t src, uint32_t msgnum, uint32_t now);

void ui_svc_net_view(ui_net_view_t *v)
{
	otar_net_t n;
	memset(v, 0, sizeof *v);
	net_read(&n);
	v->in_net = (n.flags & OTAR_NET_IN) != 0;
	v->net_id = n.net_id;
	v->rank = n.rank;
	v->has_key = has_key(&n);
	if (v->has_key) {
		fingerprint(&n);
		memcpy(v->fp, net.fp, 3);
	}
	v->starting = net.starting;
	unsigned bits = entropy_bits();
	v->presses = net.starting && bits < ENTROPY_FULL ?
		(uint8_t)((ENTROPY_FULL - bits + ENTROPY_KEY_BITS - 1u) / ENTROPY_KEY_BITS) : 0;
	v->remote_wipe = may_zeroize();		// in a net, its policy's (otar.md 58.2)
	v->share_location = may_locate();
	v->remote_silence = may_silence();
	v->remote_stun = may_stun();
	v->silenced_by_nc = radio_silent() && (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_BY_NC) != 0u;
	v->removed = (n.flags & OTAR_NET_REMOVED) != 0;
	if (v->in_net)
		chan_get(&v->chan);
	// The authority (Wipe the net is its alone, otar.md 40): the best-ranked net control left is of this radio's rank
	uint8_t arank = 0;
	uint32_t aid = v->in_net && v->rank != 0 ? authority_rank(&arank) : 0u;
	v->senior = aid != 0 && arank == v->rank;
	eng_view(v);
	crypto_wipe(&n, sizeof n);
}

void ui_svc_net_start(uint32_t own)
{
	if (own == 0 || own > CODEPLUG_DMR_ID_MAX)
		return;
	net.starting = true;
	net.own = own;
}

void ui_svc_net_cancel_start(void)
{
	net.starting = false;
}

static void otar_seen_clear(settings_t *st);
static bool key_kcv(uint8_t system, uint8_t kid, uint8_t kcv[KCV_LEN]);
static void eng_scrub(void);

static void left_notice(const radio_view_t *v);
static bool pair_fresh(uint32_t id);
static bool pair_get(uint32_t own, uint32_t id, uint16_t net_id);
static bool nc_ok(uint32_t id, otar_member_t *nc);
typedef int (*msg_build_fn)(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m);
static void msg_out(uint32_t own, uint32_t to, const uint8_t *kmac, msg_build_fn build, const otar_msg_t *m);

void ui_svc_net_leave(const radio_view_t *v)
{
	trk_forget();	// no more positions (53)
	nl_add(UI_NL_LEFT, 0, SETTINGS_FIELD(otar_net.net_id));
	left_notice(v);
	eng_scrub();	// what the engine and the Net screen keep in RAM of the key pair and the net's keys
	settings_t *st = settings_begin();
	st->otar_net.net_id = 0;
	st->otar_net.rank = 0;
	// The scrub of the key pair's older copies is owed from this save on, until it is done (36): a power cut before
	// it ran left them in the ring with nothing to run it again
	st->otar_net.flags = OTAR_NET_SCRUB;
	// The key pair goes with the net: the next join or start makes a new one, so no message recorded in this net
	// checks under the next one's pair keys, and the message numbers can start again (otar.md 7.6)
	crypto_wipe(st->otar_net.priv, sizeof st->otar_net.priv);
	otar_seen_clear(st);
	memset(&st->otar_chan, 0, sizeof st->otar_chan);	// the net's channel goes with the net (7.8)
	settings_end(hal_millis());
	pol_reset();	// ... and its policy and PIN (58)
	// ... and its keys (39): key updates off, every key the keysets name and every key OTAR stored in the system
	// erased. Until 2026-11-29 the keysets stayed, and a key a rejoin or restore stopped naming stayed for good
	radio_req_otar(RADIO_OTAR_FORGET, 0);
	net.want_clear = true;
	net.want_scrub = SCRUB_TRIES;	// ... and the key pair's older copies in the settings ring (net_job)
	net.scrub_at = hal_millis();
	net.page_ok = false;
}

static void net_job(void *ctx)
{
	(void)ctx;
	if (net.job == 1) {
		// The entry, then its name: a write that changes nothing writes nothing (a name alone changed)
#if CONFIG_DMR
		// Named back to its DMR ID: the contact the net gave it goes first, while its old name says which (otar.md 62)
		if (net.name_put && net.name[0] == 0)
			(void)otar_name_contact_drop(net.member.id);
#endif
		net.put_ok = otar_roster_put(&net.member) && (!net.name_put || otar_name_put(net.member.id, net.name));
#if CONFIG_DMR
		if (net.name_put && net.name[0] != 0)
			net.gal_new = true;
#endif
		net.name_put = false;
		net.put_done = true;
	} else if (net.job == 2) {
#if CONFIG_DMR
		otar_names_contacts_drop();	// the contacts the net's names made go with them (otar.md 62)
#endif
		(void)otar_roster_clear();
#if CONFIG_ZONE_SHARE
		nz_forget();	// the zones owed go with the net (47.4)
#endif
	} else if (net.job == 3) {
		// The key pair zeroed in the live settings is still in the ring's older records. The ring alone is scrubbed
		// (settings_scrub_ring): the live settings saved into a freshly erased sector, then every other sector of
		// the ring erased, so a valid set is in force at every instant. Not the journal or the staging area, which a
		// codeplug being sent to the radio uses, and nothing under a detour's hold or while a codeplug write is
		// pending (busy: asked again, no try spent). A second or so on the housekeeping task. A failure is tried
		// again (net.want_scrub) and stays owed over a restart (OTAR_NET_SCRUB, otar.md 36). Until 2026-11-29 this
		// was the emergency wipe's scrub, journal and staging area too
#if CONFIG_ZEROIZE
		settings_scrub_t r = settings_scrub_ring();
		net.scrub_res = r == SETTINGS_SCRUB_DONE ? 1u : r == SETTINGS_SCRUB_BUSY ? 2u : 3u;
#else
		net.scrub_res = 1u;	// no scrub in this build (the scrub is the emergency wipe's)
#endif
	} else if (net.job == 4) {
		pol.put_failed = !otar_policy_put(&pol.job);	// the policy (otar.md 58.5)
		crypto_wipe(&pol.job, sizeof pol.job);
#if CONFIG_DMR
	} else if (net.job == 5) {
		(void)otar_names_contacts(net.gal_own);	// the net's names in the contact list (otar.md 62)
#endif
	}
	net.job = 0;
	net.job_running = false;
}

// The pool full: the key pair (when there is none), a net ID, rank 1, and this radio first in the roster
static void start_now(uint32_t now)
{
	uint8_t rnd[X25519_LEN + 2];
	entropy_take(rnd, sizeof rnd);
	settings_t *st = settings_begin();
	memcpy(st->otar_net.priv, rnd, X25519_LEN);	// a new key pair for each net (otar.md 7.6)
	uint16_t id = (uint16_t)((rnd[X25519_LEN] << 8) | rnd[X25519_LEN + 1]);
	st->otar_net.net_id = id != 0 ? id : 1u;
	nl_add(UI_NL_STARTED, 0, st->otar_net.net_id);
	st->otar_net.rank = 1;
	st->otar_net.flags = OTAR_NET_IN;
	st->otar_wipe = 1u;	// Remote wipe on in a net (otar.md 7.5): a backup net control may be wiped by net control 1
	st->otar_loc_off = 0u;	// ... and Share location (7.7)
	st->otar_sil &= (uint8_t)~SETTINGS_OSIL_OFF;	// ... and Remote silence (7.11)
	otar_seen_clear(st);
	otar_net_t n = st->otar_net;
	settings_end(now);
	crypto_wipe(rnd, sizeof rnd);
	pol_reset();	// a new net: the default policy, its PIN set next (otar.md 58.3)
	memset(&net.member, 0, sizeof net.member);
	net.member.id = net.own;
	net.member.rank = 1;
	x25519_public(net.member.pub, n.priv, &x_ws);
	net.want_clear = true;	// a roster from an earlier net goes first
	net.want_put = true;
	crypto_wipe(&n, sizeof n);
	net.starting = false;
	net.page_ok = false;
	net.chan_due = true;	// the net's channel: the one it was started on (7.8)
	net.start_keygen = true;	// otar.md 6.1: the engine makes the net's first keyset once set here (engine_tick)
}

static bool engine_tick(const radio_view_t *v, uint32_t now);
static void move_tick(const radio_view_t *v);

static bool pool_wanted(void);

// noinline: inlined into the UI's tick with the other services' ticks, their frames added up on the UI task's stack
// (the STM32 boards overran it)
// A net's data on a repeater's other slot (otar.md 60): the radio listens there while in the net, and sends the net's
// data there by its policy. Told on a change, and again every NS_AGAIN_MS (a request lost to a full queue)
#define NS_AGAIN_MS	10000u
static __attribute__((noinline)) void ns_tick(uint32_t now)
{
	static uint8_t sent = 0xFFu;
	static uint32_t at;
	uint8_t want = in_net_decides() ? (uint8_t)(RADIO_NET_SLOT_LISTEN |
				(ui_svc_net_dslot() ? RADIO_NET_SLOT_SEND : 0u)) : 0u;
	if (want == sent && now - at < NS_AGAIN_MS)
		return;
	sent = want;
	at = now;
	radio_req_otar(RADIO_OTAR_NET_SLOT, want);
}

__attribute__((noinline)) bool ui_svc_net_tick(const radio_view_t *v, uint32_t now)
{
	// A rekey's key or a new net's key pair waits for randomness: the receiver's noise (here, not deep in the run)
	if (pool_wanted())
		ui_svc_noise_want(now);
	bool changed = false;
	ns_tick(now);
	nl_tick(v, now);
	stun_tick();	// a stun kept over a restart (otar.md 52)	// net log (otar.md 50): a changeover seen, entries saved
	// A scrub owed from before a restart (OTAR_NET_SCRUB, saved with the zeroed key pair): taken up at the start,
	// whether or not the radio is in a net. Until 2026-11-29 it was owed in RAM alone, and a power cut during Leave
	// or after "Removed" left the old key pair in the ring's older records for good
	if (!net.scrub_boot) {
		net.scrub_boot = true;
		if (net.want_scrub == 0 && (SETTINGS_FIELD(otar_net.flags) & OTAR_NET_SCRUB)) {
			net.want_scrub = SCRUB_TRIES;
			net.scrub_at = now;
		}
#if CONFIG_DMR
		net.gal_due = true;	// ... and the contacts checked against the names once (a power cut before they were)
		net.gal_at = now;
#endif
	}
#if CONFIG_DMR
	if (net.gal_new) {
		net.gal_new = false;
		net.gal_due = true;
		net.gal_at = now;
	}
#endif
	// ... and stays owed while a try is wanted: a join or a new net started before the scrub ran writes the net's
	// flags anew (key fill, start_now)
	if (net.want_scrub != 0 && !(SETTINGS_FIELD(otar_net.flags) & OTAR_NET_SCRUB)) {
		settings_t *st = settings_begin();
		st->otar_net.flags |= OTAR_NET_SCRUB;
		settings_end(now);
	}
	if (net.chan_due) {	// started or joined: the channel it is on (none off DMR), until a net control says another
		net.chan_due = false;
		otar_chan_t c;
		(void)chan_of(v, &c);
		chan_put(&c, now);
		changed = true;
	}
	changed = engine_tick(v, now) || changed;
	move_tick(v);	// out of engine_tick: a channel made here writes the codeplug, deep (MD-380 stack)
	if (net.starting && entropy_bits() >= ENTROPY_FULL) {
		start_now(now);
		changed = true;
	}
	// The roster's writes, one storage job at a time: a clear first, then a put
	if (!net.job_running) {
		// ... and the scrub after a Leave or a revoke, before a new net's first entry
		// Done: no more. Busy (a hold, a codeplug write pending: nothing was touched): asked again 2 s on, the try
		// not spent. Failed: again after 2 s, 10 s, then 60 s: until 2026-11-29 the three tries went on three ticks
		// in a row, and a cause that lasted a second used them all
		uint8_t res = net.scrub_res;
		if (res != 0) {
			net.scrub_res = 0;
			if (res == 1u) {
				net.want_scrub = 0;
				settings_t *st = settings_begin();	// done: owed no more
				st->otar_net.flags &= (uint8_t)~OTAR_NET_SCRUB;
				settings_end(now);
			} else if (res == 2u) {
				net.want_scrub++;
				net.scrub_at = now + 2000u;
			} else {
				net.scrub_at = now + (net.want_scrub == 3u ? 2000u : net.want_scrub == 2u ? 10000u : 60000u);
				// The last try failed: it stays owed (OTAR_NET_SCRUB), and is tried once more every SCRUB_OWED_MS
				// and at the next start
				if (net.want_scrub == 0) {
					net.want_scrub = 1;
					net.scrub_at = now + SCRUB_OWED_MS;
				}
			}
		}
		bool scrub = net.want_scrub != 0 && (int32_t)(now - net.scrub_at) >= 0;
		if (pol.put_failed) {	// the policy's write failed: tried again
			pol.put_failed = false;
			pol.want_put = true;
		}
		uint8_t next = net.want_clear ? 2u : scrub ? 3u : net.want_put ? 1u : pol.want_put ? 4u : 0u;
#if CONFIG_DMR
		// Last, on a radio left alone: a contact write makes the radio task read the codeplug again
		if (next == 0 && net.gal_due && now - net.gal_at >= GAL_SETTLE_MS && !ui_svc_net_hopping(NULL) &&
		    v->state == RS_IDLE && in_net_decides() && v->dmr.own_id != 0) {
			net.gal_own = v->dmr.own_id;
			next = 5u;
		}
#endif
		if (next == 4u)
			pol.job = pol.p;
		if (next != 0) {
			net.job = next;
			net.job_running = true;
			if (!storage_job_post(net_job, NULL)) {
				net.job_running = false;	// another job runs: the next tick tries again
			} else if (next == 2u) {
				net.want_clear = false;
			} else if (next == 3u) {
				net.want_scrub--;	// a try gone; none left once the job says the scrub went (scrub_ok)
			} else if (next == 4u) {
				pol.want_put = false;
#if CONFIG_DMR
			} else if (next == 5u) {
				net.gal_due = false;
#endif
			} else {
				net.want_put = false;
			}
		}
	}
	return changed;
}

static bool page_fresh(void)
{
	return net.page_ok && net.page_serial == codeplug_kv_serial() && (uint32_t)(hal_millis() - net.page_at) < 1000u;
}

static void page_fill(uint16_t first)
{
	net.page_first = first;
	net.page_n = otar_roster_window(first, net.page, sizeof net.page / sizeof net.page[0], &net.page_total);
	net.page_serial = codeplug_kv_serial();
	net.page_at = hal_millis();
	net.page_ok = true;
}

uint16_t ui_svc_net_members(void)
{
	if (!page_fresh())
		page_fill(net.page_ok ? net.page_first : 0);
	return net.page_total;
}

bool ui_svc_net_member(uint16_t i, uint32_t *id, uint8_t *rank, uint8_t fp[3])
{
	const uint16_t size = sizeof net.page / sizeof net.page[0];
	if (!page_fresh() || i < net.page_first || i >= net.page_first + net.page_n)
		page_fill(i >= size / 2u ? (uint16_t)(i - size / 2u) : 0);
	if (i < net.page_first || i >= net.page_first + net.page_n)
		return false;
	const otar_member_t *m = &net.page[i - net.page_first];
	*id = m->id;
	*rank = m->rank;
	otar_fingerprint(m->pub, fp);
	return true;
}

uint8_t ui_svc_net_member_flags(uint16_t i)
{
	uint32_t id;
	uint8_t rank, fp[3];
	if (!ui_svc_net_member(i, &id, &rank, fp))
		return 0;
	// The roster's own bits the UI knows, by name: OTAR_M_DSLOT is bit 7 too, and until 2026-12-11 every member whose
	// HELLO said DSLOT showed "held" (found on the bench: the whole roster held, keys still going)
	uint8_t f = net.page[i - net.page_first].flags;
	return (uint8_t)(((f & OTAR_M_REVOKED) ? UI_NET_M_REVOKED : 0u) | ((f & OTAR_M_UNTOLD) ? UI_NET_M_UNTOLD : 0u) |
			 ((f & OTAR_M_LEFT) ? UI_NET_M_LEFT : 0u) |
			 (((f & OTAR_M_XP_MASK) >> OTAR_M_XP_SHIFT) << UI_NET_M_XP_SHIFT) | (xp_held(id) ? UI_NET_M_HELD : 0u));
}

// ======================= Rekeying (otar.md 7, 9; phase 3) =======================
// On the UI task: X25519 for a pair's keys takes a moment. One message out at a time (the transport's); a net
// control's run sends REKEY to each member in turn, waits for its ACK, and tries the ones that didn't answer again

#define ACK_WAIT_MS	20000u		// a member's ACK after its REKEY went
#define RETRY_MS	60000u		// a member that didn't answer is tried again after this at first (rk_retry)
#define HELLO_AFTER_MS	20000u		// a member says HELLO this long after start (and after joining)
#define CO_COPIES	3u		// CHANGEOVER copies to the talkgroup
#define CO_GAP_MS	2000u
#define GPS_IDS_N	16u		// members a net control remembers as GPS clocked: no TIME at a rekey (48.1)
#define KEYSET_STEP_MAX	8u	// a REKEY's keyset at most this far above the active one (7.1)
// Keysets this far apart by the way round (36) can't be one radio a few rekeys ahead of another: the one that looks
// ahead is 32,767 or more behind, past where the ring tells newer from older, and has to join again
#define KS_FAR		0x4000u
// a looks KS_FAR to half way round (32,767) ahead of b: in fact far behind. Keyset 1 is always behind (36), never far
static bool ks_far_ahead(uint16_t a, uint16_t b)
{
	if (a <= OTAR_KS_FIRST || b <= OTAR_KS_FIRST)
		return false;
	uint16_t d = otar_ks_ahead(a, b);
	return d >= KS_FAR && d <= 0x7FFFu;
}
#define HELLO_GAP_MS	2000u	// a net control works on at most one HELLO this often
#define CU_GAP_MS	120000u	// ... and answers one member's HELLO at most this often
#define HELLO_ANS_N	8u	// ... keeping the last members answered: at most this many answers per CU_GAP_MS
#define HELLO_REQ_MS	10000u	// a member's Request keys: not again within this of its last HELLO
#define CANCEL_RUN_MS	600000u	// a cancel run tries the members at least this long, and past the withdrawn changeover (7.9)
#define CANCEL_LATE_MIN	2u	// Cancel the change is refused this close (minutes) to a changeover by the clocks
#define CANCEL_RESUME_MS (25u * 3600000u)	// a cancel run taken up again after a restart: its changeover is not known
#define WD_WAIT_MS	2000u	// a member's WITHDRAW: its keyset seen gone before DROPPED is answered (else asked again)
#define WD_TRIES	3u
#define HELLO_ASKED_MAX	3u	// Request keys under radio silence: at most this many HELLOs (no answer comes under it)
#define AUTO_REQ_GAP_MS	180000u	// a member asks for keys by itself, on its net's voice it can't decrypt, at most this often
#define NEXT_SOON_MIN	2u	// ... and not on a call under its next key when its own clock changes it over this soon
#define HELLO_JIT_SLOTS	30u	// a HELLO sent by itself waits one of at most this many slots of HELLO_GAP_MS (hello_jit)
#define RC_TRIES	3u	// Check all members: a member that doesn't answer its INVENTORY is asked this many times
#define RC_NEXT_MS	8000u	// ... and after its active keyset's answer, its next keyset's is waited for this long
#define AWAY_SAY_MS	3000u	// a member off its net's channel this long is told so, once (a turn of the knob past it isn't)
#define AWAY_STALE_MS	10000u	// ... and off it this long, it asks for the key when it is back: it may have missed one
#define AWAY_HOLD_MS	300000u	// ... and its own HELLO waits for the net's channel at most this long, then goes from here
#define AUTO_REQ_MAX_MS	3600000u	// asking by itself: the gap doubles with each ask no key came of, up to this
#define KC_N		4u	// a net control keeps the MAC keys of the last members it worked them out for (nc_kmac)
#define KC_HELLO_N	2u	// ... and works out at most this many per HELLO_GAP_MS for HELLOs from members not kept
// eng.kc_n: bits 0-1 those worked out since kc_at; KC_N_BAD one of them was for an ID a HELLO failed its MAC under;
// KC_N_OK the one more a member whose last message checked may have; KC_N_NEW the last key asked for was worked out
#define KC_N_ALL	0x03u
#define KC_N_BAD	0x04u
#define KC_N_OK		0x08u
#define KC_N_NEW	0x80u
// A member's bit in eng.kc_ok and eng.kc_bad, by its DMR ID: 64 bits for a roster of OTAR_ROSTER_MAX, so two members
// may share one (they then share the mark, no more). Functions, not macros: the stack check reads a macro called
// with an argument as a call it can't follow
static inline uint8_t mark_bit(uint32_t id) { return (uint8_t)(1u << (id & 7u)); }
static inline unsigned mark_at(uint32_t id) { return (id >> 3) & 7u; }

typedef struct {
	uint32_t id;
	uint8_t state;		// UI_RK_*
	uint8_t tries;
	uint32_t due;		// when it is sent (again)
	uint32_t sent;		// the message number of its last REKEY: its ACK echoes it
	bool ros_sent;		// it answered ROSTER and was sent the take over's entry: once a run
} rk_member_t;

typedef struct {
	bool keyed;		// the TEK is made and stored here
	bool store_due, stored;
	bool armed;		// this radio's view shows the key as next: from then on, its going ends the run
	uint32_t armed_by;	// ... which it must within this time of the request
	uint8_t tek[OTAR_KEY_LEN];
	uint8_t kid;
	uint8_t system;
	uint32_t keyset;
	uint32_t changeover;	// set when the key is made: mins from then (a run waits for key presses first)
	uint8_t kcv[3];		// the key's check value: an ACK counts only with it
	uint16_t mins;
	uint8_t n;
	uint8_t cur;		// the member whose ACK is awaited, 0xFF none
	uint32_t ack_by;
	bool cancel;		// Cancel the change (otar.md 7.9): a WITHDRAW to each member instead, until cancel_by
	uint32_t cancel_by;
	uint32_t drop_at;	// a cancel run: when this radio's own DROP_NEXT was last asked (asked again until done)
	bool now;		// a cancel that came too late (this radio changed over first): the key sent flagged now
	bool sched;		// started by the rekey schedule: the schedule moves on once the run is armed
	rk_member_t m[OTAR_ROSTER_MAX - 1u];
} rekey_t;

// When a member that didn't answer is tried again, in minutes after its 1st, 2nd, 3rd and later tries: a rekey run 1,
// 2, 4 then every 8; a cancel run, which may stay open for hours, 1, 2, 5 then every 15. A member lost to one collision
// is still tried a minute on; one out of reach costs fewer failed sends. Until 2026-12-05 a rekey run tried every
// minute: on the bench a member that never hears the net's channel cost 11 REKEYs of 4 transmissions each per hourly
// rekey (its 15 minutes to the changeover), all failed. One that comes back asks for the key itself (HELLO)
static uint32_t rk_retry(const rekey_t *rk, const rk_member_t *mm)
{
	static const uint8_t gap_min[2][4] = { { 1u, 2u, 4u, 8u }, { 1u, 2u, 5u, 15u } };
	uint8_t t = mm->tries <= 1u ? 0u : mm->tries >= 4u ? 3u : (uint8_t)(mm->tries - 1u);
	return gap_min[rk->cancel ? 1 : 0][t] * RETRY_MS;
}

// A net control's Check all members (otar.md 30): INVENTORY to each member in turn, one at a time, and what each holds
typedef struct {
	uint32_t id;
	uint16_t keyset;	// its answer: its active keyset
	uint16_t next;		// ... its next keyset when this radio's next is the same key, else 0
	uint8_t state;		// UI_RC_*
	uint8_t tries;
} rc_member_t;

typedef struct {
	bool on;		// running; once done the answers stay until the next check or the net is left
	bool got;		// the member asked has sent its first answer ...
	uint32_t got_at;	// ... at this time
	uint8_t n;
	uint8_t cur;		// the member asked now, 0xFF none
	rc_member_t m[OTAR_ROSTER_MAX - 1u];
} rollcall_t;

static void cut_resume(const radio_view_t *v, uint32_t now);
static bool rk_resume(const radio_view_t *v, const otar_net_t *n, uint32_t now);
static void run_again(rekey_t *rk, uint32_t now);

enum { HOP_NONE, HOP_GOING, HOP_THERE, HOP_LEAVING };	// a key check-in's steps (eng.hop, otar.md 44)

static struct {
	bool open;
	bool sending;
	// The message waiting for the transport
	uint8_t out[OTAR_MSG_MAX];
	uint8_t out_len;
	uint8_t in[OTAR_MSG_MAX];	// the message taken from the transport (static: off the UI task's stack)
	uint32_t out_dst;
	bool out_group;
	// A member's keys with its net control, kept once worked out
	uint32_t pair_id;
	bool pair_ok;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	// A member: the TEK of a REKEY being stored, then its ACK
	bool tek_due;
	volatile bool tek_job, tek_done, tek_ok;
	uint8_t tek[OTAR_KEY_LEN];
	uint8_t tek_system, tek_kid;
	bool tek_now;		// OTAR_RK_NOW: the net's active key, changed over to once stored
	bool tek_drop;		// ... OTAR_RK_DROP too: the keyset changed over from dropped at once (a silent revoke, 7.12)
	uint8_t tek_reset;	// ... OTAR_RK_RESET: the keysets start again from this one (a radio that joined again, 7.12): 1;
				// 2: but for a next keyset above it, which stays (OTAR_RESET_KEEP_NEXT, 7.1)
	bool cu_reset;		// a net control: the catch-up to cu_to flagged reset (its HELLO named a keyset this net never had)
	uint32_t joined_at;	// a member: when it last joined by key fill (0 never): a reset is taken OTAR_RESET_MS after
	uint32_t fresh_id, fresh_at;	// a net control: the member it last added by key fill, and when (7.12)
	uint32_t tek_ks;	// its keyset number, the net's
	uint32_t tek_at;	// the changeover
	uint32_t cu_to;		// a net control: the net's active key to send this member, which said HELLO without it
	uint32_t wd_to;		// ... and the withdrawn keyset (otar_cut) to this member, which said HELLO holding it (7.9)
	uint8_t sent_type;	// the message the transport has (OTAR_*): its failure is that job's alone
	uint32_t sent_dst;
	// A member: a WITHDRAW taken, its keyset's drop asked of the radio task; DROPPED is answered once the view shows
	// the keyset gone (OLD if it became the active one meanwhile), so the answer is true (on_withdraw, wd_answer)
	struct {
		bool on;
		uint8_t kid, tries;
		uint32_t ks, echo, to, by;
	} wda;
	// A member: an INVENTORY's answers, apart from a REKEY's ACK (eng.ack): one can come between the two
	uint32_t inv_ack_to, inv_ack_echo;
	uint16_t inv_ack_net;
	uint8_t inv_ack_rank;
	bool cut_resume;	// a net control: take a cancel run up again once the engine runs (its withdrawn keyset pending)
	uint32_t ch_to;		// ... and the net's channel to this member, whose HELLO it answered (7.8)
	struct {
		uint32_t id, at;
		uint32_t num;	// the message number of the HELLO answered: a newer one is answered at once
		// What that answer still owes the member (ANS_*, ans_step), each member its own: the WITHDRAW or the catch-up
		// REKEY, then the time (twice) and the net's channel; due: not before this (ANS_HOLD, and the second TIME)
		uint32_t due;
		uint8_t todo;
	} hans[HELLO_ANS_N];	// ... the members whose HELLO it answered last, and when (hello_slot)
	uint32_t hello_at;	// a net control: when the last HELLO was worked on
	otar_msg_t ack;		// the ACK to send once stored
	uint32_t ack_to;
	// A member's HELLO (9): said until its net control answers, with longer and longer gaps (hello_gap)
	struct {
		bool on;		// not answered yet
		bool asked;		// the user's Request keys: goes under radio silence too (the automatic one waits)
		uint8_t state;		// UI_HELLO_*
		uint8_t n;		// said this many times
		uint32_t to, num;	// the net control it went to, its message number (the answer echoes it)
		uint32_t due, sent_at;
	} hello;
	// CHANGEOVER copies to send
	uint8_t co_left;
	uint32_t co_next;
	uint8_t co_msg[OTAR_MSG_MAX];
	uint8_t co_len;
	uint32_t co_tg;
	bool co_then_local;
	rekey_t *rk;		// the net control's run, on the heap
	// A member: a ROSTER entry being stored (net.member), then its ACK
	bool ros_due;
	// The net control's roster run: each wanted (member, entry) pair in roster order, one at a time, ACKed
	struct {
		bool on, done, waiting;
		bool one, to_it;	// only's entry alone, to every member (and to only itself when to_it)
		bool chan_only;		// the net's channel alone, to every member (7.8)
		bool pol_only;		// the net's policy alone, to every radio (58.4)
		bool pol_to_it;		// ... in only's one-entry run, to only too (a rank changed: a net control gets the PIN)
		bool move;		// ... as MOVE (7.13): the net goes there; this radio follows at the run's end
		uint16_t move_num;	// the channel this radio goes to then
		uint16_t no_chan;	// members that took the move but have no channel there
		uint32_t only;		// 0: every entry to every member; else this member's entry to all, and all to it
		// Else: every named entry to this member alone, after its HELLO (it missed a rename, OTAR_M_OWED; otar.md 45)
		uint32_t names_to;
		bool named;		// the ROSTER awaiting its ACK carried a name
		uint16_t dst_i, ent_i;	// the roster positions of the member sent to, and of the entry sent
		uint32_t dst;		// the member whose ACK is awaited
		uint8_t tries;
		uint32_t ack_by;
		uint16_t sent, failed, asked;
		uint32_t sent_num;	// the message number of the ROSTER waiting for its ACK
		uint32_t done_at;	// when it ended (done): its result is shown for STATUS_KEEP_MS
	} ros;
	// Revokes not told to the net yet: stored at once with OTAR_M_UNTOLD, each told by a run of its own when no other
	// run goes on (ui_svc_net_revoke, untold_step). Until 2026-11-29 a second revoke was refused for as long as the
	// first's run took, minutes with members out of reach (found on the bench); until 2026-11-30 the waiting ones were
	// kept in RAM, so a restart left them stored here but never told
	bool untold_look;	// the roster to be looked at for one
	// Members whose OTAR_M_OWED is to be set (a named entry not taken) or cleared (its names run went through), stored
	// between runs and roster writes (owed_step)
	struct {
		uint32_t id;
		uint8_t bit;	// OTAR_M_OWED or OTAR_M_DSLOT
		bool set;
	} owed_q[4];
	uint8_t owed_n;
	uint32_t untold_done;	// a one-entry run just over: its entry's OTAR_M_UNTOLD to be cleared
	// A member: a take over to ask the user about (otar.md 10): the lost net control's entry, revoked, and who says so
	struct {
		bool on;
		uint8_t from_rank;
		otar_member_t e;
	} pend;
	// A net control: the ZEROIZE asked for (ui_svc_net_wipe), sent up to ZZ_TRIES times until its ACK comes
#define ZZ_TRIES	3u	// ... then shown as sent, unconfirmed
	struct {
		uint32_t id;		// the member (0 none)
		uint8_t state;		// UI_ZZ_*
		bool send, waiting;	// a try to send; one sent, its ACK awaited
		bool whole;		// WIPE, the whole radio (7.10), not ZEROIZE
		bool kill;		// ... KILL: the whole radio, then dead (65.3)
		uint8_t tries;
		uint32_t sent_num, ack_by;
		uint32_t nums[ZZ_TRIES];	// every try's message number: a WIPED to an earlier one counts too
	} zz;
	// A member: a ZEROIZE (WIPE: zz_whole) taken, its ACK built; the wipe starts once the transport has let the ACK
	// go, or by this time
	bool zz_wipe, zz_whole;
	uint32_t zz_wipe_by;
	// ... its WIPED sent a second time before the wipe (zz_again 1: once the first has gone, 2: at zz_again_at): a
	// radio that has wiped can't answer the net control's tries, so one lost ACK left "no answer" (found in the field
	// through a repeater)
	uint8_t zz_ack[OTAR_ACK_LEN];
	uint8_t zz_again;
	uint32_t zz_again_at, zz_ack_to;
	bool zz_hold;		// ... its ACK held until the wipe's mark is saved (settings otar_wipe_pend), or zz_hold_by
	bool zz_run;		// ... the wipe started: followed until it has run (zz_follow)
	bool zz_boot;		// the settings were looked at for a wipe owed from before a restart (again when the net opens)
	uint32_t zz_hold_by;
	// A net control: the SILENCE asked for (ui_svc_net_silence, 7.11), sent up to SIL_TRIES times until its ACK comes
#define SIL_TRIES	3u	// ... then shown as unconfirmed
	struct {
		uint32_t id;		// the member (0 none)
		uint8_t state;		// UI_SIL_*
		bool on;		// what was asked
		bool stun;		// ... a stun or revive (otar.md 52), not a silence
		bool send, waiting;
		uint8_t tries;
		uint32_t sent_num, ack_by;
		uint32_t nums[SIL_TRIES];	// every try's message number: an answer to an earlier one counts too
	} sil;
	// A member going silent: its SILENT sent a second time first (as a wipe's WIPED, zz_again): once silent it answers
	// no try, so one lost ACK left the net control showing "no answer" (found through a repeater, 2026-11-29)
	uint8_t sil_ack[OTAR_ACK_LEN];
	uint8_t sil_again;
	uint32_t sil_again_at, sil_ack_to;
	// A member: a SILENCE on taken, its ACK built; silence starts once the transport has let the ACK go (nothing is
	// sent under it), or by this time
	bool sil_due;
	uint32_t sil_by;
	// A net control: the silent revoke asked for (ui_svc_net_silent_revoke, 7.12): its throwaway REKEY, sent up to
	// SR_TRIES times until its ACK comes, then the member revoked without being told
	struct {
		uint32_t id;		// the member (0 none)
		uint8_t state;		// UI_SR_*
		bool send, waiting;
		bool revoke_due;	// the roster entry still to write (a roster write was under way)
		uint8_t tries;
		uint8_t kid;		// the throwaway key's ID (a new one each try)
		uint32_t keyset;	// ... and its keyset number: above every number of the net's
		uint32_t sent_num, ack_by;
	} sr;
	// The authority: Wipe the net (ui_svc_net_wipe_net, otar.md 40), each member's keys-only ZEROIZE through eng.zz in
	// turn, the roster walked from wn.at
	struct {
		bool on, tried;		// running; every member asked once
		bool whole;		// every radio wiped whole (WIPE: keys, codeplug, settings), else its keys (ZEROIZE)
		uint16_t at;		// the next roster entry
		uint8_t total, wiped, failed;
		uint32_t cur;		// the member eng.zz is asking (0 none)
		uint32_t no_ans[UI_WN_SHOW];	// the first members that didn't answer (or refused)
		uint32_t no_nums[UI_WN_SHOW][ZZ_TRIES];	// ... their tries' message numbers: a late WIPED still counts
		uint32_t ended_at;	// the last member done (wn_late)
	} wn;
	// A member: when it last told each net control counter's sender its number was old (fresh_or_tell; mask: ever)
	uint8_t oos_mask;
	uint32_t oos_at[4];
	// A net control: a member that said this radio's numbers are behind its own, beyond what this radio can skip
	uint32_t oos_id;
	// Scratch off the UI task's stack: the roster run's member and entry, and its message
	otar_member_t ros_d, ros_e;
	otar_msg_t ros_m;
	// A net control: TIME copies to send to the talkgroup (otar.md 7.4)
	uint16_t tm_left;	// roster entries still to look at (one TIME to each member, otar.md 7.4)
	bool tm_auto;		// ... a rekey's (auto_time): none to a member whose clock is GPS (gps_ids, 48.1)
	bool time_ask;		// a member: its next HELLOs ask for the time (OTAR_HELLO_TIME), until answered
	// A net control: members whose last HELLO answered said their clock is their own GPS (48.1); 0 a free place
	uint32_t gps_ids[GPS_IDS_N];
	uint16_t tm_i;		// the next roster entry
	uint32_t tm_next;
	// ... their results, for the Net screen after Send the time (tm_show): TIMEs delivered and not, one in the transport
	uint16_t tm_sent, tm_failed;
	// SAYHELLO (43.3). A net control waiting for a clock to take its run up again: the next ask's time and the roster
	// entry it goes to. A member: when it last answered one
	uint32_t sh_at;
	uint16_t sh_i;
	bool left_keep;		// eng.out holds this radio's LEFT (43.4): sent though the net is gone
	uint8_t pair_serial;	// the roster's write count when the pair keys (pair_id) were worked out (pair_fresh)
	bool tm_inflight, tm_show;
	uint32_t tm_done_at;	// when its last TIME was answered or given up (0 while it runs)
	// A net control: INVENTORY to send, and what the member answered (otar.md 9)
	uint32_t inv_to;
	struct {
		uint32_t id, by;
		uint32_t sent_num;	// the INVENTORY's message number: its ACKs echo it
		uint8_t state, n;	// UI_INV_*
		uint16_t keyset[2];
		bool same[2];
	} inv;
	// A net control: the LOCATE asked for (ui_svc_net_locate), sent up to LOC_TRIES times until its POSITION comes, and
	// what that said (otar.md 7.7)
	struct {
		uint32_t id;		// the member (0 none)
		uint8_t state;		// UI_LOC_*
		bool send, waiting;	// a try to send; one sent, its POSITION awaited
		uint8_t tries;
		uint32_t sent_num, ans_by;
		int32_t lat, lon;
		int16_t alt_m;
		uint16_t age_s;		// the member's fix's age when it answered
		uint32_t got_at;	// ... and when that was
	} loc;
	// A member: the net controls whose LOCATE it answered last, and when (loc_slot)
	struct {
		uint32_t id, at;
	} lans[4];
	bool inv_next;		// a member: the next keyset's ACK of an INVENTORY still to send
	bool manage_due;	// a member just joined: manage the channel's keys if it doesn't yet (ui_svc_net_joined)
	uint32_t start_at;	// a member: when key updates were last started on the net's channel (engine_tick)
	// A net control's Rekey with key updates off: started first, the rekey once they are on (ui_svc_net_rekey)
	bool rk_after_start;
	uint16_t rk_after_mins;
	uint32_t rk_after_at;
#if CONFIG_DMR_AES
	// A member that joined on a plain DMR channel or the VFO (a new or sanitized radio): the net channel it saves to
	// keep the net's key on (manage_joined). state JC_*; from the channel number, 0 the VFO with these settings
	struct {
		uint32_t rx_hz, tx_hz, at, since;
		uint16_t from, num;
		uint16_t net_id;
		uint8_t cc, ts, power;
		volatile uint8_t state;
	} jc;
#endif
	// A member told to move (MOVE, 7.13): once its ACK is out, the UI goes to channel num (0: none here) and says so
	struct {
		bool due;
		uint16_t num;
		uint16_t from;		// no channel there: the one move_make copies once the ACK is out (0: none)
		otar_chan_t chan;	// ... and the net's channel it makes
		char name[OTAR_CHAN_NAME + 1];
		// move_make's run on the housekeeping task (move_job): 1 posted or running, 2 done (num its result). The
		// zone it adds the channel to, as the UI saw it when posting
		volatile uint8_t job;
		bool vfo;
		uint16_t zone;
	} mv;
	bool co_hand;		// Change over the net by hand: the run's end sends no CHANGEOVER of its own
	uint32_t sched_ms;	// the schedule last looked at
	bool sched_held;	// ... and found due but held back by a next keyset or a run (ui_net_view_t.sched_held)
	uint16_t silence_dropped;	// replies not sent under radio silence (silenced)
	// A member: the count of calls heard under a key it doesn't hold last looked at, and when it last asked for keys
	// by itself on one (auto_req)
	uint16_t miss_seen;
	uint16_t next_seen;	// ... and of calls heard under its next keyset's key (radio_otar_view_t.next_heard)
	bool auto_asked;
	bool hello_differ;	// a member's HELLO (hello, above): told "up to date" under its keyset number with another
				// key's check value, so it asks again naming no keyset (on_hello_ack). Here: a spare octet
	uint32_t auto_at;
	rollcall_t *rc;		// a net control's Check all members, on the heap
	// A member tuned away from its net's channel (otar.md 35): 0 on it (or the net has none); 1 off it, not said yet;
	// 2 the away wait has elapsed (nothing is shown; the state still drives the key request on return). away_at: when it left
	uint8_t away;
	// A member: the rank of the backup net control whose REKEY is being stored (0: the authority's), kept with the
	// next keyset by the radio task (OTAR_F_BY_MASK): between two backups' keys under one number, the better-ranked
	// one's is the net's (otar.md 10, 36)
	uint8_t tek_by;
	// A net control after a restart: the run it had open can't be taken up yet (1: no memory, or the CHANGEOVER can't go
	// from this channel; tried again every 2 s, resume_at) or is lost (2: its key is gone); 0 otherwise (rk_resume)
	uint8_t run_wait, resume_at;
	uint32_t away_at;
	// A net control: the MAC keys with the last KC_N members it worked them out for, so a member's ACK or HELLO costs
	// no X25519 while it is here, and a forged HELLO under a member's ID costs one at most (otar.md 35). tag: the first
	// octets of the public key the keys are of (a member that joined again has another). kc_bits: bits 0-3 a message
	// from that member checked under the entry, bits 4-5 the entry replaced next, bit 7 kc_at is a time. kc_at: when
	// the last X25519 was done for a HELLO from a member not kept here
	struct {
		uint32_t id;
		uint8_t tag[4];
		uint8_t kmac[OTAR_KEY_LEN];
	} kc[KC_N];
	uint8_t kc_bits;
	// ... kc_n: the X25519 done since kc_at for HELLOs from members not kept (KC_N_*). auto_n: asks by itself no key
	// came of (auto_req)
	uint8_t kc_n, auto_n;
	uint32_t kc_at;
	// ... who pays for them (otar.md 38), a bit per member (mark_bit): kc_ok its last message's MAC checked; kc_bad a
	// HELLO under its ID failed its MAC since, after an X25519 spent on it
	uint8_t kc_ok[8], kc_bad[8];
	// A member's key check-in (otar.md 44; HOP_*): off its net's channel, it goes there by itself after each rekey of the
	// net's schedule, asks for the key and comes back. st: HOP_*. t: when st began. cyc: the cycle (its rekey's UTC
	// minute) being worked on, done: the last one this radio has the key of. try_at: the next go. answered: when the
	// HELLO's answer came, 0 none. The way back: vfo, zone, pos, scan; away, away_at as they were (away_tick). user: a
	// key pressed during it (back at once). said: the failure told for cyc. heard: the UTC minute the net control last
	// answered a HELLO of this radio's with its key or "up to date" (ans_num: that HELLO's message number). backs: the
	// way back asked again (HOP_BACK_TRIES), kept: a key pressed on the way back (the user's channel now, not asked again)
	struct {
		uint8_t st, tries, scan, away, backs;
		bool vfo, user, said, kept;
		uint16_t zone, pos;
		uint32_t t, cyc, done, try_at, answered, away_at, heard, ans_num;
	} hop;
} eng;

static uint32_t act_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, bool reset, uint32_t now);
#include "ui_svc_otar_xp.h"	// key expiry (otar.md 46)

// The secrets this file keeps in RAM between messages, wiped in place: the pair keys with the last radio heard or sent
// to, a TEK waiting to be stored (not one the housekeeping task is storing right now), and the first octets of the
// private key the fingerprint is kept by. On Leave, on being removed from the net, when the net is gone (a wipe) and
// from the emergency wipe (zeroize_otar_hook). A run's key on the heap goes with the run (rk_free)
static void eng_scrub(void)
{
	crypto_wipe(eng.ukek, sizeof eng.ukek);
	crypto_wipe(eng.kmac, sizeof eng.kmac);
	eng.pair_ok = false;
	if (!eng.tek_job) {
		crypto_wipe(eng.tek, sizeof eng.tek);
		eng.tek_due = false;
	}
	crypto_wipe(net.fp_of, sizeof net.fp_of);
	net.fp_ok = false;
	crypto_wipe(eng.kc, sizeof eng.kc);	// a net control's MAC keys with its last members (nc_kmac)
	eng.kc_bits = 0;
	memset(eng.kc_ok, 0, sizeof eng.kc_ok);
	memset(eng.kc_bad, 0, sizeof eng.kc_bad);
}

#if CONFIG_ZEROIZE
// The emergency wipe's RAM step for this file (zeroize.h, zeroize.md 4.2), on the housekeeping task while everything
// here is the UI task's: wiped in place with the scheduler suspended, so the UI task never runs in the middle. A run's
// key is zeroed where it is (the UI task frees the run at its next tick: the wipe took the net from the settings first,
// and what a tick it interrupted still built is dropped there unsent, engine_tick). A TEK the housekeeping task was
// about to store is zeroed too: the store job stores no all-zero key (tek_job)
void zeroize_otar_hook(void)
{
	vTaskSuspendAll();
	eng.tek_job = false;
	eng_scrub();
	crypto_wipe(&pol.p, sizeof pol.p);	// the PIN's hash (the record goes with the roster)
	pol.ok = false;
	pol.want_put = false;
	if (eng.rk != NULL) {
		crypto_wipe(eng.rk->tek, sizeof eng.rk->tek);
		crypto_wipe(eng.rk->kcv, sizeof eng.rk->kcv);
	}
	(void)xTaskResumeAll();
}
#endif

// For the host test alone (otarEngineTest; nothing in the firmware calls it, so the linker drops it): no pair key, no
// TEK and no octet of the private key is left in this file's RAM
bool ui_svc_net_ram_clean(void);
bool ui_svc_net_ram_clean(void)
{
	return crypto_equal(eng.ukek, zero, OTAR_KEY_LEN) && crypto_equal(eng.kmac, zero, OTAR_KEY_LEN) &&
	       crypto_equal(eng.tek, zero, OTAR_KEY_LEN) && crypto_equal(net.fp_of, zero, sizeof net.fp_of) && !net.fp_ok &&
	       (eng.rk == NULL || crypto_equal(eng.rk->tek, zero, OTAR_KEY_LEN)) &&
	       crypto_equal(eng.kc[0].kmac, zero, OTAR_KEY_LEN) && crypto_equal(eng.kc[1].kmac, zero, OTAR_KEY_LEN) &&
	       crypto_equal(eng.kc[2].kmac, zero, OTAR_KEY_LEN) && crypto_equal(eng.kc[3].kmac, zero, OTAR_KEY_LEN);
}

// A rekey's key or a new net's key pair still waits for randomness
static bool pool_wanted(void)
{
	return (eng.rk != NULL && !eng.rk->keyed) || net.starting || (eng.sr.state == UI_SR_SENDING && eng.sr.send) ||
	       kp_wants();	// a new key pair (56)
}

// Whether radio id may be sent anything of a run: on the roster and not revoked. Read from the roster each time: a
// revoke can come at any moment, from this radio's user or as another net control's ROSTER (otar.md 7.5)
static __attribute__((noinline)) bool member_ok(uint32_t id)
{
	otar_member_t m;
	return otar_roster_find(id, &m) && !(m.flags & OTAR_M_REVOKED);
}

// Member i taken out of the run (revoked meanwhile): it is sent nothing more, a REKEY or a WITHDRAW, and the run's
// count and its end are the other members'
static void rk_drop(rekey_t *rk, uint8_t i)
{
	if (rk->cur == i)
		rk->cur = 0xFF;		// its ACK isn't waited for
	else if (rk->cur != 0xFF && rk->cur > i)
		rk->cur--;
	rk->n--;
	memmove(&rk->m[i], &rk->m[i + 1u], (size_t)(rk->n - i) * sizeof rk->m[0]);
	memset(&rk->m[rk->n], 0, sizeof rk->m[0]);
}

// ... by its DMR ID, when a run is open and it is in it
// A member that answered "wiped": the key it said it held before is gone, so its screen no longer shows it (found on
// air 2026-11-30: "Zeroized" over "Its key: keyset 3 OK"). An inventory under way to it stays
static void inv_forget(uint32_t id)
{
	if (eng.inv.id == id && eng.inv.state != UI_INV_ASKING)
		memset(&eng.inv, 0, sizeof eng.inv);
}

static void rk_drop_id(uint32_t id)
{
	rekey_t *rk = eng.rk;
	for (uint8_t i = 0; rk != NULL && i < rk->n; i++)
		if (rk->m[i].id == id) {
			rk_drop(rk, i);
			return;
		}
}

// A net control's open rekey run, kept across a restart (settings otar_run, otar.md 9): set once this radio holds the
// key it made as its next keyset, cleared when the run ends (the changeover, or Cancel the change) and with the net
static void run_mark(bool on, uint8_t kid, uint32_t now)
{
	settings_t *st = settings_begin();
	st->otar_run[0] = on ? 1u : 0u;
	st->otar_run[1] = on ? kid : 0u;
	settings_end(now);	// saved only when it changed, with the radio task's keysets
}

#define ROS_TRIES	3u	// a roster entry no ACK came for is sent this many times, then counted as failed
#define SR_TRIES	3u	// ... and a silent revoke's REKEY
#define OTAR_RESET_MS	600000u	// a radio takes the authority's reset this long after it joined by key fill (7.12)
#define LOC_TRIES	3u	// ... and a LOCATE
#define LOC_GAP_MS	10000u	// a member answers one net control's LOCATE at most this often (on_locate)
#define ZZ_SEND_MS	60000u	// a member wiping: its ACK's send given this long (the transport's own limit is 10 s)
#define ZZ_SAVE_MS	3000u	// ... and the save of the wipe's mark, before the ACK goes, this long
#define LATE_MS		300000u	// a net control takes a WIPED, SILENT or SPEAKING this long after its last try's wait
				// (the radio can't answer again once it has acted); then the ID is no longer listened for
#define WN_GRACE_MS	60000u	// Sanitize the net: a late WIPED this soon after the last member still wipes this radio
#define ZZ_AGAIN_MS	2500u	// ... and its second copy this long after the first (a repeater's hang time between)
#define OOS_GAP_MS	300000u	// a member says "old message number" to one net control at most this often (7.6)
#define MSGNUM_SKIP_MAX	65536u	// a net control skips its numbers past a member's at most this far (oos_got)
#define ROS_SCAN	4u	// roster members looked at per tick (and entries whose name is looked up, ros_find)
#define SCHED_LOOK_MS	10000u	// the rekey schedule is looked at this often
#define SH_GAP_MS	60000u	// SAYHELLO: one member asked a minute, round the roster; a member answers one a minute
#define ROS_RETRY_MS	20000u	// a member that answered ROSTER: its REKEY again this long after the take over's entry went
#define SCHED_CO_MIN	60u	// a scheduled rekey's changeover: this many minutes after it starts, by the clocks
#define SCHED_AGAIN_MS	600000u	// a scheduled rekey whose key this radio didn't take is tried again after this
#define ARM_WAIT_MS	30000u	// a run's key is this radio's next keyset within this of the request, not counting its overs
#define CLOCK_BACK_MIN	10u	// a changeover further away than the run asked for, by more than this: the clock was set back
static void ros_start(uint32_t only, bool one, bool to_it);
static uint8_t sched_get(uint32_t *at);
static void msched_put(uint8_t s, uint32_t at, uint32_t now);
static void sil_set(bool on);
static void sched_next(const radio_view_t *v, uint32_t now);
static void sr_end(uint8_t state);
static void put_and_tell(const otar_member_t *m, bool to_it);
static bool untold_step(void);
static bool owed_step(void);
static bool pol_step(void);
static void owed_note(uint32_t id, uint8_t bit, bool set);
static void ros_fail(uint32_t dst);
static uint8_t time_start(const radio_view_t *v);
// The time sent by itself (a rekey by the clocks), unless the net's policy says none (otar.md 58.2)
static void auto_time(const radio_view_t *v)
{
	if (!(pol_cur()->flags & OTAR_POL_NO_GPS_TIME) && time_start(v) == UI_NET_OK)
		eng.tm_auto = true;
}
static uint8_t own_rank(void);
static bool roster_busy(void);
static uint32_t took_over_from(void);
static bool quiet(void);
static uint32_t hello_jit(uint32_t own);
static void rk_free(void);
static bool co_start(const radio_view_t *v, uint8_t kid, uint32_t keyset, uint16_t net_id, uint8_t rank, bool then_local);

// A net control's message number: true when above the last taken from that sender (then kept), so a replay or an old
// message is refused. Four counters, each with the DMR ID it belongs to (otar.md 7.6): a sender's, not a rank's, so a
// change of ranks can't let one net control's old messages pass against another's counter
static uint32_t *seen_of(settings_t *st, unsigned i)
{
	return i == 0 ? &st->otar_seen : &st->otar_seen_nc[i - 1u];
}

static void otar_seen_clear(settings_t *st)
{
	memset(st->otar_cut, 0, sizeof st->otar_cut);	// a withdrawn keyset belongs to the net left (7.9)
	st->otar_cut_kid = 0;
	memset(st->otar_run, 0, sizeof st->otar_run);	// ... and so does an open rekey run (9)
	st->otar_seen = 0;
	memset(st->otar_seen_nc, 0, sizeof st->otar_seen_nc);
	memset(st->otar_seen_id, 0, sizeof st->otar_seen_id);
	xp_clear(st);	// ... and the key expiry's times and holds (46)
}

void ui_svc_net_seen_clear(uint32_t now)
{
	settings_t *st = settings_begin();
	otar_seen_clear(st);
	settings_end(now);
}

// A net control's last withdrawn next keyset (otar.md 7.9): its number (0 none) and key ID
static uint32_t cut_get(uint8_t *kid)
{
	settings_t *st = settings_begin();
	uint32_t ks = (uint32_t)st->otar_cut[0] << 8 | st->otar_cut[1];
	*kid = st->otar_cut_kid;
	settings_end(0);
	return ks;
}

static void cut_put(uint32_t ks, uint8_t kid, uint32_t now)
{
	settings_t *st = settings_begin();
	st->otar_cut[0] = (uint8_t)(ks >> 8);
	st->otar_cut[1] = (uint8_t)ks;
	st->otar_cut_kid = kid;
	settings_end(now);
}

// Keyset numbers go round after 65535 (otar_ks_newer, otar.md 36). A message carries 32 bits: a number past 16 bits
// is no keyset's, neither newer nor older
static bool ks_newer(uint32_t a, uint32_t b)
{
	return a <= OTAR_KS_MAX && b <= OTAR_KS_MAX && otar_ks_newer((uint16_t)a, (uint16_t)b);
}

// The withdrawn keyset while it still counts: once the active keyset has reached or passed its number the mark is
// cleared, so the number means nothing when the numbers come round to it again (36)
static uint32_t cut_live(const radio_view_t *v, uint8_t *kid, uint32_t now)
{
	uint32_t ks = cut_get(kid);
	if (ks != 0 && v->otar.on && !ks_newer(ks, v->otar.keyset)) {
		cut_put(0, 0, now);
		ks = 0;
	}
	return ks;
}

static bool take_msgnum_at(uint32_t src, uint32_t msgnum, uint32_t now, int *slot_out, uint32_t *last_out);

static bool take_msgnum(uint32_t src, uint32_t msgnum, uint32_t now)
{
	int slot;
	uint32_t last;
	return take_msgnum_at(src, msgnum, now, &slot, &last);
}

// ... and the counter it was checked against (-1 none) with the last number it held
static bool take_msgnum_at(uint32_t src, uint32_t msgnum, uint32_t now, int *slot_out, uint32_t *last_out)
{
	*slot_out = -1;
	*last_out = 0;
	if (src == 0)
		return false;
	// The sender's counter, else a free one, else one whose sender is no longer a net control here (looked up
	// outside the settings: the roster is read from flash)
	uint32_t ids[4];
	settings_t *st = settings_begin();
	memcpy(ids, st->otar_seen_id, sizeof ids);
	settings_end(0);
	int slot = -1;
	for (int i = 0; i < 4 && slot < 0; i++)
		if (ids[i] == src)
			slot = i;
	for (int i = 0; i < 4 && slot < 0; i++)
		if (ids[i] == 0)
			slot = i;
	// Else one whose sender is gone from the roster or revoked (never un-revoked over the air, 10). Not one that was a
	// net control and is now a member: promoted again, its old messages would pass a counter started from 0
	for (int i = 0; i < 4 && slot < 0; i++) {
		otar_member_t m;
		if (!otar_roster_find(ids[i], &m) || (m.flags & OTAR_M_REVOKED))
			slot = i;
	}
	if (slot < 0)
		return false;
	st = settings_begin();
	uint32_t *seen = seen_of(st, (unsigned)slot);
	if (st->otar_seen_id[slot] != src) {
		st->otar_seen_id[slot] = src;
		*seen = 0;
	}
	bool fresh = msgnum > *seen;
	*slot_out = slot;
	*last_out = *seen;
	if (fresh)
		*seen = msgnum;
	settings_end_soon(now);
	if (fresh)
		xp_touch(now);	// in touch with the net (46)	// saved at the next poll, not after changes rest: a power loss loses at most that much
	return fresh;
}

// This radio's message numbers (otar.md 7.6): settings_t.otar_msgnum holds the end of a reservation, and a number is
// used only once the reservation holding it is in the flash (settings_u32_is_saved), as the voice MI's (dmr-voice.md
// 5.1). After a restart numbering goes on past the saved end, so a number, and with it a body's counter block, never
// repeats, whatever was unsaved when the power went
#define MSGNUM_BLOCK	1024u	// one save per 512 numbers used: a net control trying an absent member spends one a try (7.6)
static struct {
	uint32_t next, end, pending;	// next to use; the last usable (saved); a reservation waiting to be saved
} mn;

static void msgnum_tick(uint32_t now)
{
	uint32_t stored = SETTINGS_FIELD(otar_msgnum);
	if (mn.next == 0) {
		mn.next = stored + 1u;		// what was reserved before the restart may have been used
		mn.end = stored;
	}
	if (mn.pending != 0) {
		if (stored != mn.pending)
			mn.pending = 0;		// overwritten (a restore): asked again
		else if (settings_u32_is_saved(offsetof(settings_t, otar_msgnum), stored)) {
			mn.end = stored;
			mn.pending = 0;
		}
		return;
	}
	if (mn.end < mn.next + MSGNUM_BLOCK / 2u) {
		mn.pending = mn.next + MSGNUM_BLOCK;
		settings_t *st = settings_begin();
		st->otar_msgnum = mn.pending;
		settings_end_soon(now);
	}
}

static bool msgnum_ready(void)
{
	return mn.next != 0 && mn.next <= mn.end;
}

// 0 when no saved reservation holds the next number yet: a receiver refuses 0 as a replay, and the sender tries again
static uint32_t next_msgnum(uint32_t now)
{
	(void)now;
	return msgnum_ready() ? mn.next++ : 0u;
}

// The pair keys with radio id (whose public key is in the roster): false when it isn't, or X25519 refuses
__attribute__((noinline)) static bool pair_keys(uint32_t own, uint32_t id, uint16_t net_id, uint8_t ukek[OTAR_KEY_LEN], uint8_t kmac[OTAR_KEY_LEN])
{
	otar_member_t m;
	if (!otar_roster_find(id, &m))
		return false;
	otar_net_t n;
	net_read(&n);
	bool ok = has_key(&n) && otar_pair_keys(n.priv, m.pub, net_id, own, id, ukek, kmac, &x_ws);
	crypto_wipe(&n, sizeof n);
	return ok;
}

_Static_assert(KC_N == 4u, "kc_bits: four entries, and ui_svc_net_ram_clean names each");
_Static_assert(KC_HELLO_N <= KC_N_ALL, "kc_n: the count has two bits");

// A net control: the MAC key with member id, for a message from it or a message to it that needs no UKEK. Kept for the
// last KC_N members (eng.kc), so the X25519 is done once per member, not once per message: a member's ACKs and HELLOs,
// and the time and the net's channel sent after its HELLO. hello: for a HELLO, whose sender isn't known to be the member
// until its MAC checks. A HELLO from a member not kept costs the X25519, and that at most KC_HELLO_N times per
// HELLO_GAP_MS: forged HELLOs under many members' IDs can't tie this radio up (before, each cost one). An entry is
// found by the ID and the public key on the roster now, so a member that joined again (a new key pair) never meets
// its old keys. False: not on the roster, no key pair, or a HELLO that has to wait
static __attribute__((noinline)) bool nc_kmac(uint32_t own, uint32_t id, uint16_t net_id, bool hello, uint32_t now,
					      uint8_t kmac[OTAR_KEY_LEN])
{
	otar_member_t *m = &eng.ros_e;
	if (!otar_roster_find(id, m))
		return false;
	eng.kc_n &= (uint8_t)~KC_N_NEW;
	for (unsigned i = 0; i < KC_N; i++)
		if (eng.kc[i].id == id && memcmp(eng.kc[i].tag, m->pub, sizeof eng.kc[i].tag) == 0) {
			memcpy(kmac, eng.kc[i].kmac, OTAR_KEY_LEN);
			return true;
		}
	uint8_t tag[sizeof eng.kc[0].tag];
	memcpy(tag, m->pub, sizeof tag);	// pair_keys reads the roster again, and may be given this scratch one day
	if (hello) {
		// KC_HELLO_N of them per HELLO_GAP_MS (36). Until 2026-11-29 it was one, taken before the MAC was checked:
		// a forged HELLO every 2 s kept the HELLO of every member not kept here out. Now a forger has to send two
		// in every 2 s, each a transmission of its own; a genuine HELLO that is answered closes the 2 s by itself
		// (eng.hello_at), so it never leaves a forged one room
		if (!(eng.kc_bits & 0x80u) || (uint32_t)(now - eng.kc_at) >= HELLO_GAP_MS) {
			eng.kc_at = now;
			eng.kc_bits |= 0x80u;
			eng.kc_n = 0;
		}
		// Who pays (otar.md 38). Until 2026-11-29 the two were anybody's, and two forged HELLOs in every 2 s kept
		// every member not kept here out. Now an ID under which a HELLO failed its MAC (kc_bad) is charged for it:
		// all such IDs have one of the two between them, so the forger's IDs can't take both, and the other stays
		// for a member no HELLO was forged under. And a member whose last message checked (kc_ok: every member that
		// ACKed a run) has one more when both are gone. A forged HELLO under its ID spends that once: it then
		// counts as charged until a message of its own checks again. So at most KC_HELLO_N in 2 s for as long as
		// a forger sends, one more per member forged under for the first time
		bool bad = (eng.kc_bad[mark_at(id)] & mark_bit(id)) != 0;
		if ((eng.kc_n & KC_N_ALL) < KC_HELLO_N && !(bad && (eng.kc_n & KC_N_BAD)))
			eng.kc_n = (uint8_t)((eng.kc_n + 1u) | (bad ? KC_N_BAD : 0u));
		else if ((eng.kc_ok[mark_at(id)] & mark_bit(id)) && !(eng.kc_n & KC_N_OK))
			eng.kc_n |= KC_N_OK;
		else
			return false;
		eng.kc_n |= KC_N_NEW;
	}
	uint8_t ukek[OTAR_KEY_LEN];
	bool ok = pair_keys(own, id, net_id, ukek, kmac);
	crypto_wipe(ukek, sizeof ukek);
	if (!ok)
		return false;
	// In place of: an empty entry, else one no message ever checked under (a forged HELLO's, or a member only sent
	// to), else each in turn. So forged HELLOs under one member's ID after another push each other out, and the
	// members really heard stay
	unsigned at = KC_N;
	for (unsigned i = 0; i < KC_N && at == KC_N; i++)
		if (eng.kc[i].id == 0)
			at = i;
	for (unsigned i = 0; i < KC_N && at == KC_N; i++)
		if (!(eng.kc_bits & (1u << i)))
			at = i;
	if (at == KC_N) {
		at = (eng.kc_bits >> 4) & 3u;
		eng.kc_bits = (uint8_t)((eng.kc_bits & ~0x30u) | (((at + 1u) & 3u) << 4));
	}
	eng.kc[at].id = id;
	memcpy(eng.kc[at].tag, tag, sizeof tag);
	memcpy(eng.kc[at].kmac, kmac, OTAR_KEY_LEN);
	eng.kc_bits &= (uint8_t)~(1u << at);
	return true;
}

// ... a message from member id checked under its entry: it is the member's, and stays while forged ones come and go
static void kc_checked(uint32_t id)
{
	for (unsigned i = 0; i < KC_N; i++)
		if (eng.kc[i].id == id)
			eng.kc_bits |= (uint8_t)(1u << i);
	eng.kc_ok[mark_at(id)] |= mark_bit(id);
	eng.kc_bad[mark_at(id)] &= (uint8_t)~mark_bit(id);
}

// ... a HELLO under member id's ID failed its MAC: forged, or from a radio with another key pair than the roster's.
// When its MAC key had to be worked out for it, that ID is charged from now on (nc_kmac). Under a key kept, it cost
// nothing and changes nothing: forged HELLOs under the ID of a member heard lately don't take its place away
static void kc_failed(uint32_t id)
{
	if (!(eng.kc_n & KC_N_NEW))
		return;
	eng.kc_ok[mark_at(id)] &= (uint8_t)~mark_bit(id);
	eng.kc_bad[mark_at(id)] |= mark_bit(id);
}

// Radio silence (radio-silence.md 3): the message in eng.out isn't sent when it is a reply. A member sends nothing but
// the HELLO its user asked for (Request keys): its ACKs, answers and "old message number" are replies. A net control
// sends what its user starts or scheduled (a rekey run, scheduled or not, its retries and its CHANGEOVER at a clocked
// changeover, the roster, the time, a wipe, Ask its keys, Get location, the channel, a cancel), never an ACK or a
// POSITION (its answers to a higher net control, or to a HELLO); its other answers to a HELLO are not started at all
// (hello_answer).
// The message is dropped, not held, as every reply under radio silence is
static bool silenced(const otar_net_t *n)
{
	if (!radio_silent())
		return false;
	uint8_t type = eng.out[2];
	if (n->rank == 0)
		return !(type == OTAR_HELLO && eng.hello.asked);
	return type == OTAR_ACK || type == OTAR_POSITION || type == OTAR_STATUS;
}

// A message built straight into eng.out (only while it is free)
static void out_set(uint32_t dst, bool group, int len)
{
	if (len <= 0 || len > (int)OTAR_MSG_MAX)
		return;
	// Built with message number 0 (no saved reservation yet, 7.6): never sent. Two such messages would share a
	// counter block; the request is answered when it comes again
	if ((eng.out[5] | eng.out[6] | eng.out[7] | eng.out[8]) == 0) {
		crypto_wipe(eng.out, sizeof eng.out);
		return;
	}
	eng.out_len = (uint8_t)len;
	eng.out_dst = dst;
	eng.out_group = group;
}

// Message m from this radio (own) to radio to, built under the pair's MAC key and left for the transport (out_set)
static __attribute__((noinline)) void msg_out(uint32_t own, uint32_t to, const uint8_t *kmac, msg_build_fn build,
					      const otar_msg_t *m)
{
	otar_addr_t a = { own, to };
	out_set(to, false, build(eng.out, &a, kmac, m));
}

static void queue_out(uint32_t dst, bool group, const uint8_t *msg, int len)
{
	if (len <= 0 || len > (int)OTAR_MSG_MAX)
		return;
	memcpy(eng.out, msg, (size_t)len);
	eng.out_len = (uint8_t)len;
	eng.out_dst = dst;
	eng.out_group = group;
}

// A member: a net control's message whose MAC checked under the pair keys (eng.kmac, with src), its number taken; true
// when it is fresh. Else, at most once per OOS_GAP_MS for that sender's counter, an ACK MSGNUM carrying the last number
// taken from it (7.6), so a net control whose numbers went back (its settings restored) sees why it isn't heard. Never
// for a message whose MAC fails (that stays silent), and never more often: a recording played back makes this radio
// transmit at most once per OOS_GAP_MS per net control, and learns nothing, the reply being encrypted
static bool fresh_or_tell(const radio_view_t *v, const otar_net_t *n, uint32_t src, uint32_t msgnum, uint32_t now)
{
	int slot;
	uint32_t last;
	if (take_msgnum_at(src, msgnum, now, &slot, &last))
		return true;
	if (slot < 0 || eng.out_len != 0 || !eng.pair_ok || eng.pair_id != src ||
	    ((eng.oos_mask & (1u << slot)) && (uint32_t)(now - eng.oos_at[slot]) < OOS_GAP_MS))
		return false;
	otar_msg_t *a = &eng.ros_m;
	memset(a, 0, sizeof *a);
	a->net_id = n->net_id;
	a->rank = n->rank;
	a->keyset = last;
	a->result = OTAR_ACK_MSGNUM;
	a->echo = msgnum;
	a->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, a);
	if (eng.out_len != 0) {
		eng.oos_mask = (uint8_t)(eng.oos_mask | (1u << slot));
		eng.oos_at[slot] = now;
	}
	return false;
}

// A net control: whether msgnum is one of the SILENCE tries sent to eng.sil.id
static bool sil_num(uint32_t msgnum)
{
	for (uint8_t i = 0; i < eng.sil.tries && i < SIL_TRIES; i++)
		if (eng.sil.nums[i] == msgnum && msgnum != 0)
			return true;
	return false;
}

// A net control: whether msgnum is one of the ZEROIZE or WIPE tries sent to eng.zz.id
static bool zz_num(uint32_t msgnum)
{
	for (uint8_t i = 0; i < eng.zz.tries && i < ZZ_TRIES; i++)
		if (eng.zz.nums[i] == msgnum && msgnum != 0)
			return true;
	return false;
}

// A net control: a wipe or a silence shown as unanswered still listened for (LATE_MS after its last try's wait)
static bool zz_late(uint32_t now)
{
	return eng.zz.state == UI_ZZ_NO_ANSWER && (uint32_t)(now - eng.zz.ack_by) < LATE_MS;
}

static bool sil_late(uint32_t now)
{
	return eng.sil.state == UI_SIL_NO_ANSWER && (uint32_t)(now - eng.sil.ack_by) < LATE_MS;
}

// Sanitize the net: which of the members kept as not answering src is (its index), while a late WIPED from it still
// counts (the run going on, or LATE_MS after it ended); -1 none
static int wn_late(uint32_t src, uint32_t now)
{
	if (src == 0 || !(eng.wn.on || (eng.wn.tried && (uint32_t)(now - eng.wn.ended_at) < LATE_MS)))
		return -1;
	unsigned kept = eng.wn.failed < UI_WN_SHOW ? eng.wn.failed : UI_WN_SHOW;
	for (unsigned j = 0; j < kept; j++)
		if (eng.wn.no_ans[j] == src)
			return (int)j;
	return -1;
}

static bool wn_num(int j, uint32_t msgnum)
{
	for (unsigned i = 0; i < ZZ_TRIES; i++)
		if (msgnum != 0 && eng.wn.no_nums[j][i] == msgnum)
			return true;
	return false;
}

// ... its WIPED came: wiped, not failed. The last one so, soon after the run ended: this radio's own wipe, as when every
// member answered at once (wn_step); later the operator may be using this radio, so it is only counted
static void wn_got_late(int j, uint32_t now)
{
	unsigned kept = eng.wn.failed < UI_WN_SHOW ? eng.wn.failed : UI_WN_SHOW;
	for (unsigned k = (unsigned)j; k + 1u < kept; k++) {
		eng.wn.no_ans[k] = eng.wn.no_ans[k + 1u];
		memcpy(eng.wn.no_nums[k], eng.wn.no_nums[k + 1u], sizeof eng.wn.no_nums[k]);
	}
	eng.wn.no_ans[kept - 1u] = 0;
	memset(eng.wn.no_nums[kept - 1u], 0, sizeof eng.wn.no_nums[kept - 1u]);
	eng.wn.failed--;
	eng.wn.wiped++;
	if (!eng.wn.on && eng.wn.tried && eng.wn.failed == 0 && (uint32_t)(now - eng.wn.ended_at) < WN_GRACE_MS)
		(void)ui_svc_net_wipe_net_self();
}

static void tek_job(void *ctx)
{
	(void)ctx;
	// Never an all-zero key: the TEK was wiped while this job waited (the emergency wipe, zeroize_otar_hook)
	eng.tek_ok = !crypto_equal(eng.tek, zero, OTAR_KEY_LEN) &&
		     codeplug_traffic_key_set(eng.tek_system, DMR_AES_ALG_AES256, eng.tek_kid, eng.tek, OTAR_KEY_LEN);
	eng.tek_done = true;
	eng.tek_job = false;
}

// A member: a REKEY from its net control (7.1)
static uint32_t authority(void);

// A member: net control src answered its HELLO with a key this radio holds or has now stored (9): asked no more. Not
// for an answer it refused: it goes on asking, and its Net screen goes on saying so
static void hello_got(uint32_t src)
{
	if (eng.hello.on && src == eng.hello.to) {
		eng.hello.on = false;
		eng.hello.asked = false;
		eng.hello_differ = false;
		eng.time_ask = false;
		eng.hello.state = UI_HELLO_GOT;
		eng.auto_n = 0;		// a key came of asking: the next ask by itself waits the short gap again (auto_req)
	}
}

// A member: a key from net control src stored or held already. A member told it was held (46) isn't any more, from
// whichever net control and whether or not it still asks (a check-in may have stopped asking; found in review)
static void hello_key(uint32_t src)
{
	if (eng.hello.state == UI_HELLO_HELD) {
		eng.hello.on = false;
		eng.hello.asked = false;
		eng.hello.state = UI_HELLO_GOT;
	}
	hello_got(src);
}

// A member: a HELLO asking for the time (OTAR_HELLO_TIME, 48.1), once the ACK has gone
static void time_ask_start(uint32_t now)
{
	eng.time_ask = true;
	if (!eng.hello.on || (int32_t)(eng.hello.due - (now + ACK_WAIT_MS)) < 0) {
		eng.hello.on = true;
		eng.hello.n = 0;
		eng.hello.due = now + ACK_WAIT_MS;
	}
}

__attribute__((noinline)) static void on_rekey(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	rekey_t *rk = eng.rk;
	// Two rekeys at once (10): the authority's key is the net's, and between two backup net controls' keys the
	// better-ranked one's. A net control with a run of its own open takes only the REKEY of the authority or of a net
	// control ranked above it, once its own key is its next keyset, and its run ends when it does (below). Until then,
	// and for any other net control's, it doesn't answer: the sender shows "no answer" and tries again. So the
	// authority never gives way, and of two backup net controls' runs with the authority off the air the
	// better-ranked one's goes on: the other gives way when that run's REKEY reaches it
	bool auth = src == authority();
	if (!nc_ok(src, &nc) || eng.tek_due || eng.tek_job ||
	    eng.ros_due || eng.out_len != 0 ||
	    (rk != NULL && ((!auth && nc.rank >= n->rank) || !rk->armed || rk->cancel || rk->now)))
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t m;
	if (!otar_open(msg, len, &a, eng.ukek, eng.kmac, &m) || m.net_id != n->net_id) {
		crypto_wipe(&m, sizeof m);
		return;
	}
	// An old message number: a replay (a net control's retry always has a new one). Never ACKed: at most the
	// rate-limited "old message number" (fresh_or_tell), so a recording can't make this radio transmit at will
	if (!fresh_or_tell(v, n, src, m.msgnum, now)) {
		crypto_wipe(&m, sizeof m);
		return;
	}
	// A better-ranked backup net control's settles two runs under one number only: its key under another number, or
	// flagged now, is not what this radio's run gives way to (unanswered, as before)
	if (rk != NULL && !auth && (m.keyset != rk->keyset || (m.flags & OTAR_RK_NOW))) {
		crypto_wipe(&m, sizeof m);
		return;
	}
	// No TIME came with this rekey: the net control holds this radio's clock GPS. One that isn't (set by hand since,
	// the HELLO that said so lost or played back) asks for the time, once the key is taken (time_ask_start, 48.1)
	bool ask_time = (m.flags & (OTAR_RK_CLOCK | OTAR_RK_NO_TIME)) == (OTAR_RK_CLOCK | OTAR_RK_NO_TIME) &&
			!(v->otar.clock_ok && v->otar.clock_src == UTC_SRC_GPS);
	memset(&eng.ack, 0, sizeof eng.ack);
	eng.ack.net_id = n->net_id;
	eng.ack.keyset = m.keyset;
	eng.ack.ckr = m.ckr;
	eng.ack.echo = m.msgnum;
	eng.ack_to = src;
	(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, m.tek, OTAR_KEY_LEN, eng.ack.kcv);
	const radio_otar_view_t *o = &v->otar;
	bool now_ks = (m.flags & OTAR_RK_NOW) != 0;
	// The authority's reset (7.12): this radio joined by key fill a few minutes ago, so its own keyset numbers belong to
	// an earlier membership (a silent revoke's throwaway key, numbered above the net's); the net's active keyset is
	// taken whatever its number. Never later: an older keyset can't be pushed on a radio that is a member
	bool reset = now_ks && (m.flags & OTAR_RK_RESET) != 0 && auth && eng.joined_at != 0 &&
		     (uint32_t)(now - eng.joined_at) < OTAR_RESET_MS && m.keyset != 0 && m.keyset <= 0xFFFFu;
	bool at_next = o->has_next && m.keyset == o->next_keyset;
	bool at_active = now_ks && m.keyset == o->keyset;
	// A resend of a keyset this radio holds: the same number, the same key ID and the same key (its check value)
	uint8_t have[KCV_LEN];
	bool held = !reset && ((at_next && o->next_kid == m.kid) || (at_active && o->kid == m.kid)) &&
		    key_kcv(o->system, m.kid, have) && memcmp(have, eng.ack.kcv, KCV_LEN) == 0;
	bool keep = false;
	uint8_t res = OTAR_ACK_STORED;	// stays so: the key is taken
	if (!o->on) {
		res = OTAR_ACK_NOT_MANAGED;
	} else if (m.changeover >= 0x1000000u) {
		res = OTAR_ACK_REFUSED;	// past the radio's 24-bit changeover (31 years): it would wrap
	} else if (now_ks && n->rank != 0 && nc.rank >= n->rank) {
		// Flagged now (and with it drop or reset): this radio changes over at once, to a key maybe nobody else holds
		// (a silent revoke's, 7.12). A net control takes that only from one ranked above it, as a wipe (7.5): net
		// control 4 can't cut net control 1 off the net. A member takes it from any net control; a REKEY that is not
		// flagged now, from any net control too
		res = OTAR_ACK_REFUSED;
	} else if (m.keyset > OTAR_KS_MAX) {
		res = OTAR_ACK_REFUSED;	// no keyset number: they are 16 bits and go round (36)
	} else if (reset) {
		// taken
	} else if (held) {
		res = OTAR_ACK_HELD;
		// The net's active key flagged now, and this radio holds it as its next: it missed the changeover by hand.
		// Change over now (9)
		if (now_ks && at_next)
			radio_req_otar(RADIO_OTAR_NOW, 0);
		// The next keyset sent again with another changeover: the net control moved the change (Move the change, 7.9)
		else if (at_next && m.changeover != o->changeover)
			radio_req_otar(RADIO_OTAR_NEXT_AT, m.kid | (m.changeover << 8));
	} else if (at_next) {
		// Another key under the number of the next keyset this radio holds: two net controls sent a new key at once
		// (10). The authority's replaces the one held, whoever's that was, so every radio ends on the same key. With
		// the authority off the air, a backup net control's replaces one that came from a net control ranked below
		// it (kept with the next keyset in the settings, OTAR_F_BY_MASK; this radio's own run's key is its own
		// rank's): the better-ranked backup's key is the net's. Any other is refused, and that net control sees
		// "refused" until it has taken the better key itself. Until 2026-11-29 who sent the key was kept in RAM: a
		// member that restarted between two backups' runs refused the better key and was alone on the other at
		// the switch (36). Not flagged now, it can't have the active key's ID: that record would be overwritten
		uint8_t by = rk != NULL ? n->rank : (uint8_t)((SETTINGS_FIELD(otar.flags) & OTAR_F_BY_MASK) >> OTAR_F_BY_SHIFT);
		if (!now_ks && m.kid == o->kid)
			res = OTAR_ACK_REFUSED;
		else if (!(auth || (by != 0 && nc.rank < by)))
			res = rk == NULL ? OTAR_ACK_ROSTER : OTAR_ACK_REFUSED;	// maybe the take over this radio missed
	} else if (at_active || (now_ks && o->has_next && ks_newer(m.keyset, o->keyset) && ks_newer(o->next_keyset, m.keyset))) {
		// The net's active key (flagged now) from the authority, and this radio's active keyset has that number with
		// another key (it took another net control's and changed over to it, 10), or is behind while it already
		// holds the key of an open run as its next (the run's REKEY reached it before its HELLO, 32). Taken as the
		// active keyset under that number; a next keyset above it stays, so the radio changes over with the net.
		// Never to a lower number, and from the authority alone: any other net control's is old, as it was
		if (!auth || rk != NULL)
			res = at_active && o->kid == m.kid ? OTAR_ACK_REFUSED : OTAR_ACK_OLD;
		else
			reset = keep = true;
	} else if (!ks_newer(m.keyset, o->keyset) || (o->has_next && ks_newer(o->next_keyset, m.keyset))) {
		// Keyset numbers only go up (7.1): never back to an older key. Round the ring (36): after 65535 comes 2,
		// which is newer than 65535
		res = OTAR_ACK_OLD;
	} else if ((otar_ks_ahead((uint16_t)m.keyset, o->keyset) > KEYSET_STEP_MAX && !(now_ks && auth)) ||
		   (!now_ks && (m.kid == o->kid || (o->has_prev && m.kid == o->prev_kid)))) {
		// Too far ahead (one sender could park the net on a number nobody else reaches), or a key ID in use: the
		// active key's record would be overwritten before the changeover (7.1). The authority's catch-up (flagged now)
		// is the net's own number however far: a radio off through many rekeys, or cleared and joined again, takes it
		// (found on air: a rejoined radio on keyset 1 refused the net's 12 and never caught up).
		// Flagged now, the key ID may be the one this radio's active or previous keyset names: key IDs are one
		// octet and come round again after 255 rekeys, and a radio back after that holds a stale key under the ID
		// the net uses now. The higher keyset number says the key is new; the record is replaced and the radio
		// changes over to it at once. Until 2026-11-28 it refused, and stayed off the net until the next rekey
		res = OTAR_ACK_REFUSED;
	}
	if (res == OTAR_ACK_STORED) {
		// This radio's own run gives way to the authority's key (10): it would send a key the members now refuse
		if (rk != NULL) {
			run_mark(false, 0, now);
			rk_free();
		}
		// Stored by the housekeeping task, then made the next keyset, then ACKed (engine_tick)
		memcpy(eng.tek, m.tek, OTAR_KEY_LEN);
		eng.tek_system = o->system;
		eng.tek_kid = m.kid;
		eng.tek_at = m.changeover;
		eng.tek_ks = m.keyset;
		eng.tek_now = now_ks;
		eng.tek_drop = now_ks && (m.flags & OTAR_RK_DROP) != 0;
		eng.tek_reset = keep ? 2u : reset ? 1u : 0u;
		eng.tek_done = false;
		eng.tek_due = true;
		eng.tek_by = auth || nc.rank > 7u ? 0u : nc.rank;	// whose key the next keyset is (above; tek_stored)
		crypto_wipe(&m, sizeof m);
		if (ask_time)
			time_ask_start(now);
		return;
	}
	// The authority's active key (flagged now) that this radio's keyset looks far ahead of: this radio missed 32,767
	// rekeys or more, and can't take it (36). It stops asking and says it must join again; until 2026-11-30 it went on
	// showing "Requesting rekey"
	if (res == OTAR_ACK_OLD && auth && now_ks && n->rank == 0 && m.keyset <= OTAR_KS_MAX &&
	    ks_far_ahead(o->keyset, (uint16_t)m.keyset)) {
		eng.hello.on = false;
		eng.hello.asked = false;
		eng.hello.state = UI_HELLO_REJOIN;
	}
	crypto_wipe(&m, sizeof m);
	if (res == OTAR_ACK_HELD) {
		hello_key(src);		// the answer to its HELLO (9); a key it refuses isn't one: it asks again
		if (ask_time)
			time_ask_start(now);
	}
	eng.ack.result = res;
	otar_note_dbg(OTAR_DBG_RK, res);	// traced (otar_api.h)
	eng.ack.msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, &eng.ack);
}

// A member: a WITHDRAW from a net control (7.9): the next keyset it names dropped and its key erased, before the
// changeover. ACK DROPPED once that keyset is not held (also when it never was: what the net control wants is true);
// REFUSED when this radio's next keyset under that number is another key; OLD when it is already the active one (too
// late: the radio changed over)
__attribute__((noinline)) static void on_withdraw(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						  const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	// From the authority alone (net control 1 until a take over): only it cancels (ui_svc_net_cancel_change)
	if (!nc_ok(src, &nc) || src != authority() ||
	    eng.tek_due || eng.tek_job || eng.ros_due || eng.out_len != 0 || eng.wda.on)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	hello_got(src);		// the answer to its HELLO (9)
	uint32_t ks = m->keyset, echo = m->msgnum;
	uint8_t kid = m->kid, result;
	if (!v->otar.on)
		result = OTAR_ACK_NOT_MANAGED;
	else if (v->otar.has_next && v->otar.next_keyset == ks)
		result = v->otar.next_kid == kid ? OTAR_ACK_DROPPED : OTAR_ACK_REFUSED;
	else if (v->otar.keyset == ks)
		result = OTAR_ACK_OLD;
	else
		result = OTAR_ACK_DROPPED;
	if (result == OTAR_ACK_DROPPED && v->otar.has_next && v->otar.next_keyset == ks) {
		// Answered once the radio task has dropped it (wd_answer): its clock might change it over first
		radio_req_otar(RADIO_OTAR_DROP_NEXT, kid);
		crypto_wipe(m, sizeof *m);
		eng.wda.on = true;
		eng.wda.kid = kid;
		eng.wda.tries = 1;
		eng.wda.ks = ks;
		eng.wda.echo = echo;
		eng.wda.to = src;
		eng.wda.by = now + WD_WAIT_MS;
		return;
	}
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->keyset = ks;
	m->ckr = 1;		// a keyset's answer (CKR 0 is a roster entry's, 7.2)
	m->result = result;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, m);
}

// A member: the WITHDRAW's answer once the radio task has acted (on_withdraw): DROPPED when the keyset is gone, OLD when
// it became the active one (changed over by the clock first); asked again, then REFUSED, when it stays
static __attribute__((noinline)) void wd_answer(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint8_t result;
	if (v->otar.keyset == eng.wda.ks)
		result = OTAR_ACK_OLD;
	else if (!(v->otar.has_next && v->otar.next_keyset == eng.wda.ks))
		result = OTAR_ACK_DROPPED;
	else if ((int32_t)(now - eng.wda.by) < 0)
		return;
	else if (eng.wda.tries < WD_TRIES) {
		radio_req_otar(RADIO_OTAR_DROP_NEXT, eng.wda.kid);
		eng.wda.tries++;
		eng.wda.by = now + WD_WAIT_MS;
		return;
	} else
		result = OTAR_ACK_REFUSED;
	eng.wda.on = false;
	if (!pair_get(v->dmr.own_id, eng.wda.to, n->net_id))
		return;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->keyset = eng.wda.ks;
	m->ckr = 1;
	m->result = result;
	m->echo = eng.wda.echo;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, eng.wda.to, eng.kmac, otar_ack_build, m);
	crypto_wipe(m, sizeof *m);
}

// The best-ranked net control not revoked on this radio's roster (0: none)
// The best-ranked net control not revoked (its rank in *rank), from one walk; kept until the roster changes
// (codeplug_kv_serial) and at most AUTH_KEEP_MS. Asked many times a screen draw (the Net screen's rows, the engine):
// until 2026-11-29 each asked walked the codeplug area once per member, and on a net of six with a roster run going on
// the UI task stayed in flash reads past the watchdog (found on the bench: the net control restarted while an ID was
// typed into Add to roster)
#define AUTH_KEEP_MS	2000u
static struct {
	bool ok;
	uint8_t serial, rank;
	uint32_t id, at;
} auth_c;

static bool auth_scan(const otar_member_t *m, void *ctx)
{
	(void)ctx;
	if (m->rank != 0 && !(m->flags & OTAR_M_REVOKED) && (auth_c.rank == 0 || m->rank < auth_c.rank)) {
		auth_c.rank = m->rank;
		auth_c.id = m->id;
	}
	return true;
}

static uint32_t authority_rank(uint8_t *rank)
{
	uint8_t s = codeplug_kv_serial();
	uint32_t now = hal_millis();
	if (!auth_c.ok || auth_c.serial != s || (uint32_t)(now - auth_c.at) >= AUTH_KEEP_MS) {
		auth_c.rank = 0;
		auth_c.id = 0;
		(void)otar_roster_each(auth_scan, NULL);
		auth_c.serial = s;
		auth_c.at = now;
		auth_c.ok = true;
	}
	if (rank != NULL)
		*rank = auth_c.rank;
	return auth_c.id;
}

static uint32_t authority(void)
{
	return authority_rank(NULL);
}

// A ROSTER (7.5) from a net control: one roster entry, stored (net.member, the housekeeping task), then ACKed. Refused:
// an entry that would change a net control of higher rank than the sender's (a take over is asked, otar.md 10), or
// would revoke this radio from a net control not above it. An entry for this radio sets its rank; one revoking it
// makes the radio show Removed from the net
static __attribute__((noinline)) void on_roster(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!nc_ok(src, &nc) || eng.tek_due || eng.tek_job ||
	    eng.ros_due || eng.out_len != 0 || net.want_put || net.job_running)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	memset(&eng.ack, 0, sizeof eng.ack);
	eng.ack.net_id = n->net_id;
	eng.ack.rank = n->rank;
	eng.ack.echo = m->msgnum;
	eng.ack_to = src;
	otar_member_t *e = &eng.ros_e, *old = &eng.ros_d;
	bool ok = otar_member_unpack(m->rec, OTAR_ROSTER_REC, e) && e->id != 0;
	if (ok) {
		e->flags &= XP_M_SENT;	// a net control's own flags are never taken from another
		otar_fingerprint(e->pub, eng.ack.kcv);
	}
	bool found = ok && otar_roster_find(e->id, old);
	if (found)
		e->flags |= (uint8_t)(old->flags & OTAR_M_DSLOT);	// this radio's own note (60)
	bool same = found && old->rank == e->rank && old->flags == e->flags && memcmp(old->pub, e->pub, X25519_LEN) == 0;
	bool higher = found && !same && old->rank != 0 && old->rank < nc.rank;
	// A lower net control saying a higher one is lost: revoking it, nothing else changed. Asked on this radio
	bool takeover = higher && e->rank == old->rank && (e->flags & OTAR_M_REVOKED) && !(old->flags & OTAR_M_REVOKED) &&
			memcmp(old->pub, e->pub, X25519_LEN) == 0;
	bool self_out = ok && e->id == v->dmr.own_id && (e->flags & OTAR_M_REVOKED);
	// Ranks (otar.md 10): no entry ranked above its sender, no change to the sender's own entry, and only net
	// control 1 gives or changes a rank. So a backup net control can't make itself net control 1, or add one, and
	// then revoke the real one without the question a take over asks
	// A take over's own entry is ranked above its sender by its nature (the lost net control): it is asked about, not
	// refused. Until 2026-11-30 this rule (2026-11-24) refused it, and no member that missed a take over ever learnt
	// of it (found on air)
	bool above = ok && !takeover && e->rank != 0 && e->rank < nc.rank;
	bool own = ok && e->id == src && !same;
	// The authority is the best-ranked net control not revoked (net control 1 until a take over): only it gives or
	// changes ranks, adds entries or changes a public key. And nobody un-revokes over the air: a radio revoked stays
	// so until it joins again (otar.md 10, 23.2)
	bool auth = src == authority();
	bool rank_set = ok && !same && !auth && ((found && old->rank != e->rank) || (!found && e->rank != 0));
	bool new_or_key = ok && !auth && (!found || memcmp(old->pub, e->pub, X25519_LEN) != 0);
	// A revoked radio comes back only as a new radio: joined again in person, with a new key pair, and sent by the
	// authority (otar.md 43.8). Its old key stays revoked, so a lost radio is never let back over the air. Until
	// 2026-12-10 every member refused a radio that joined again: its name, roster entry and pair keys never reached them
	bool rejoined = found && auth && memcmp(old->pub, e->pub, X25519_LEN) != 0;
	bool unrevoke = found && (old->flags & OTAR_M_REVOKED) && !(e->flags & OTAR_M_REVOKED) && !rejoined;
	// The entry's name (otar.md 45): from the authority alone, as ranks, and only a name that changes what this radio
	// holds (none held and none sent is the same). Another net control's, or the 55-octet form, leaves it as it is
	bool name_new = false;
	if (ok && auth && m->has_name) {
		char held[OTAR_NAME_LEN + 1];
		int hl = otar_name_get(e->id, held);
		name_new = hl < 0 ? m->name[0] != 0 : strcmp(held, m->name) != 0;
	}
	if (!ok || (higher && !takeover) || above || own || rank_set || new_or_key || unrevoke ||
	    (self_out && n->rank != 0 && nc.rank >= n->rank)) {
		eng.ack.result = OTAR_ACK_REFUSED;
	} else if (takeover) {
		if (!eng.pend.on || eng.pend.e.id == e->id) {
			eng.pend.on = true;
			eng.pend.from_rank = nc.rank;
			eng.pend.e = *e;
		}
		eng.ack.result = OTAR_ACK_ASKED;
	} else if (same && !name_new) {
		eng.ack.result = OTAR_ACK_HELD;
	} else {
		net.member = *e;	// stored by the housekeeping task, then ACKed (engine_tick)
		net.name_put = name_new;
		memcpy(net.name, m->name, sizeof net.name);
		net.put_done = false;
		net.want_put = true;
		eng.ros_due = true;
		if (e->flags & OTAR_M_REVOKED)
			rk_drop_id(e->id);	// out of this radio's own rekey run at once, before the entry is even stored
		return;
	}
	eng.ack.msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, &eng.ack);
}

// Where a MOVE (7.13) takes this radio: a DMR AES channel on the managed system and on the net's key (CKR 1, the only one
// the net rekeys) with the net channel's frequencies, color code and timeslot, the one on view first. Never a clear
// channel, one under other keys, or one whose key reference is another CKR (a key ID 1 to 3: no key there, found on air
// 2026-11-29, a repeater channel on key ID 1 showed NO KEY on the net control): the radio would talk in the clear, or
// not be heard. 0: none
static uint16_t move_find(const radio_view_t *v, const otar_chan_t *c)
{
	static channel_t ch;	// large: not on the UI task's stack
	if (!v->otar.on)
		return 0;
	uint8_t ts = (c->cc_ts & OTAR_CHAN_TS2) ? 2u : 1u, cc = (uint8_t)(c->cc_ts & 0x0Fu);
	uint16_t count = codeplug_channel_count();
	for (uint32_t k = 0; k <= count; k++) {
		uint16_t num = (uint16_t)(k == 0 ? (v->vfo ? 0u : v->channel_number) : k);
		if (num == 0 || (k != 0 && num == v->channel_number && !v->vfo) || !codeplug_channel_used(num) ||
		    !codeplug_channel(num, &ch))
			continue;
		if (ch.mode == RADIO_MODE_DMR && ch.kind == CODEPLUG_KIND_DMR_AES && ch.system == v->otar.system &&
		    ch.aes_ref != 0 && otar_ckr(ch.aes_ref) == 1u && ch.rx_hz == c->rx_hz && ch.tx_hz == c->tx_hz &&
		    ch.color_code == cc &&
		    ch.timeslot == ts)
			return num;
	}
	return 0;
}

// No channel for a MOVE here (7.13): this radio makes one, so every member follows the net (found on the bench
// 2026-12-10: a member without the new channel stayed behind, and missed the next rekey). move_from picks what it copies
// when the MOVE comes (its ACK says MOVING), move_make writes it once the ACK is out, outside the receive path's deep
// stack. The copy: the radio's first DMR AES channel on the managed system and the net's key (contact, power and key
// reference kept) with the net channel's name, frequencies, color code and timeslot, added at the end of the zone in
// use (left in no zone when that is full or the radio is in the VFO: the banner then says so). The user can go
// elsewhere afterwards. 0: none to copy (keys not managed here), no free channel number, or the flash write failed
static channel_t mk_ch;	// large: not on the UI task's stack
static uint16_t move_from(const radio_view_t *v, const otar_chan_t *c)
{
	if (!v->otar.on || c->rx_hz == 0 || c->tx_hz == 0 || codeplug_free_channel() == 0)
		return 0;
	uint16_t count = codeplug_channel_count();
	for (uint16_t k = 1; k <= count; k++) {
		if (codeplug_channel_used(k) && codeplug_channel(k, &mk_ch) && mk_ch.mode == RADIO_MODE_DMR &&
		    mk_ch.kind == CODEPLUG_KIND_DMR_AES && mk_ch.system == v->otar.system && mk_ch.aes_ref != 0 &&
		    otar_ckr(mk_ch.aes_ref) == 1u)
			return k;
	}
	return 0;
}

static __attribute__((noinline)) uint16_t move_make(bool vfo, uint16_t zone, uint16_t from, const otar_chan_t *c)
{
	static zone_t z;
	uint16_t num = codeplug_free_channel();
	if (num == 0 || !codeplug_channel(from, &mk_ch))
		return 0;
	memset(mk_ch.name, 0, sizeof mk_ch.name);
	for (unsigned i = 0; i < OTAR_CHAN_NAME && c->name[i] != 0 && (uint8_t)c->name[i] != 0xFFu; i++)
		mk_ch.name[i] = c->name[i];
	if (mk_ch.name[0] == 0)
		memcpy(mk_ch.name, "NET", 4);
	mk_ch.rx_hz = c->rx_hz;
	mk_ch.tx_hz = c->tx_hz;
	mk_ch.color_code = (uint8_t)(c->cc_ts & 0x0Fu);
	mk_ch.timeslot = (c->cc_ts & OTAR_CHAN_TS2) ? 2u : 1u;
	if (!codeplug_set_channel(num, &mk_ch))
		return 0;
	if (!vfo && codeplug_zones_stored() && codeplug_zone(zone, &z) && z.count < codeplug_zone_capacity()) {
		z.channels[z.count++] = num;
		(void)codeplug_set_zone(zone, &z);
	}
	return num;
}

// move_make on the housekeeping task (storage_job_post): the codeplug's channel and zone writes go some 1.7 KB deep,
// more than the UI task's stack has left under ui_svc_net_tick (the AT-D578UV III, the DB25-D and the MD-380 ran
// over). The UI waits for it (move_tick); mk_ch is the job's until it is done (on_netchan takes no NETCHAN meanwhile)
static void move_job(void *ctx)
{
	(void)ctx;
	eng.mv.num = move_make(eng.mv.vfo, eng.mv.zone, eng.mv.from, &eng.mv.chan);
	eng.mv.from = 0;
	eng.mv.job = 2u;
}

// A NETCHAN (7.8) from a net control: the net's channel, stored and ACKed. Taken only from the authority (the
// best-ranked net control not revoked, 10), as ranks are: a backup net control can't move where the net is shown
static __attribute__((noinline)) void on_netchan(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						 const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!nc_ok(src, &nc) || eng.out_len != 0 || eng.mv.job != 0u)
		return;		// (a move's channel being made: mk_ch and eng.mv are move_job's; the net control asks again)
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	bool auth = src == authority();
	uint8_t result = auth ? OTAR_ACK_STORED : OTAR_ACK_REFUSED;
	if (auth) {
		chan_put(&m->chan, now);
		if (m->has_sched)
			msched_put(m->sched, m->sched_at, now);	// the key check-in goes by it (44)
		if (m->type == OTAR_MOVE) {	// 7.13: go there once the ACK is out
			eng.mv.num = move_find(v, &m->chan);
			eng.mv.from = eng.mv.num == 0 ? move_from(v, &m->chan) : 0u;
			eng.mv.chan = m->chan;
			memcpy(eng.mv.name, m->chan.name, OTAR_CHAN_NAME);
			eng.mv.name[OTAR_CHAN_NAME] = 0;
			eng.mv.due = true;
			result = eng.mv.num != 0 || eng.mv.from != 0 ? OTAR_ACK_MOVING : OTAR_ACK_NO_CHANNEL;
			// The move says where the net went, and why this radio stays when it does: "Off the net channel" isn't
			// said over it (away_tick)
			eng.away = 2;
			eng.away_at = now;
		}
	}
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = result;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, m);
}

// The net's policy taken from its authority (otar.md 58.4): the rules, and the PIN on a net control (dropped on a
// member, and on a net control sent none). A radio silence a net control holds becomes the user's once remote silence
// is off: the net control could no longer end it
static void pol_take(const otar_msg_t *m, uint8_t own)
{
	otar_policy_t p = *pol_cur();
	p.flags = (uint8_t)(m->flags & OTAR_POL_FLAGS);
	int co = otar_policy_co_of(m->pol.co_min);
	if (co >= 0)
		p.co = (uint8_t)co;	// a delay this build doesn't know keeps the one it has
	p.xp = m->pol.xp;
	if (own != 0 && m->has_pin) {
		if (!p.pin_set || memcmp(p.hash, m->pol.hash, OTAR_PIN_HASH_LEN) != 0)
			p.wrong = 0;	// a new PIN: its tries start again
		p.pin_set = true;
		memcpy(p.salt, m->pol.salt, OTAR_PIN_SALT_LEN);
		memcpy(p.hash, m->pol.hash, OTAR_PIN_HASH_LEN);
	} else {
		p.pin_set = false;
		p.wrong = 0;
		memset(p.salt, 0, sizeof p.salt);
		memset(p.hash, 0, sizeof p.hash);
	}
	uint8_t a[OTAR_POLICY_REC], b[OTAR_POLICY_REC];
	otar_policy_pack(&p, a);
	otar_policy_pack(pol_cur(), b);
	if (memcmp(a, b, sizeof a) != 0)
		pol_store(&p);	// saved only when it changed: the policy after every HELLO's answer costs no flash
	crypto_wipe(&p, sizeof p);
	if ((m->flags & OTAR_POL_NO_SILENCE) && (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_BY_NC)) {
		settings_t *st = settings_begin();
		st->otar_sil &= (uint8_t)~SETTINGS_OSIL_BY_NC;
		settings_end(hal_millis());
	}
	// Remote stun off: no net control could revive a radio stunned now, so it is revived (otar.md 65.5)
	if ((m->flags & OTAR_POL_NO_STUN) && stun_bit())
		stun_set(false);
}

// A POLICY (58.4) from a net control: taken from the authority alone, as the net's channel is (7.8), and ACKed
static __attribute__((noinline)) void on_policy(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!nc_ok(src, &nc) || eng.out_len != 0)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now)) {
		crypto_wipe(m, sizeof *m);
		return;
	}
	bool auth = src == authority();
	if (auth)
		pol_take(m, n->rank);
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = auth ? OTAR_ACK_STORED : OTAR_ACK_REFUSED;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_ack_build, m);
}

// A member: the ROSTER entry stored (or not): this radio's own rank when it was the entry, then the ACK
static __attribute__((noinline)) void ros_stored(const radio_view_t *v, uint32_t now)
{
	eng.ros_due = false;
	eng.ack.result = net.put_ok ? OTAR_ACK_STORED : OTAR_ACK_STORE_FAILED;
	bool removed = false;
	if (net.put_ok && net.member.id == v->dmr.own_id && net.member.rank <= OTAR_RANK_MAX) {
		settings_t *st = settings_begin();
		st->otar_net.rank = net.member.rank;
		if (net.member.flags & OTAR_M_REVOKED) {
			// Removed from the net: its key pair goes now, not at a Leave the user may never choose, and is scrubbed
			// from the settings ring as at a Leave. The ACK below is under the pair keys already worked out; from
			// here this radio can open nothing of the net's and a later read of its flash gives no pair key. It
			// stays "Removed from the net" until it leaves; joining again makes a new key pair, as it always did
			st->otar_net.flags |= OTAR_NET_REMOVED | OTAR_NET_SCRUB;	// the scrub owed from this save on (36)
			crypto_wipe(st->otar_net.priv, sizeof st->otar_net.priv);
			memset(st->otar_run, 0, sizeof st->otar_run);
			net.want_scrub = SCRUB_TRIES;
			net.scrub_at = now;
			removed = true;
			radio_req_otar(RADIO_OTAR_FORGET, 0);	// ... and the net's keys (39)
		}
		settings_end(now);
	}
	net.page_ok = false;
	eng.ack.msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, eng.ack_to, eng.kmac, otar_ack_build, &eng.ack);
	eng.pair_ok = false;	// a public key may have changed: the pair keys are worked out again
	// Removed: the ACK above was the last use of the pair keys. They go from RAM with the octets of the private key
	// the fingerprint is kept by, and a rekey run of this radio's own (a backup net control's) with its key
	if (removed) {
		eng_scrub();
		rk_free();
	}
}

// ZEROIZE (7.5) from a net control on the roster: this radio's keys wiped (Clear all keys, then a restart), only when
// its Remote wipe is on and the sender ranks above it. Answered either way: WIPED, built and sent first, then the wipe
// (engine_tick, once the transport has let it go); REFUSED when the wipe is off or the sender doesn't rank above it
// type: ZEROIZE, WIPE (the whole radio, 7.10) or KILL (the whole radio, then dead until a PC writes a codeplug, 65.3)
static __attribute__((noinline)) void on_zeroize(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						 const otar_net_t *n, uint32_t now, uint8_t type)
{
	const bool whole = type != OTAR_ZEROIZE, kill = type == OTAR_KILL;
	otar_member_t nc;
	if (eng.zz_wipe || !nc_ok(src, &nc))
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || m->target != v->dmr.own_id ||
	    !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	// A net control is wiped only by one above it (7.5)
	bool wipe = CONFIG_ZEROIZE && may_zeroize() && !(n->rank != 0 && nc.rank >= n->rank);
	nl_add(UI_NL_WIPED, src, (uint16_t)((whole ? 1u : 0u) | (kill ? 2u : 0u) | (wipe ? 0u : 0x100u)));	// 0x100: refused
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = !wipe ? OTAR_ACK_REFUSED : kill ? OTAR_ACK_KILLED : OTAR_ACK_WIPED;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	if (!wipe) {
		if (eng.out_len == 0)
			out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
		return;
	}
	// Wiping: the ACK takes the place of any message waiting (none matters now). From here the engine keeps only that
	// ciphertext: the pair keys, a TEK being stored, a rekey run's key go at once, and nothing else is taken or sent
	// until the wipe starts
	// The wipe is owed from here, over a power cut too: marked in the settings, saved at the next poll, and the ACK
	// held until the mark is in the flash (zz_held). A radio that starts with the mark wipes then (zz_boot)
	settings_t *st = settings_begin();
	st->otar_wipe_pend = whole ? 2u : 1u;
	st->zz_why = SETTINGS_WHY_NET;	// said at the next start (zeroize.md 4.7)
	if (kill)
		st->otar_sil |= SETTINGS_OSIL_KILLED;	// dark from now; kept through the wipe (zeroize.c) and a power cut
	settings_end_soon(now);
	eng.zz_hold = true;
	eng.zz_hold_by = now + ZZ_SAVE_MS;
	out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
	if (eng.out_len == OTAR_ACK_LEN) {
		memcpy(eng.zz_ack, eng.out, OTAR_ACK_LEN);	// the same message again: the net control takes one
		eng.zz_ack_to = src;
		eng.zz_again = 1;
	}
	crypto_wipe(m, sizeof *m);
	crypto_wipe(eng.ukek, sizeof eng.ukek);
	crypto_wipe(eng.kmac, sizeof eng.kmac);
	eng.pair_ok = false;
	crypto_wipe(eng.tek, sizeof eng.tek);
	eng.tek_due = false;
	crypto_wipe(&eng.ack, sizeof eng.ack);
	rk_free();
	eng.zz_wipe = true;
	eng.zz_whole = whole;	// WIPE (7.10): the codeplug too
	eng.zz_wipe_by = now + ZZ_SEND_MS;
}

// SILENCE (7.11) from a net control on the roster: radio silence on or off, only when its Remote silence is on and the
// sender ranks above it. On: SILENT answered first, then silence (engine_tick, once the transport has let it go: an
// answer isn't sent under silence). Off: only a silence a net control turned on ends here, then SPEAKING; the user's
// own silence stays, and the radio can't answer under it. A radio already silent answers nothing (radio-silence.md 3)
static __attribute__((noinline)) void on_silence(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						 const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (eng.zz_wipe || eng.sil_due || !nc_ok(src, &nc))
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	bool on = m->on != 0;
	bool stun = m->on == OTAR_SIL_STUN;	// stun (otar.md 52): muted, dark, no PTT; still answers its net control (65.4)
	// Off revives a stunned radio under Remote stun, and ends a net control's silence under Remote silence
	bool may = CONFIG_RADIO_SILENCE && (stun ? may_stun() : may_silence() || (!on && stun_bit() && may_stun())) &&
		   !(n->rank != 0 && nc.rank >= n->rank);
	nl_add(UI_NL_SILENCED, src, (uint16_t)((on ? 1u : 0u) | (may ? 0u : 0x100u) | (stun ? 2u : 0u)));
	uint8_t result = OTAR_ACK_REFUSED;
	if (may && on) {
		result = stun ? OTAR_ACK_STUNNED : OTAR_ACK_SILENT;
	} else if (may) {
		if (ui_svc_net_stunned())
			stun_set(false);	// revived: its voice back too
		if (radio_silent() && (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_BY_NC) != 0u)
			sil_set(false);
		result = OTAR_ACK_SPEAKING;
	}
	if (radio_silent()) {
		if (may && stun)
			stun_set(true);	// already silent: it can't answer, stunned at once
		return;		// silent (the user's own, or already the net control's): nothing goes out
	}
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->result = result;
	m->echo = echo;
	m->msgnum = next_msgnum(now);
	otar_addr_t back = { v->dmr.own_id, src };
	if (eng.out_len != 0)
		return;		// another message waits: the net control asks again
	out_set(src, false, otar_ack_build(eng.out, &back, eng.kmac, m));
	if (result == OTAR_ACK_SILENT || result == OTAR_ACK_STUNNED) {
		stn.due = result == OTAR_ACK_STUNNED;
		eng.sil_due = true;
		eng.sil_by = now + ZZ_SEND_MS;
		eng.sil_again = 0;
		if (eng.out_len == OTAR_ACK_LEN) {
			memcpy(eng.sil_ack, eng.out, OTAR_ACK_LEN);	// the same message again: the net control takes one
			eng.sil_ack_to = src;
			eng.sil_again = 1;
		}
	}
}

// A net control: a try of the ZEROIZE asked for (ui_svc_net_wipe), once the transport is free; its ACK within
// ACK_WAIT_MS (on_member), else another try (engine_tick)
static __attribute__((noinline)) void zz_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.zz.id;
	eng.zz.send = false;
	(void)pair_get(v->dmr.own_id, to, n->net_id);
	if (!eng.pair_ok) {
		eng.zz.state = UI_ZZ_NO_ANSWER;
		return;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->target = to;
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, eng.zz.kill ? otar_kill_build(eng.out, &a, eng.kmac, m) :
			   eng.zz.whole ? otar_wipe_build(eng.out, &a, eng.kmac, m) :
			   otar_zeroize_build(eng.out, &a, eng.kmac, m));
	eng.zz.sent_num = m->msgnum;
	if (eng.zz.tries < ZZ_TRIES)
		eng.zz.nums[eng.zz.tries] = m->msgnum;
	eng.zz.waiting = true;
	eng.zz.tries++;
	eng.zz.ack_by = now + ACK_WAIT_MS;
}

// The check value of system's key kid: false when the codeplug doesn't hold it
static bool key_kcv(uint8_t system, uint8_t kid, uint8_t kcv[KCV_LEN])
{
	uint8_t k[OTAR_KEY_LEN];
	bool ok = codeplug_traffic_key(system, DMR_AES_ALG_AES256, kid, k, sizeof k) == (int)sizeof k &&
		  kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, k, OTAR_KEY_LEN, kcv);
	crypto_wipe(k, sizeof k);
	return ok;
}

// A member's ACK of an INVENTORY for one keyset: its number and its key's check value (never the key)
// Built in its own scratch with its own echo (eng.inv_ack_*), never in eng.ack: a REKEY taken between the two answers
// keeps its own ACK
static void inv_ack(const radio_view_t *v, bool next, uint32_t now)
{
	otar_msg_t *a = &eng.ros_m;
	memset(a, 0, sizeof *a);
	a->net_id = eng.inv_ack_net;
	a->rank = eng.inv_ack_rank;
	a->echo = eng.inv_ack_echo;
	a->keyset = next ? v->otar.next_keyset : v->otar.keyset;
	a->ckr = 1;
	bool held = v->otar.on && key_kcv(v->otar.system, next ? v->otar.next_kid : v->otar.kid, a->kcv);
	a->result = held ? OTAR_ACK_HELD : OTAR_ACK_NOT_MANAGED;
	a->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, eng.inv_ack_to, eng.kmac, otar_ack_build, a);
	crypto_wipe(a, sizeof *a);
}

// INVENTORY (9) from a net control: an ACK for the active keyset, then one for the next (engine_tick)
static __attribute__((noinline)) void on_inventory(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!nc_ok(src, &nc) || eng.out_len != 0 ||
	    eng.tek_due || eng.ros_due)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	eng.inv_ack_net = n->net_id;
	eng.inv_ack_rank = n->rank;
	eng.inv_ack_echo = m->msgnum;
	eng.inv_ack_to = src;
	inv_ack(v, false, now);
	eng.inv_next = v->otar.on && v->otar.has_next;
}

// TIME (7.4) from a net control to this radio, under the pair's keys: only a net control can make it, not a radio
// that merely holds the net's traffic key. Marked from GPS (48), the radio task takes it over any clock but this
// radio's own GPS; an older net control's, unmarked, only when this radio has no other clock
static __attribute__((noinline)) void on_time(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					      const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!v->otar.on || !nc_ok(src, &nc) ||
	    eng.tek_due || eng.tek_job || eng.ros_due)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (otar_open(msg, len, &a, NULL, eng.kmac, m) && m->net_id == n->net_id && fresh_or_tell(v, n, src, m->msgnum, now))
		radio_req_otar((m->flags & OTAR_TIME_GPS) ? RADIO_OTAR_GPS_TIME : RADIO_OTAR_TIME,
			       (uint32_t)(OTAR_EPOCH_UNIX + (int64_t)m->time_s));
}

// A net control's clock it may send as the net's time (7.4, 47): GPS only. A time set by hand, the board's clock or
// a net control's own TIME is never sent: a member takes a GPS-marked TIME over its own clock, however far apart
static bool gps_clock(const radio_view_t *v)
{
	return v->otar.clock_ok && v->otar.clock_src == UTC_SRC_GPS;
}

// A net control: whether member id's last HELLO answered said its clock is its own GPS (48.1)
static bool gps_known(uint32_t id)
{
	for (unsigned i = 0; i < GPS_IDS_N; i++)
		if (id != 0 && eng.gps_ids[i] == id)
			return true;
	return false;
}
// ... noted from a HELLO answered: whether it was held GPS before. Past GPS_IDS_N members, the rest get TIME as before
static bool gps_note(uint32_t id, bool gps)
{
	bool was = false;
	for (unsigned i = 0; i < GPS_IDS_N; i++)
		if (eng.gps_ids[i] == id) {
			eng.gps_ids[i] = 0;
			was = true;
		}
	for (unsigned i = 0; gps && i < GPS_IDS_N; i++)
		if (eng.gps_ids[i] == 0) {
			eng.gps_ids[i] = id;
			break;
		}
	return was;
}

// The next member a pass sends to, from roster index at on: not this radio; with RN_REVOKED not a revoked one; with
// RN_GPS not one whose clock is its own GPS (a rekey's TIME, 48.1). With RN_WRAP the first before at when there is
// none after (round the roster). One walk, stopped at the member found. Until 2026-12-05 SAYHELLO, Send the time and
// Sanitize the net read the roster an entry at a time, each read a walk of the whole codeplug area: past a row of
// revoked members, dozens of walks in one tick
enum { RN_REVOKED = 1, RN_GPS = 2, RN_WRAP = 4 };
typedef struct {
	uint32_t own, id, wrap_id;
	uint16_t at, i, hit_i, wrap_i;
	uint8_t how;
} rnext_t;

static bool rnext_scan(const otar_member_t *m, void *ctx)
{
	rnext_t *f = ctx;
	uint16_t i = f->i++;
	if (m->id == f->own || ((f->how & RN_REVOKED) && (m->flags & OTAR_M_REVOKED)) ||
	    ((f->how & RN_GPS) && gps_known(m->id)))
		return true;
	if (i >= f->at) {
		f->id = m->id;
		f->hit_i = i;
		return false;
	}
	if ((f->how & RN_WRAP) && f->wrap_id == 0) {
		f->wrap_id = m->id;
		f->wrap_i = i;
	}
	return true;
}

// Its DMR ID (0: none), and *next the index after it
static uint32_t roster_next(uint32_t own, uint16_t at, uint8_t how, uint16_t *next)
{
	rnext_t f = { .own = own, .at = at, .how = how };
	(void)otar_roster_each(rnext_scan, &f);
	if (f.id == 0) {
		f.id = f.wrap_id;
		f.hit_i = f.wrap_i;
	}
	*next = (uint16_t)(f.hit_i + 1u);
	return f.id;
}

// A net control: one TIME copy to the talkgroup, the time taken as it goes
// TIME (7.4) to member `to`, under the pair's keys, marked from GPS (48): nothing when this radio's clock isn't GPS.
// The source read with the time, not from the view, which can be a poll behind
static __attribute__((noinline)) void time_out(const radio_view_t *v, const otar_net_t *n, uint32_t to, uint32_t now)
{
	int64_t s;
	uint8_t src = UTC_SRC_NONE;
	uint8_t kmac[OTAR_KEY_LEN];
	if (!utc_clock_now(now, &s, &src) || src != UTC_SRC_GPS || s < OTAR_EPOCH_UNIX ||
	    !nc_kmac(v->dmr.own_id, to, n->net_id, false, now, kmac))
		return;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->time_s = (uint32_t)(s - OTAR_EPOCH_UNIX);
	m->flags = OTAR_TIME_GPS;
	msg_out(v->dmr.own_id, to, kmac, otar_time_build, m);
	crypto_wipe(kmac, sizeof kmac);
}

static __attribute__((noinline)) void tm_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	eng.tm_next = now + CO_GAP_MS;
	// The next member on the roster: not this radio, not revoked; a rekey's, not one whose clock is GPS, which takes
	// none (48.1). Within the entries counted at the start
	uint16_t next;
	uint32_t id = eng.tm_left == 0 ? 0u :
		      roster_next(v->dmr.own_id, eng.tm_i, (uint8_t)(RN_REVOKED | (eng.tm_auto ? RN_GPS : 0)), &next);
	if (id == 0 || (uint16_t)(next - eng.tm_i) > eng.tm_left) {
		eng.tm_left = 0;
		return;
	}
	eng.tm_left = (uint16_t)(eng.tm_left - (next - eng.tm_i));
	eng.tm_i = next;
	time_out(v, n, id, now);
	eng.tm_inflight = eng.out_len != 0;	// counted for Send the time; a HELLO's catch-up TIME isn't
}

// A net control: the INVENTORY asked for (ui_svc_net_inventory), once the transport is free
static __attribute__((noinline)) void inv_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.inv_to;
	eng.inv_to = 0;
	(void)pair_get(v->dmr.own_id, to, n->net_id);
	if (!eng.pair_ok) {
		eng.inv.state = UI_INV_NO_ANSWER;
		return;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, to, eng.kmac, otar_inventory_build, m);
	eng.inv.sent_num = m->msgnum;
	eng.inv.by = now + ACK_WAIT_MS;
}

// A net control: INVENTORY to member id, sent once the transport is free (inv_send); answered within ACK_WAIT_MS of it
static void inv_ask(uint32_t id, uint32_t now)
{
	memset(&eng.inv, 0, sizeof eng.inv);
	eng.inv.id = id;
	eng.inv.state = UI_INV_ASKING;
	eng.inv.by = now + 2u * ACK_WAIT_MS;	// a rekey or a roster run may go first
	eng.inv_to = id;
}

// A member: where it is now, from the position service, as an LRRP answer gets it (the GPS, a host, or the fixed
// position; the ambiguity setting applied). False: none. A short copy under the service's lock: never a wait
static bool own_fix(otar_msg_t *m, uint32_t now)
{
#if CONFIG_POSITION
	position_fix_t f;
	uint32_t err_m;
	if (position_report(&f, &err_m, now) == POSITION_SRC_NONE)
		return false;
	m->lat = f.lat;
	m->lon = f.lon;
	m->alt_m = f.alt_m == POSITION_ALT_NONE ? OTAR_ALT_NONE :
		   f.alt_m < -32767 ? (int16_t)-32767 : f.alt_m > 32767 ? (int16_t)32767 : (int16_t)f.alt_m;
	uint32_t age = (int32_t)(now - f.ms) < 0 ? 0u : (uint32_t)(now - f.ms) / 1000u;
	m->age_s = age > 0xFFFFu ? (uint16_t)0xFFFFu : (uint16_t)age;
	return true;
#else
	(void)m;
	(void)now;
	return false;
#endif
}

// A member: the slot of eng.lans for answering net control src's LOCATE now, -1 when it answered it less than
// LOC_GAP_MS ago (or the four slots all did, each that recently). A LOCATE played back (its number already taken) gets
// at most the rate-limited "old message number"; this keeps even a net control's fresh ones to one answer per 10 s
static int loc_slot(uint32_t src, uint32_t now)
{
	const unsigned n = sizeof eng.lans / sizeof eng.lans[0];
	for (unsigned i = 0; i < n; i++)
		if (eng.lans[i].id == src)
			return (uint32_t)(now - eng.lans[i].at) >= LOC_GAP_MS ? (int)i : -1;
	for (unsigned i = 0; i < n; i++)
		if (eng.lans[i].id == 0 || (uint32_t)(now - eng.lans[i].at) >= LOC_GAP_MS)
			return (int)i;
	return -1;
}

// LOCATE (7.7) from a net control on the roster, not revoked: POSITION back to it under the pair's keys, its body
// encrypted, echoing the LOCATE. Refused when Share location is off; no fix when the radio has no position. Never under
// radio silence (radio-silence.md): a radio that keeps quiet doesn't say where it is by itself
static __attribute__((noinline)) void on_locate(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						 const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (radio_silent() || !nc_ok(src, &nc) ||
	    eng.out_len != 0 || eng.tek_due || eng.ros_due)
		return;
	int slot = loc_slot(src, now);
	if (slot < 0)
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	uint32_t echo = m->msgnum;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->echo = echo;
	if (!may_locate())
		m->result = OTAR_POS_REFUSED;
	else if (!own_fix(m, now))
		m->result = OTAR_POS_NO_FIX;
	else
		m->result = OTAR_POS_OK;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, src, eng.kmac, otar_position_build, m);
	crypto_wipe(m, sizeof *m);
	if (eng.out_len != 0) {
		eng.lans[slot].id = src;
		eng.lans[slot].at = now;
	}
}

// A net control: a try of the LOCATE asked for (ui_svc_net_locate), once the transport is free; its POSITION within
// ACK_WAIT_MS (on_position), else another try (engine_tick)
static __attribute__((noinline)) void loc_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.loc.id;
	eng.loc.send = false;
	(void)pair_get(v->dmr.own_id, to, n->net_id);
	if (!eng.pair_ok) {
		eng.loc.state = UI_LOC_NO_ANSWER;
		eng.loc.got_at = now;
		return;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, to, eng.kmac, otar_locate_build, m);
	eng.loc.sent_num = m->msgnum;
	eng.loc.waiting = true;
	eng.loc.tries++;
	eng.loc.ans_by = now + ACK_WAIT_MS;
}

// A net control: the POSITION it waits for, from the member it asked, echoing its last LOCATE. Anything else is
// dropped before the X25519 its MAC needs: a stream of forged ones can't tie this radio up
static __attribute__((noinline)) void on_position(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	if (!eng.loc.waiting || src != eng.loc.id)
		return;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	if (!pair_keys(v->dmr.own_id, src, n->net_id, ukek, kmac))
		return;
	crypto_wipe(ukek, sizeof ukek);
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = otar_open(msg, len, &a, NULL, kmac, m) && m->net_id == n->net_id && m->echo == eng.loc.sent_num;
	crypto_wipe(kmac, sizeof kmac);
	if (ok) {
		bool pos = m->result == OTAR_POS_OK;
		eng.loc.waiting = false;
		eng.loc.state = pos ? UI_LOC_GOT : m->result == OTAR_POS_NO_FIX ? UI_LOC_NO_FIX : UI_LOC_REFUSED;
		eng.loc.lat = pos ? m->lat : 0;
		eng.loc.lon = pos ? m->lon : 0;
		eng.loc.alt_m = pos ? m->alt_m : OTAR_ALT_NONE;
		eng.loc.age_s = m->age_s;
		eng.loc.got_at = now;
		if (src == eng.oos_id)
			eng.oos_id = 0;		// it answers again
	}
	crypto_wipe(m, sizeof *m);
}

// A net control: an INVENTORY's ACK, one keyset the member holds, checked against this radio's key of that keyset
static void inv_got(const radio_view_t *v, const otar_msg_t *m)
{
	eng.inv.state = UI_INV_GOT;
	if (eng.inv.n >= 2u || m->result != OTAR_ACK_HELD)
		return;
	uint8_t kcv[KCV_LEN];
	bool same = false;
	if (v->otar.on && m->keyset == v->otar.keyset)
		same = key_kcv(v->otar.system, v->otar.kid, kcv) && memcmp(kcv, m->kcv, KCV_LEN) == 0;
	else if (v->otar.on && v->otar.has_next && m->keyset == v->otar.next_keyset)
		same = key_kcv(v->otar.system, v->otar.next_kid, kcv) && memcmp(kcv, m->kcv, KCV_LEN) == 0;
	eng.inv.keyset[eng.inv.n] = (uint16_t)m->keyset;
	eng.inv.same[eng.inv.n] = same;
	eng.inv.n++;
}

// A member: CHANGEOVER from its net control, under the key from the next TEK (7.3)
__attribute__((noinline)) static void on_changeover(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, uint32_t dst,
			  const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (!v->otar.on || !v->otar.has_next || !nc_ok(src, &nc))
		return;
	uint8_t tek[OTAR_KEY_LEN], k[OTAR_KEY_LEN];
	if (codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, v->otar.next_kid, tek, sizeof tek) != (int)sizeof tek)
		return;
	otar_group_mac_key(tek, OTAR_GK_CO, k);
	crypto_wipe(tek, sizeof tek);
	otar_addr_t a = { src, dst };
	otar_msg_t m;
	bool ok = otar_open(msg, len, &a, NULL, k, &m) && m.net_id == n->net_id && m.kid == v->otar.next_kid;
	crypto_wipe(k, sizeof k);
	if (ok) {
		radio_req_otar(RADIO_OTAR_NOW, 0);
		(void)now;
	}
}

// The net control that restarted without a clock, waiting to take its run up (engine_tick): one member a minute, round
// the roster, is asked for its HELLO (SAYHELLO). The HELLO of one that changed over proves it (run_proof); before
// 2026-11-30 the net control waited until a member restarted or asked by itself (38's open point)
static __attribute__((noinline)) bool sh_step(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if ((int32_t)(now - eng.sh_at) < 0 || eng.out_len != 0 || eng.sending || !quiet())
		return false;
	eng.sh_at = now + SH_GAP_MS;
	// The next member, not this radio, not revoked, round the roster: one walk
	uint16_t next;
	uint32_t id = roster_next(v->dmr.own_id, eng.sh_i, RN_REVOKED | RN_WRAP, &next);
	if (id == 0) {
		eng.sh_i = 0;
		return false;
	}
	eng.sh_i = next;
	uint8_t kmac[OTAR_KEY_LEN];
	if (!nc_kmac(v->dmr.own_id, id, n->net_id, false, now, kmac))
		return false;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, id, kmac, otar_sayhello_build, m);
	crypto_wipe(kmac, sizeof kmac);
	return true;
}

// The pair keys in eng.ukek / eng.kmac are still those of radio id: worked out for it, and the roster unchanged since
// (codeplug_kv_serial). Until 2026-11-30 the DMR ID alone was checked: a member that joined again (a new key pair under
// the same ID, after a zeroize) was sent ROSTER, INVENTORY and the rest under its old pair keys by a net control that
// hadn't restarted, and dropped them unread (found on air: a roll call after zeroize and rejoin got no answer)
static bool pair_fresh(uint32_t id)
{
	return eng.pair_ok && eng.pair_id == id && eng.pair_serial == codeplug_kv_serial();
}

// Radio id is a net control on the roster, not revoked: one whose messages this radio takes. Its entry in *nc
static __attribute__((noinline)) bool nc_ok(uint32_t id, otar_member_t *nc)
{
	return otar_roster_find(id, nc) && nc->rank != 0 && !(nc->flags & OTAR_M_REVOKED);
}

// The pair keys with radio id in eng.ukek and eng.kmac, worked out unless they are already (pair_fresh): eng.pair_ok
static __attribute__((noinline)) bool pair_get(uint32_t own, uint32_t id, uint16_t net_id)
{
	if (!pair_fresh(id)) {
		eng.pair_ok = pair_keys(own, id, net_id, eng.ukek, eng.kmac);
		eng.pair_id = id;
		eng.pair_serial = codeplug_kv_serial();
	}
	return eng.pair_ok;
}

// A radio leaving the net tells its net control (LEFT, 43.4): sealed under the pair's MAC key while the key pair is
// still there, and kept for the transport though the net goes (left_keep). Not when the transport is busy, the radio
// is the authority (nobody to tell) or was removed (its key pair went then). Until 2026-11-30 the net control learnt
// nothing: the radio stayed on its roster, and every rekey tried it
static void left_notice(const radio_view_t *v)
{
	otar_net_t n;
	net_read(&n);
	uint32_t to = authority();
	if ((n.flags & OTAR_NET_IN) && !(n.flags & OTAR_NET_REMOVED) && v != NULL && v->dmr.own_id != 0 && to != 0 &&
	    to != v->dmr.own_id && eng.out_len == 0 && !eng.sending && msgnum_ready()) {
		uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
		if (pair_keys(v->dmr.own_id, to, n.net_id, ukek, kmac)) {
			otar_msg_t m;
			memset(&m, 0, sizeof m);
			m.net_id = n.net_id;
			m.rank = n.rank;
			m.msgnum = next_msgnum(hal_millis());
			msg_out(v->dmr.own_id, to, kmac, otar_left_build, &m);
			eng.left_keep = eng.out_len != 0;
		}
		crypto_wipe(ukek, sizeof ukek);
		crypto_wipe(kmac, sizeof kmac);
	}
	crypto_wipe(&n, sizeof n);
}

// A net control: a radio on the roster says it left (LEFT, 43.4), its MAC checked under the pair's key and its number
// fresh. Taken as a revoke by this radio: marked and told to the net as one (OTAR_M_UNTOLD), and shown "Left the net".
// Only the authority takes it (the radio tells its authority); never for this radio or a net control ranked above it
static __attribute__((noinline)) void on_left(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
					       const otar_net_t *n, uint32_t now)
{
	otar_member_t mm;
	if (authority() != v->dmr.own_id || !otar_roster_find(src, &mm) || (mm.flags & OTAR_M_REVOKED) ||
	    (mm.rank != 0 && mm.rank <= n->rank) || net.want_put || net.job_running)
		return;
	uint8_t kmac[OTAR_KEY_LEN];
	if (!nc_kmac(v->dmr.own_id, src, n->net_id, false, now, kmac))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	bool ok = otar_open(msg, len, &a, NULL, kmac, m) && m->net_id == n->net_id && fresh_or_tell(v, n, src, m->msgnum, now);
	crypto_wipe(kmac, sizeof kmac);
	if (!ok)
		return;
	mm.flags |= OTAR_M_REVOKED | OTAR_M_UNTOLD | OTAR_M_LEFT;
	rk_drop_id(src);
	net.member = mm;
	net.put_done = false;
	net.want_put = true;
	net.page_ok = false;
	eng.untold_look = true;
}

// A member: a net control asks for its HELLO (SAYHELLO, 43.3). It says one now, as it would by itself (the usual
// wait before it, hello_jit), to its net control; at most one a minute, so a recording replayed can't make it talk
static __attribute__((noinline)) void on_sayhello(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	otar_member_t nc;
	if (radio_silent() || !v->otar.on || eng.hello.on || !otar_roster_find(src, &nc) || nc.rank == 0 ||
	    (nc.flags & OTAR_M_REVOKED) || (eng.sh_at != 0 && (uint32_t)(now - eng.sh_at) < SH_GAP_MS))
		return;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || !fresh_or_tell(v, n, src, m->msgnum, now))
		return;
	eng.sh_at = now | 1u;
	eng.hello.on = true;
	eng.hello.asked = false;
	eng.hello.n = 0;
	eng.hello.due = now + hello_jit(v->dmr.own_id);
}

// The net control that made the next key and restarted without a clock, its key switch by the clock: it can't tell
// whether the time has passed (its run waits for a clock, engine_tick). A member's HELLO, its MAC checked, that names
// that keyset as its active one is proof the net changed over: this radio changes over too, and the run's end sends
// the CHANGEOVER (rk_step, rk_resume). Never for a key switch by hand: the owner is there to press the row.
// The proof is the key, not the number (otar.md 38): the HELLO carries the check value of the member's active key
// (OTAR_HELLO_KCV), and it has to be that of the key this radio made. Until 2026-11-29 the number was enough: a radio
// joined again that still held a silent removal's throwaway under that number counted, and so did a key of another
// net control. And the member's clock has to be from GPS or a net control's time (OTAR_HELLO_CLOCK): one member
// whose clock was set an hour fast by hand changed over early, and its HELLO moved the whole net. A HELLO from a
// build before this one carries neither: this radio then waits for a clock, as it does when no member asks.
// Until 2026-11-29 the proof was a call heard under the next key's ID from a roster member's DMR ID (auto_req):
// neither needs a key, DMR AES voice carries no check a radio could make, and one forged voice header made a net
// control switch early and send the CHANGEOVER (otar.md 36)
static void run_proof(const radio_view_t *v, const otar_msg_t *m)
{
	const radio_otar_view_t *o = &v->otar;
	if (!o->on || !o->has_next || m->keyset != o->next_keyset || !o->by_clock || o->changeover == 0 || o->clock_ok)
		return;
	uint8_t kcv[KCV_LEN];
	if ((m->flags & (OTAR_HELLO_KCV | OTAR_HELLO_CLOCK)) != (OTAR_HELLO_KCV | OTAR_HELLO_CLOCK) ||
	    !key_kcv(o->system, o->next_kid, kcv) || memcmp(kcv, m->kcv, KCV_LEN) != 0)
		return;
	settings_t *st = settings_begin();
	bool own = st->otar_run[0] != 0 && st->otar_run[1] == o->next_kid;
	settings_end(0);
	if (own)
		radio_req_otar(RADIO_OTAR_NOW, 0);
}

// What a HELLO's answer still owes its member (eng.hans[].todo)
#define ANS_WD		0x01u	// the WITHDRAW of the keyset it still holds as next
#define ANS_CU		0x02u	// the catch-up REKEY (the net's active key, flagged now)
#define ANS_CU_RESET	0x04u	// ... flagged reset too
#define ANS_TM		0x08u	// the time
#define ANS_TM2		0x10u	// ... a second time, at due
#define ANS_CH		0x20u	// the net's channel
#define ANS_HOLD	0x40u	// the time and the channel wait until due: the catch-up's ACK has the air first
#define ANS_PO		0x80u	// the net's policy (otar.md 58.4), after the channel

// One transmission and one awaited answer at a time (otar.md 35, 36): true while nothing this radio sent waits for
// its answer. Every sender asks: the run's REKEYs, the roster's entries, wipe, silence, the silent removal, LOCATE,
// INVENTORY, and what follows a HELLO's answer. Each wait ends by its own time-out, so nothing waits for ever. Until
// 2026-11-29 only some of them asked: a catch-up went into a "wiped" answer, the run sent into a LOCATE's
static bool quiet(void)
{
	return !eng.ros.waiting && (eng.rk == NULL || eng.rk->cur == 0xFF) && !eng.sr.waiting && !eng.zz.waiting &&
	       !xp_apv_waiting() &&
	       !eng.sil.waiting && !eng.loc.waiting && !(eng.inv.state == UI_INV_ASKING && eng.inv_to == 0) && !gs_busy()
#if CONFIG_ZONE_SHARE
	       && !nz_busy()
#endif
	       ;
}

// The net control: the slot of eng.hans for answering member src's HELLO (message number num, its MAC checked) now, -1
// when it can't be: answered less than CU_GAP_MS ago with a HELLO at least as new, or HELLO_ANS_N others were. A HELLO
// newer than the one answered is answered at once: the member said it again after its answer was lost (it restarted,
// or was off air; found on the bench: a member restarted during the answer waited 5 min for its next try). A recorded
// HELLO played back is never newer, so it still makes this radio answer at most HELLO_ANS_N times per CU_GAP_MS
static int hello_slot(uint32_t src, uint32_t num, uint32_t now)
{
	for (unsigned i = 0; i < HELLO_ANS_N; i++)
		if (eng.hans[i].id == src)
			return (uint32_t)(now - eng.hans[i].at) >= CU_GAP_MS || num > eng.hans[i].num ? (int)i : -1;
	for (unsigned i = 0; i < HELLO_ANS_N; i++)
		if (eng.hans[i].id == 0 || (uint32_t)(now - eng.hans[i].at) >= CU_GAP_MS)
			return (int)i;
	return -1;
}

// The net control: a member's HELLO (9) answered, always, within hello_slot's limit: the rekey run's REKEY when the
// member hasn't its key yet; the net's active key flagged now when the member is behind it (outside a run, otar.md 9);
// else an ACK, CURRENT with this radio's active keyset (NOT_MANAGED when it manages no keys), echoing the HELLO
static __attribute__((noinline)) void hello_answer(const radio_view_t *v, const otar_msg_t *m, uint32_t src,
						   const otar_net_t *n, const uint8_t kmac[OTAR_KEY_LEN], uint32_t now)
{
	if (radio_silent())
		return;		// an answer: not under radio silence (radio-silence.md 3); the member asks again later
	int slot = hello_slot(src, m->msgnum, now);
	if (slot < 0)
		return;
	if (xp_held(src)) {
		// Held for approval (46): no key, no catch-up, only "held: needs approval", so its user knows to ask. Until
		// 2026-12-06 nothing was said and its screen said "Requesting rekey" for ever. Within hello_slot's limit, as
		// any answer; an older member drops the unknown result and goes on asking as before
		if (eng.out_len == 0) {
			otar_msg_t *a = &eng.ros_m;
			memset(a, 0, sizeof *a);
			a->net_id = n->net_id;
			a->rank = n->rank;
			a->result = OTAR_ACK_APPROVAL;
			a->echo = m->msgnum;
			a->msgnum = next_msgnum(now);
			msg_out(v->dmr.own_id, src, kmac, otar_ack_build, a);
			if (eng.out_len != 0) {
				eng.hans[slot].id = src;
				eng.hans[slot].at = now;
				eng.hans[slot].num = m->msgnum;
				eng.hans[slot].todo = 0;	// a reused slot's work was another member's (found in review)
			}
		}
		return;
	}
	eng.hello_at = now;	// worked on: the next one HELLO_GAP_MS later (on_member)
	bool gps = (m->flags & OTAR_HELLO_GPS) != 0, was_gps = gps_note(src, gps);
	{
		// Whether its build takes the net's data on the other slot (60), stored when it changed
		bool ds = (m->flags & OTAR_HELLO_DSLOT) != 0;
		otar_member_t d;
		if (otar_roster_find(src, &d) && ((d.flags & OTAR_M_DSLOT) != 0) != ds)
			owed_note(src, OTAR_M_DSLOT, ds);
	}
#if CONFIG_ZONE_SHARE
	if (v->dmr.own_id == authority())
		nz_hello(src, now);	// a zone it is owed goes after this answer (47.4)
#endif
	trk_hello(src, now);	// its TRACK, when tracking is on (53)
	rekey_t *rk = eng.rk;
	bool behind = v->otar.on && ks_newer(v->otar.keyset, m->keyset);	// round the ring (36); naming none is behind
	// Ahead on a keyset this net never had (above the active one, not the next one, not one withdrawn): a silent
	// revoke's throwaway, held by a radio joined again (7.12). The authority sends the active key flagged reset, which
	// that radio takes for a while after joining; any other radio refuses it
	uint8_t ckid;
	uint32_t cut_ks = cut_live(v, &ckid, now);
	bool ahead = v->otar.on && v->dmr.own_id == authority() && ks_newer(m->keyset, v->otar.keyset) &&
		     !(v->otar.has_next && m->keyset == v->otar.next_keyset) && m->keyset != cut_ks;
	// ... or just added by key fill: whatever number it names, its keys may be another net's or a throwaway under the
	// net's own number (a HELLO names numbers, not keys). Found on the bench: a radio on a throwaway keyset 17 joined
	// again after the net itself had reached keyset 17 with another key, and was told "up to date"
	if (v->otar.on && v->dmr.own_id == authority() && src == eng.fresh_id &&
	    (uint32_t)(now - eng.fresh_at) < OTAR_RESET_MS)
		ahead = true;
	// The catch-up goes during a rekey run too (32): the run stays open until its changeover, up to a day, and a member
	// behind the active key heard nothing of the net all that time. Also to one that holds the run's key as its next
	// already (the run's REKEY reached it before its HELLO): it takes the authority's active key between its active
	// and next keysets and keeps the next (on_rekey). Until 2026-11-28 it was sent nothing until the changeover
	bool cu = behind || ahead;
	bool answered = false;
	for (uint8_t i = 0; rk != NULL && i < rk->n; i++) {
		rk_member_t *mm = &rk->m[i];
		if (mm->id == src && mm->state != UI_RK_OK && mm->state != UI_RK_SYNC) {
			// Back on: its REKEY at once; after the catch-up when one goes first, the time an ACK takes later (the
			// run's key taken first would make the member refuse the active one as old)
			mm->due = cu ? now + ACK_WAIT_MS : now;
			if (mm->state == UI_RK_FAIL || mm->state == UI_RK_REFUSED)
				mm->state = UI_RK_WAIT;
			answered = true;
		}
	}
	// Holding the keyset this radio withdrew as its next (off during the cancel run, 7.9): WITHDRAW it first
	uint32_t cut = cut_ks;
	uint8_t todo = 0;
	if (rk == NULL && cut != 0 && (m->flags & OTAR_HELLO_NEXT) && m->next_keyset == cut) {	// cut_live: above the active one
		todo = ANS_WD;
		answered = true;
		cu = false;
	}
	if (cu) {
		todo = (uint8_t)(ANS_CU | (ahead ? ANS_CU_RESET : 0u));	// sent by ans_step once the air is free
		answered = true;
	}
	if (!answered && !behind && !ahead && eng.out_len == 0) {
		otar_msg_t *a = &eng.ros_m;
		memset(a, 0, sizeof *a);
		a->net_id = n->net_id;
		a->rank = n->rank;
		a->keyset = v->otar.on ? v->otar.keyset : 0u;
		a->result = v->otar.on ? OTAR_ACK_CURRENT : OTAR_ACK_NOT_MANAGED;
		// ... with the active key's check value: a HELLO names numbers, not keys, and the member may hold another key
		// under this number (it took another net control's, 10). It compares and asks again (on_hello_ack)
		if (v->otar.on)
			(void)key_kcv(v->otar.system, v->otar.kid, a->kcv);
		a->echo = m->msgnum;
		a->msgnum = next_msgnum(now);
		msg_out(v->dmr.own_id, src, kmac, otar_ack_build, a);
		answered = eng.out_len != 0;
	}
	if (answered) {
		eng.hans[slot].id = src;
		eng.hans[slot].at = now;
		eng.hans[slot].num = m->msgnum;
		// A member whose clock isn't GPS or the net's (its HELLO says so: no clock, one set by hand, the board's)
		// gets the time with the answer when this radio's is GPS (7.4, 47): one that missed the CHANGEOVER changes
		// over by it, and a clock set wrong is set right. Only with an answer, so within the answers' limit
		// (hello_slot)
		// So does one that asks for it (a REKEY said no TIME came, its clock isn't GPS), and one this radio held GPS
		// that now says otherwise: its rekeys go without TIME no more, this one is its first (48.1)
		bool tm = !(m->flags & OTAR_HELLO_CLOCK) || (m->flags & OTAR_HELLO_TIME) || (was_gps && !gps);
		if (tm && gps_clock(v) && !(pol_cur()->flags & OTAR_POL_NO_GPS_TIME))
			todo |= ANS_TM;	// ... unless the net's policy says the net control sends none by itself (58.2)
		// ... then the net's channel (7.8), so a member that was off when it changed learns it at its next start
		otar_chan_t c;
		chan_get(&c);
		if (c.rx_hz != 0)
			todo |= ANS_CH;
		// ... and the net's policy (58.4), from the authority, when the net has one (a net with no record, an older
		// one, holds the default everywhere): a radio back from away learns a change it missed, a backup the PIN
		if ((void)pol_cur(), pol.rec && authority() == v->dmr.own_id)
			todo |= ANS_PO;
		// Each member's own (36): until 2026-11-29 there was one place for all, and a second member's HELLO within
		// 20 s took the first one's time and channel away
		eng.hans[slot].todo = todo;
		eng.hans[slot].due = now;
		// ... and the names it missed (otar.md 45): every named entry, to it alone, once the air is free. Between a
		// rekey run's REKEYs too (ros_step): its check-in comes while the run is open
		otar_member_t d;
		if (!roster_busy() && otar_roster_find(src, &d) && (d.flags & OTAR_M_OWED) &&
		    !(d.flags & OTAR_M_REVOKED)) {
			ros_start(0, false, false);
			eng.ros.names_to = src;
		}
	}
}

// For the host test alone (otarEngineTest's restart; nothing in the firmware calls it, so the linker drops it): this
// file's RAM as a power cycle leaves it, the heap blocks freed first. The settings, the key store and the roster stay
void ui_svc_net_test_reset(void);
void ui_svc_net_test_reset(void)
{
	rk_free();
	if (eng.rc != NULL)
		vPortFree(eng.rc);
	fl_free();
	memset(&eng, 0, sizeof eng);
	memset(&net, 0, sizeof net);
	memset(&mn, 0, sizeof mn);
	memset(&pol, 0, sizeof pol);
#if CONFIG_OTAR_EXPIRY
	memset(&xp, 0, sizeof xp);
#endif
}

// A net control's numbers skipped past last, a member's last taken from it (7.6): true when they are past it now. Only
// up to MSGNUM_SKIP_MAX at once, so even a member with valid pair keys can't use up the 32-bit space
static bool msgnum_skip(uint32_t last)
{
	if (last < mn.next)
		return true;
	if (last - mn.next >= MSGNUM_SKIP_MAX || last >= 0xFFFFFF00u)
		return false;
	mn.next = last + 1u;	// used once a reservation above it is saved (msgnum_tick)
	return true;
}

// The net control: a member's ACK MSGNUM (7.6): the message it answers, which this radio waits for, came with a number
// not above the last the member took from this radio (its settings went back, a restore). The numbers skip past it
// and the message is tried again at once; beyond the skip, the member shows "Out of sync: rejoin"
static __attribute__((noinline)) void oos_got(const otar_msg_t *m, uint32_t src, uint32_t now)
{
	uint32_t last = m->keyset, echo = m->echo;
	rekey_t *rk = eng.rk;
	rk_member_t *mm = rk != NULL && rk->cur != 0xFF && rk->m[rk->cur].id == src && rk->m[rk->cur].sent == echo ?
			  &rk->m[rk->cur] : NULL;
	bool ros = eng.ros.waiting && eng.ros.dst == src && eng.ros.sent_num == echo;
	bool inv = eng.inv.state == UI_INV_ASKING && eng.inv.id == src && eng.inv.sent_num == echo;
	bool zz = eng.zz.waiting && eng.zz.id == src && eng.zz.sent_num == echo;
	bool loc = eng.loc.waiting && eng.loc.id == src && eng.loc.sent_num == echo;
	bool gsq = gs_waits_num(src, echo);
	if (last < echo || (mm == NULL && !ros && !inv && !zz && !loc && !gsq))
		return;		// not about a message this radio waits on
	bool skipped = msgnum_skip(last);
	if (!skipped)
		eng.oos_id = src;
	if (gsq)
		gs_oos(skipped, now);
	if (mm != NULL) {
		mm->state = skipped ? UI_RK_WAIT : UI_RK_SYNC;
		mm->due = now;
		rk->cur = 0xFF;
	}
	if (ros)
		eng.ros.ack_by = now;		// a try gone; the next goes with a fresh number
	if (inv) {
		if (skipped) {
			eng.inv_to = src;
			eng.inv.by = now + 2u * ACK_WAIT_MS;
		} else {
			eng.inv.state = UI_INV_NO_ANSWER;
		}
	}
	if (zz) {
		if (skipped) {
			eng.zz.ack_by = now;
		} else {
			eng.zz.waiting = false;
			eng.zz.state = UI_ZZ_NO_ANSWER;
		}
	}
	if (loc) {
		if (skipped) {
			eng.loc.ans_by = now;
		} else {
			eng.loc.waiting = false;
			eng.loc.state = UI_LOC_NO_ANSWER;
			eng.loc.got_at = now;
		}
	}
}

// The net control: an ACK or a HELLO from a member
// A net control: the silent revoke ends (7.12): the member revoked on this radio's roster and the net's, never told
// (no ROSTER to it, no "Removed from the net"); a roster write under way: written at the next tick (sr.revoke_due)
static void sr_end(uint8_t state)
{
	eng.sr.state = state;
	eng.sr.waiting = false;
	eng.sr.send = false;
	eng.sr.revoke_due = true;
}

static void sr_revoke(void)
{
	otar_member_t m;
	if (net.want_put || net.job_running || eng.ros.on)
		return;		// asked again next tick
	eng.sr.revoke_due = false;
	if (!otar_roster_find(eng.sr.id, &m) || (m.flags & OTAR_M_REVOKED))
		return;
	m.flags |= OTAR_M_REVOKED;
	put_and_tell(&m, false);
}

// A net control: a try of the silent revoke (7.12): a throwaway key, never stored here, to the member alone, flagged
// now and drop, under a keyset number above every one of the net's and a key ID the net doesn't use
static __attribute__((noinline)) void sr_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.sr.id;
	if (entropy_bits() < ENTROPY_FULL)
		return;		// the randomness for the key first (asked again next tick)
	eng.sr.send = false;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	if (!pair_keys(v->dmr.own_id, to, n->net_id, ukek, kmac)) {
		sr_end(UI_SR_NO_ANSWER);
		return;
	}
	uint8_t kid;
	do {
		entropy_take(&kid, 1);
	} while (kid == 0 || (v->otar.has_kid && kid == v->otar.kid) || (v->otar.has_next && kid == v->otar.next_kid) ||
		 (v->otar.has_prev && kid == v->otar.prev_kid) || kid == eng.sr.kid);
	eng.sr.kid = kid;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->keyset = eng.sr.keyset;
	m->ckr = 1;
	m->kid = kid;
	m->flags = OTAR_RK_NOW | OTAR_RK_DROP;
	entropy_take(m->tek, OTAR_KEY_LEN);
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, otar_rekey_build(eng.out, &a, ukek, kmac, m));
	eng.sr.sent_num = m->msgnum;
	eng.sr.waiting = true;
	eng.sr.tries++;
	eng.sr.ack_by = now + ACK_WAIT_MS;
	crypto_wipe(m, sizeof *m);
	crypto_wipe(ukek, sizeof ukek);
	crypto_wipe(kmac, sizeof kmac);
}

// A net control: a try of the SILENCE asked for (ui_svc_net_silence, 7.11)
static __attribute__((noinline)) void sil_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.sil.id;
	eng.sil.send = false;
	(void)pair_get(v->dmr.own_id, to, n->net_id);
	if (!eng.pair_ok) {
		eng.sil.state = UI_SIL_NO_ANSWER;
		return;
	}
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->on = eng.sil.on ? (eng.sil.stun ? OTAR_SIL_STUN : 1u) : 0u;
	msg_out(v->dmr.own_id, to, eng.kmac, otar_silence_build, m);
	eng.sil.sent_num = m->msgnum;
	if (eng.sil.tries < SIL_TRIES)
		eng.sil.nums[eng.sil.tries] = m->msgnum;
	eng.sil.waiting = true;
	eng.sil.tries++;
	eng.sil.ack_by = now + ACK_WAIT_MS;
}

__attribute__((noinline)) static void on_member(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src, const otar_net_t *n, uint32_t now)
{
	rekey_t *rk = eng.rk;
	// Only an ACK this radio waits for, or a HELLO at most every HELLO_GAP_MS, is worked on: each costs an X25519
	// before its MAC can be checked, so a stream of forged ones (any member's ID as the source) can't tie up this radio
	bool want = msg[2] == OTAR_ACK &&
		    ((rk != NULL && rk->cur != 0xFF && rk->m[rk->cur].id == src) || (eng.ros.waiting && eng.ros.dst == src) ||
		     (eng.inv.state != UI_INV_NONE && eng.inv.id == src) || ((eng.zz.waiting || zz_late(now)) && eng.zz.id == src) || wn_late(src, now) >= 0 ||
		     ((eng.sil.waiting || sil_late(now)) && eng.sil.id == src) || (eng.sr.waiting && eng.sr.id == src) ||
	     (eng.loc.waiting && eng.loc.id == src) || gs_waits(src) || xp_apv_wants(src));	// a LOCATE's or STATUS_Q's "old message number"
	// (A wipe shown unconfirmed still takes its member's ACK: the WIPED may come late. One ID only, and each forged one
	// needs a transmission of its own)
	bool ack = msg[2] == OTAR_ACK;
	if (ack)
		otar_note_ack(OTAR_AN_IN, 0);
	// The slot is taken only by a HELLO whose MAC checked and that may be answered (hello_answer). Until 2026-11-28 it
	// was taken here, and a forged or recorded HELLO every 2 s (any member's ID as the source) kept every genuine one
	// from being worked on. A forged one still costs its X25519, but each needs a transmission of its own, and
	// nothing is ever sent in answer; a recorded one takes a slot only as often as it is answered (hello_slot)
	if (msg[2] == OTAR_HELLO && (uint32_t)(now - eng.hello_at) >= HELLO_GAP_MS)
		want = true;
	if (!want) {
		if (ack) {
			otar_note_ack(OTAR_AN_UNWANTED, 0);
			otar_note_dbg(OTAR_DBG_UNW, (uint8_t)((src == xp_apv_id() ? 0x80u : 0u) | xp_apv_st()));
		}
		return;
	}
	// A revoked radio's HELLO is dropped (7.12), unanswered: no REKEY of a run, no catch-up, no "up to date". And it
	// is out of an open run, where a revoke that came after the run started (another net control's ROSTER) left it
	if (!ack && !member_ok(src)) {
		rk_drop_id(src);
		return;
	}
	// The MAC key from the few kept (nc_kmac): no X25519 for a member heard lately, and for a HELLO from any other
	// at most one per HELLO_GAP_MS, forged or not
	uint8_t kmac[OTAR_KEY_LEN];
	if (!nc_kmac(v->dmr.own_id, src, n->net_id, !ack, now, kmac)) {
		if (ack)
			otar_note_ack(OTAR_AN_NO_PAIR, 0);
		return;
	}
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t m;
	bool ok = otar_open(msg, len, &a, NULL, kmac, &m) && m.net_id == n->net_id;
	if (ack && !ok)
		otar_note_ack(OTAR_AN_BAD_MAC, 0);
	if (ok) {
		kc_checked(src);
		xp_heard(v, src, m.msgnum, now);	// key expiry (46): first held if silent past its limit
	} else if (!ack)
		kc_failed(src);
	if (ok && m.type == OTAR_HELLO) {
		run_proof(v, &m);
		hello_answer(v, &m, src, n, kmac, now);
	}
	crypto_wipe(kmac, sizeof kmac);
	if (!ok || m.type == OTAR_HELLO)
		return;
	if (m.type == OTAR_ACK && m.result == OTAR_ACK_MSGNUM) {
		oos_got(&m, src, now);
		return;
	}
	if (m.type == OTAR_ACK && src == eng.oos_id)
		eng.oos_id = 0;		// it answers again: rejoined
	// A ZEROIZE's: wiped, or refused (its Remote wipe off, or this radio not above it)
	// The WIPED may answer an earlier try, and come after the last try's wait (a radio that has wiped can't answer
	// again: found in the field through a repeater, it showed "no answer")
	// Sanitize the net: a member counted as not answering whose WIPED comes late (the review's 3)
	int wj = wn_late(src, now);
	if (m.type == OTAR_ACK && wj >= 0 && m.result == OTAR_ACK_WIPED && wn_num(wj, m.echo)) {
		wn_got_late(wj, now);
		if (eng.zz.id == src)
			eng.zz.state = UI_ZZ_WIPED;
		rk_drop_id(src);
		inv_forget(src);
		return;
	}
	// A KILL's KILLED (65.3) is its WIPED: the kill is the whole wipe, then the radio stays dead
	bool wiped = m.result == OTAR_ACK_WIPED || (eng.zz.kill && m.result == OTAR_ACK_KILLED);
	if (m.type == OTAR_ACK && src == eng.zz.id && eng.zz.id != 0 &&
	    (eng.zz.waiting || (zz_late(now) && wiped)) && zz_num(m.echo)) {
		eng.zz.waiting = false;
		eng.zz.state = wiped ? UI_ZZ_WIPED : UI_ZZ_REFUSED;
		// Wiped: it holds no key pair, so it is out of an open rekey run (it was tried every minute until the
		// changeover). It stays on the roster: a join brings it back
		if (wiped) {
			rk_drop_id(src);
			inv_forget(src);
		}
		return;
	}
	// A SILENCE's: on, off, or refused (its Remote silence off, or this radio not above it)
	// The answer may be to an earlier try, and come after the last try's wait: a radio that went silent answers no
	// later try (found through a repeater: "no answer", though it had gone silent)
	if (m.type == OTAR_ACK && src == eng.sil.id && eng.sil.id != 0 &&
	    (eng.sil.waiting || (sil_late(now) && (m.result == OTAR_ACK_SILENT || m.result == OTAR_ACK_SPEAKING ||
						   m.result == OTAR_ACK_STUNNED))) &&
	    sil_num(m.echo)) {
		eng.sil.waiting = false;
		eng.sil.state = m.result == OTAR_ACK_SILENT || m.result == OTAR_ACK_STUNNED ? UI_SIL_ON :
				m.result == OTAR_ACK_SPEAKING ? UI_SIL_OFF : UI_SIL_REFUSED;
		return;
	}
	// A silent revoke's REKEY: stored (or held), then the member revoked; refused: another key ID, another try
	if (m.type == OTAR_ACK && eng.sr.waiting && src == eng.sr.id && m.echo == eng.sr.sent_num &&
	    m.keyset == eng.sr.keyset) {
		eng.sr.waiting = false;
		if (m.result == OTAR_ACK_STORED || m.result == OTAR_ACK_HELD)
			sr_end(UI_SR_DONE);
		else if (eng.sr.tries < SR_TRIES)
			eng.sr.send = true;
		else
			sr_end(UI_SR_REFUSED);
		return;
	}
	if (m.type == OTAR_ACK && xp_apv_ack(&m, src, now))
		return;		// Approve keys' active key (46)
	if (m.type == OTAR_ACK && m.ckr == 0) {		// a roster entry's
		if (eng.ros.on && eng.ros.waiting && src == eng.ros.dst && m.echo == eng.ros.sent_num) {
			eng.ros.waiting = false;
			if (m.result == OTAR_ACK_STORED || m.result == OTAR_ACK_HELD || m.result == OTAR_ACK_MOVING)
				eng.ros.sent++;
			else if (m.result == OTAR_ACK_NO_CHANNEL)
				eng.ros.no_chan++;	// it knows where the net is, but stays (7.13)
			else if (m.result == OTAR_ACK_ASKED)
				eng.ros.asked++;
			else
				ros_fail(src);
			eng.ros.ent_i++;
			eng.ros.tries = 0;
		}
		return;
	}
	if (m.type == OTAR_ACK && src == eng.inv.id && eng.inv.state != UI_INV_NONE && m.echo == eng.inv.sent_num)
		inv_got(v, &m);
	if (rk == NULL)
		return;
	bool counted = false;
	for (uint8_t i = 0; i < rk->n; i++) {
		rk_member_t *mm = &rk->m[i];
		if (mm->id != src)
			continue;
		if (m.type == OTAR_ACK && m.keyset == rk->keyset && m.echo == mm->sent) {
			counted = true;
			// OK only with the check value of the key this run sent: an old ACK of the same keyset (a run stopped
			// and started again) or another net control's key under the same number doesn't count
			// A cancel run's WITHDRAW: OK once dropped; OLD (changed over already, too late) shows out of sync,
			// not tried again (7.9)
			bool same = memcmp(m.kcv, rk->kcv, sizeof rk->kcv) == 0;
			otar_note_ack(OTAR_AN_COUNTED, (uint8_t)(m.result | (same ? 0u : 0x80u)));	// 0x80: another key's check value
			if (rk->cancel)
				mm->state = m.result == OTAR_ACK_DROPPED ? UI_RK_OK : m.result == OTAR_ACK_OLD ? UI_RK_SYNC : UI_RK_REFUSED;
			else
				mm->state = (m.result == OTAR_ACK_STORED || m.result == OTAR_ACK_HELD) && same ? UI_RK_OK : UI_RK_REFUSED;
			if (rk->cur == i)
				rk->cur = 0xFF;
			// The member doesn't know this radio as the authority: it missed the take over (35's open point). The
			// take over's entry (the net control it revoked) goes to every member between the run's REKEYs, and this
			// one is sent the key again after it. Once a run: asked again, it is refused (its user may not have
			// accepted the take over yet; the run's later tries still reach it)
			if (!rk->cancel && m.result == OTAR_ACK_ROSTER && !mm->ros_sent && !eng.ros.on && !roster_busy()) {
				uint32_t lost = took_over_from();
				if (lost != 0) {
					mm->ros_sent = true;
					ros_start(lost, true, false);
					mm->state = UI_RK_WAIT;
					mm->due = now + ROS_RETRY_MS;
				}
			}
			if (mm->state == UI_RK_REFUSED)
				mm->due = now + rk_retry(rk, mm);
		}
	}
	if (!counted && m.type == OTAR_ACK)
		otar_note_ack(OTAR_AN_NO_MATCH, 0);
}

static bool lost_scan(const otar_member_t *m, void *ctx)
{
	otar_member_t *best = ctx;
	if (m->rank != 0 && (m->flags & OTAR_M_REVOKED) && (best->id == 0 || m->rank < best->rank))
		*best = *m;
	return true;
}

// The net control this radio took over from: the best-ranked revoked net control ranked above it, when this radio is
// the authority. 0 when there is none
static uint32_t took_over_from(void)
{
	uint8_t own = own_rank();
	otar_member_t best;
	memset(&best, 0, sizeof best);
	if (own < 2u)
		return 0;
	(void)otar_roster_each(lost_scan, &best);
	return best.id != 0 && best.rank < own ? best.id : 0;
}

// The pointer is cleared before the block is freed: the emergency wipe's hook, on another task, zeroes a run's key
// where it lies and must never find a block already freed (zeroize_otar_hook)
static void rk_free(void)
{
	rekey_t *rk = eng.rk;
	if (rk != NULL) {
		eng.rk = NULL;
		crypto_wipe(rk, sizeof *rk);
		vPortFree(rk);
	}
}

// The net control's run: make and store the key, set it as this radio's next, then REKEY each member in turn
__attribute__((noinline)) static bool rk_step(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	rekey_t *rk = eng.rk;
	if (rk == NULL)
		return false;
	if (!rk->keyed) {
		if (entropy_bits() < ENTROPY_FULL)
			return true;	// the screen counts the presses down
		entropy_take(rk->tek, OTAR_KEY_LEN);
		(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, rk->tek, OTAR_KEY_LEN, rk->kcv);
		rk->keyed = true;
		// The changeover counts from now, not from Rekey now: the key presses may have taken longer than the choice,
		// and a changeover already past would change this radio over before any member had the key (seen on air)
		rk->changeover = rk->mins != 0 && v->otar.clock_ok && v->otar.now_min != 0 ? v->otar.now_min + rk->mins : 0;
		rk->store_due = true;
		memcpy(eng.tek, rk->tek, OTAR_KEY_LEN);
		eng.tek_system = rk->system;
		eng.tek_kid = rk->kid;
		eng.tek_job = true;
		eng.tek_done = false;
		if (!storage_job_post(tek_job, NULL))
			eng.tek_job = false;
		return true;
	}
	if (rk->store_due) {
		if (eng.tek_job)
			return false;
		if (!eng.tek_done) {
			eng.tek_job = true;
			if (!storage_job_post(tek_job, NULL))
				eng.tek_job = false;
			return false;
		}
		eng.tek_done = false;
		crypto_wipe(eng.tek, sizeof eng.tek);
		rk->store_due = false;
		if (!eng.tek_ok) {
			rk_free();
			return true;
		}
		radio_req_otar(RADIO_OTAR_NEXT_AT, rk->kid | (rk->changeover << 8));
		if (rk->keyset != otar_ks_after(v->otar.keyset))
			radio_req_otar(RADIO_OTAR_NEXT_KS, rk->keyset);	// numbered past a withdrawn keyset (7.9)
		rk->armed_by = now + ARM_WAIT_MS;
		return true;
	}
	// The radio task takes the request on its next turn: the run starts once the view shows the key as next, and
	// ends once the net has changed over (this radio's next keyset is gone)
	bool shown = v->otar.has_next && v->otar.next_kid == rk->kid;
	if (!rk->armed) {
		if (shown) {
			rk->armed = true;
			run_mark(true, rk->kid, now);	// a restart from here on takes the run up again (rk_resume)
			if (rk->sched)
				sched_next(v, now);	// the schedule moves on only for a run that started
		} else {
			// The radio task makes the key its next keyset between overs (radio_aes_otar_defer): while this radio
			// transmits, or PTT is held, the request is only held back, so the wait doesn't run. Until 2026-11-28
			// the run was dropped after 30 s whatever the radio did, and an over longer than that left the radio
			// task making the key next afterwards, with no run: this radio then changed over alone (otar.md 32).
			// Giving up, the key is dropped from the radio task's keysets by name: made next meanwhile, or still held
			// back (the drop goes behind it), it doesn't stay
			if (v->state == RS_TX || v->state == RS_TX_DENIED) {
				rk->armed_by = now + ARM_WAIT_MS;
			} else if ((int32_t)(now - rk->armed_by) >= 0) {
				radio_req_otar(RADIO_OTAR_DROP_NEXT, rk->kid);
				if (rk->sched)
					eng.sched_ms = now + SCHED_AGAIN_MS;	// a scheduled rekey that didn't start: again, not at once
				rk_free();
				return true;
			}
			return false;
		}
	}
	// A changeover by the clocks that the clock left behind: this radio's clock was ahead when the run started and was
	// set right since (GPS after a time set by hand), so the changeover sent to the net is further away than the run
	// ever asked for, by the size of the error. Timed again from now, with the time the run asked for, and sent to
	// every member again as a move is (7.9): a member holding the key takes the new time with its "held"
	if (!rk->cancel && !rk->now && shown && rk->changeover != 0 && rk->mins != 0 && v->otar.clock_ok && v->otar.now_min != 0 &&
	    rk->changeover > v->otar.now_min + rk->mins + CLOCK_BACK_MIN) {
		rk->changeover = v->otar.now_min + rk->mins;
		radio_req_otar(RADIO_OTAR_NEXT_AT, rk->kid | (rk->changeover << 8));
		run_again(rk, now);
		auto_time(v);
		return true;
	}
	if (rk->cancel) {
		// A cancel run (7.9): this radio's own next keyset dropped first: asked again until the view shows it gone (the
		// request can be lost, or come while the radio is busy). Ends once every member dropped the keyset (or is out
		// of sync), or after cancel_by: past the withdrawn changeover, so a member that stays on air and missed the
		// WITHDRAW is still tried before its clock would change it over. One that was off is told at its HELLO
		if (shown && (int32_t)(now - rk->drop_at) >= 2000) {
			radio_req_otar(RADIO_OTAR_DROP_NEXT, rk->kid);
			rk->drop_at = now;
		}
		// This radio changed over to the withdrawn keyset before its own drop was made (the request came late): too
		// late to cancel. No more WITHDRAW, the withdrawn number forgotten, and every member sent the key flagged now
		// instead, so those that dropped it change over too and the net stays together
		if (!shown && v->otar.on && v->otar.kid == rk->kid && v->otar.keyset == rk->keyset) {
			bool key = codeplug_traffic_key(rk->system, DMR_AES_ALG_AES256, rk->kid, rk->tek, OTAR_KEY_LEN) ==
				   (int)OTAR_KEY_LEN;
			cut_put(0, 0, now);
			if (!key) {
				rk_free();
				return true;
			}
			(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, rk->tek, OTAR_KEY_LEN, rk->kcv);
			rk->cancel = false;
			rk->now = true;
			rk->changeover = 0;
			run_again(rk, now);
			return true;
		}
		bool left = false;
		for (uint8_t i = 0; i < rk->n; i++)
			left |= rk->m[i].state != UI_RK_OK && rk->m[i].state != UI_RK_SYNC;
		if ((!left || (int32_t)(now - rk->cancel_by) >= 0) && rk->cur == 0xFF) {
			rk_free();
			return true;
		}
	} else if (rk->now) {
		// The too-late cancel's key, flagged now: ends once every member has it (but those held for approval, 46)
		bool left = false;
		for (uint8_t i = 0; i < rk->n; i++)
			left |= rk->m[i].state != UI_RK_OK && rk->m[i].state != UI_RK_SYNC && rk->m[i].state != UI_RK_HELD;
		if (!left && rk->cur == 0xFF) {
			rk_free();
			return true;
		}
	} else if (!shown) {
		// Changed over by the clock (not by hand): CHANGEOVER for the members that have no clock (otar.md 9)
		// (under radio silence too: the end of the user's own rekey, which members without a clock wait for)
		if (rk->changeover != 0 && !eng.co_hand && v->otar.on && v->otar.kid == rk->kid)
			(void)co_start(v, rk->kid, rk->keyset, n->net_id, n->rank, false);
		eng.co_hand = false;
		run_mark(false, 0, now);
		rk_free();
		return true;
	}
	if (rk->cur != 0xFF) {
		if ((int32_t)(now - rk->ack_by) >= 0) {
			rk->m[rk->cur].state = UI_RK_FAIL;
			rk->m[rk->cur].due = now + rk_retry(rk, &rk->m[rk->cur]);
			rk->cur = 0xFF;
			return true;
		}
		return false;
	}
	// Not between a revoke's ROSTER or a silent revoke's REKEY and its ACK: those go during a run (ros_step, 7.12)
	// ... nor a wipe's or a silence's and its answer: the member's "wiped" came while this radio sent the run's next
	// REKEY, and the screen said "no answer" for a radio that had wiped (each waits 20 s at most, three times)
	// ... nor a LOCATE's or an INVENTORY's (36): quiet names them all
	if (eng.out_len != 0 || eng.sending || !quiet())
		return false;
	for (uint8_t i = 0; i < rk->n; i++) {
		rk_member_t *mm = &rk->m[i];
		if (mm->state == UI_RK_OK || mm->state == UI_RK_SYNC || (int32_t)(now - mm->due) < 0)
			continue;
		// Held for approval (46): not sent the key, shown so; approved, sent it at once. A cancel's WITHDRAW goes
		bool held = !rk->cancel && xp_held(mm->id);
		if (held != (mm->state == UI_RK_HELD)) {
			mm->state = held ? UI_RK_HELD : UI_RK_WAIT;
			mm->due = now;
			return true;
		}
		if (held)
			continue;
		// Revoked since the run started (7.5): never sent the key, nor a WITHDRAW; out of the run
		if (!member_ok(mm->id)) {
			rk_drop(rk, i);
			return true;
		}
		uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
		if (!pair_keys(v->dmr.own_id, mm->id, n->net_id, ukek, kmac)) {
			mm->state = UI_RK_FAIL;
			mm->due = now + rk_retry(rk, mm);
			continue;
		}
		otar_msg_t m;
		memset(&m, 0, sizeof m);
		m.net_id = n->net_id;
		m.rank = n->rank;
		m.msgnum = next_msgnum(now);
		m.keyset = rk->keyset;
		m.ckr = 1;
		m.kid = rk->kid;
		m.changeover = rk->changeover;
		m.flags = rk->now ? OTAR_RK_NOW : rk->changeover != 0 ? OTAR_RK_CLOCK : 0u;
		if (m.flags == OTAR_RK_CLOCK && !rk->cancel && gps_known(mm->id) && gps_clock(v) &&
		    !(pol_cur()->flags & OTAR_POL_NO_GPS_TIME))
			m.flags |= OTAR_RK_NO_TIME;	// its TIME left out (tm_send): it asks if its clock isn't GPS (48.1)
		otar_addr_t a = { v->dmr.own_id, mm->id };
		int len;
		if (rk->cancel) {
			len = otar_withdraw_build(eng.out, &a, kmac, &m);
		} else {
			memcpy(m.tek, rk->tek, OTAR_KEY_LEN);
			len = otar_rekey_build(eng.out, &a, ukek, kmac, &m);
		}
		crypto_wipe(&m, sizeof m);
		crypto_wipe(ukek, sizeof ukek);
		crypto_wipe(kmac, sizeof kmac);
		out_set(mm->id, false, len);
		mm->sent = (uint32_t)eng.out[5] << 24 | (uint32_t)eng.out[6] << 16 | (uint32_t)eng.out[7] << 8 | eng.out[8];
		mm->state = UI_RK_SENT;
		mm->tries++;
		rk->cur = i;
		rk->ack_by = now + ACK_WAIT_MS;
		return true;
	}
	return false;
}

// A NETCHAN (7.8) to member `to` under the pair's MAC key: the net's channel as this radio holds it; a MOVE (7.13) when
// move, from a move's run only (an answer to a HELLO after a move sent MOVE again, and the member went there again
// and said so: found on the bench). Its message number
static uint32_t chan_out(const radio_view_t *v, const otar_net_t *n, uint32_t to, const uint8_t kmac[OTAR_KEY_LEN],
			 bool move, uint32_t now)
{
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	chan_get(&m->chan);
	m->sched = sched_get(&m->sched_at);	// the net's rekey schedule (44)
	if (m->sched == 0 || m->sched_at > 0xFFFFFFu)
		m->sched = 0, m->sched_at = 0;
	otar_addr_t a = { v->dmr.own_id, to };
	out_set(to, false, move ? otar_move_build(eng.out, &a, kmac, m) : otar_netchan_build(eng.out, &a, kmac, m));
	return m->msgnum;
}

// The net control's roster run: the net's channel wanted at member d, after its entries (7.8): on every run to every
// member and on one to a member just added; not on one entry's run (a rank, a revoke)
static bool ros_chan_wanted(const otar_member_t *d, uint32_t own)
{
	otar_chan_t c;
	chan_get(&c);
	return c.rx_hz != 0 && d->id != own && !(d->flags & OTAR_M_REVOKED) && !eng.ros.one && eng.ros.names_to == 0 &&
	       (eng.ros.chan_only || eng.ros.only == 0 || d->id == eng.ros.only);
}

// The net control's roster run: is entry e wanted at member d?
static bool ros_wanted(const otar_member_t *d, const otar_member_t *e, uint32_t own)
{
	if (d->id == own || ((d->flags & OTAR_M_REVOKED) && !(eng.ros.one && d->id == eng.ros.only)))
		return false;	// a radio just revoked still gets its own entry (Removed from the net)
	if (eng.ros.one)
		return e->id == eng.ros.only && (d->id != eng.ros.only || eng.ros.to_it);
	if (eng.ros.names_to != 0) {
		char nm[OTAR_NAME_LEN + 1];
		return d->id == eng.ros.names_to && otar_name_get(e->id, nm) >= 0;
	}
	if (e->id == d->id) {
		// A member's own entry, which it holds already: when it carries a limit (46), on every run to it; in a whole
		// roster's run for its name too (otar.md 45), so Send roster puts right a rename it missed
		if ((e->flags & OTAR_M_XP_MASK) != 0 && (eng.ros.only == 0 || d->id == eng.ros.only))
			return true;
		char nm[OTAR_NAME_LEN + 1];
		return eng.ros.only == 0 && otar_name_get(e->id, nm) >= 0;
	}
	if (eng.ros.only == 0)
		return true;
	// A member just added: every entry but the revoked members'. Each is a message of its own, a minute and more of
	// tries through a repeater (found on air 2026-11-30: three revoked bench radios held the channel after a join), and
	// a radio not on its roster is refused all the same. A revoked net control's is sent: it ranks the net's controls
	if (d->id == eng.ros.only && (e->flags & OTAR_M_REVOKED) && e->rank == 0)
		return false;
	return e->id != own && ((d->id == eng.ros.only) != (e->id == eng.ros.only));
}

// The net's policy (otar.md 58.4) to radio d under the pair's MAC key: the PIN's salt and hash with it when d is a net
// control. Its message number
static uint32_t pol_out(const radio_view_t *v, const otar_net_t *n, const otar_member_t *d,
			const uint8_t kmac[OTAR_KEY_LEN], uint32_t now)
{
	const otar_policy_t *p = pol_cur();
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	m->net_id = n->net_id;
	m->rank = n->rank;
	m->msgnum = next_msgnum(now);
	m->flags = p->flags;
	m->pol.co_min = otar_policy_co_min(p->co);
	m->pol.xp = p->xp;
	m->has_pin = d->rank != 0 && p->pin_set;	// a member is never sent the PIN (58.3)
	if (m->has_pin) {
		memcpy(m->pol.salt, p->salt, OTAR_PIN_SALT_LEN);
		memcpy(m->pol.hash, p->hash, OTAR_PIN_HASH_LEN);
	}
	msg_out(v->dmr.own_id, d->id, kmac, otar_policy_build, m);
	uint32_t num = m->msgnum;
	crypto_wipe(m, sizeof *m);
	return num;
}

// The net control's roster run: the net's policy wanted at radio d, after the net's channel (58.4): from the authority
// alone (a member takes it from no other) of a net that has a policy, on a policy run to every radio, on every run of
// the whole roster and a join's, and to a radio whose rank changed
static bool ros_pol_wanted(const otar_member_t *d, uint32_t own)
{
	if (d->id == own || (d->flags & OTAR_M_REVOKED) || eng.ros.chan_only || eng.ros.names_to != 0 || authority() != own)
		return false;
	(void)pol_cur();
	if (!pol.rec)
		return false;	// a net with no policy record (an older one): every radio holds the default
	if (eng.ros.pol_only)
		return true;
	if (eng.ros.one)
		return eng.ros.pol_to_it && d->id == eng.ros.only;
	return eng.ros.only == 0 || d->id == eng.ros.only;
}

// Member id's flag bit (OTAR_M_OWED, OTAR_M_DSLOT) to be set or cleared (owed_step). The last word for a member's bit
// wins; a full queue drops the note (its next miss or HELLO notes it again)
static void owed_note(uint32_t id, uint8_t bit, bool set)
{
	for (uint8_t i = 0; i < eng.owed_n; i++)
		if (eng.owed_q[i].id == id && eng.owed_q[i].bit == bit) {
			eng.owed_q[i].set = set;
			return;
		}
	if (eng.owed_n < sizeof eng.owed_q / sizeof eng.owed_q[0]) {
		eng.owed_q[eng.owed_n].id = id;
		eng.owed_q[eng.owed_n].bit = bit;
		eng.owed_q[eng.owed_n++].set = set;
	}
}

// A ROSTER not taken: counted, and a name in it owed to that member (otar.md 45)
static void ros_fail(uint32_t dst)
{
	eng.ros.failed++;
	if (eng.ros.named)
		owed_note(dst, OTAR_M_OWED, true);
}

// ros_step's search: the first entry from index at on that member d wants, from one walk of the roster. Until
// 2026-12-05 each entry looked at was a walk of its own, each walk reading the whole codeplug area: a one-entry run on
// a full roster looked at 64 entries per member, a few thousand walks before its last ROSTER went
typedef struct {
	const otar_member_t *d;
	otar_member_t *e;	// the entry found
	uint32_t own;
	uint16_t at, i;		// the first index looked at; the next index walked
	uint8_t names;		// name lookups left (a names-only run looks one up per entry)
	bool hit, out;		// found; stopped at the lookups' limit
} ros_find_t;

static bool ros_find_scan(const otar_member_t *m, void *ctx)
{
	ros_find_t *f = ctx;
	if (f->i < f->at) {
		f->i++;
		return true;
	}
	if (eng.ros.names_to != 0 && f->d->id == eng.ros.names_to && f->names-- == 0) {
		f->out = true;	// the next tick goes on from f->i
		return false;
	}
	if (ros_wanted(f->d, m, f->own)) {
		*f->e = *m;
		f->hit = true;
		return false;
	}
	f->i++;
	return true;
}

// The net control's roster run: the next wanted pair, its ROSTER out, then its ACK (on_member) or a try again
static __attribute__((noinline)) bool ros_step(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	// Not during a rekey run, but for one entry's run (a revoke made during the run, ui_svc_net_revoke: the net is
	// told now, not at a changeover hours away), between the run's REKEYs
	if (!eng.ros.on ||
	    (eng.rk != NULL && ((!eng.ros.one && eng.ros.names_to == 0 && !eng.ros.pol_only) || eng.rk->cur != 0xFF)) ||
	    net.want_put || net.job_running)
		return false;	// this radio's own roster write goes first (a rank or a revoke)
	if (eng.ros.waiting) {
		if ((int32_t)(now - eng.ros.ack_by) < 0)
			return false;
		eng.ros.waiting = false;
		// The radio a revoke is about, told it is out: one try. It may be lost or out of reach, and its tries held the
		// channel for a minute while the net needed it (found through a repeater, 2026-11-29); the other members, who
		// must learn of the revoke, get all their tries
		uint8_t tries = eng.ros.one && eng.ros.to_it && eng.ros.dst == eng.ros.only ? 1u : ROS_TRIES;
		if (++eng.ros.tries >= tries) {
			// A member that didn't answer this entry is off or out of reach: the next member, not the same tries for
			// each of its entries (two members off held the channel 20 minutes after a revoke, bench 2026-12-09).
			// What it missed it gets as any member back does (owed names, its HELLO)
			ros_fail(eng.ros.dst);
			eng.ros.dst_i++;
			eng.ros.ent_i = 0;
			eng.ros.tries = 0;
		}
		return true;
	}
	if (eng.out_len != 0 || eng.sending || !quiet())
		return false;
	otar_member_t *d = &eng.ros_d, *e = &eng.ros_e;
	for (unsigned k = 0; k < ROS_SCAN; k++) {
		uint16_t total = 0;
		if (otar_roster_window(eng.ros.dst_i, d, 1, &total) != 1) {
			eng.ros.on = false;	// every member done
			eng.ros.done = true;
			eng.ros.done_at = now;
			if (eng.ros.one)
				eng.untold_done = eng.ros.only;	// a revoke's run: told (untold_step)
			if (eng.ros.names_to != 0 && eng.ros.failed == 0)
				owed_note(eng.ros.names_to, OTAR_M_OWED, false);	// every named entry taken
			if (eng.ros.move) {	// 7.13: every member told, this radio follows last
				otar_chan_t c;
				chan_get(&c);
				eng.mv.num = eng.ros.move_num;
				memcpy(eng.mv.name, c.name, OTAR_CHAN_NAME);
				eng.mv.name[OTAR_CHAN_NAME] = 0;
				eng.mv.due = true;
			}
			return true;
		}
		if (eng.ros.chan_only && eng.ros.ent_i < total)
			eng.ros.ent_i = total;		// the net's channel alone
		if (eng.ros.pol_only && eng.ros.ent_i < total + 1u)
			eng.ros.ent_i = (uint16_t)(total + 1u);	// the policy alone
		if (eng.ros.ent_i < total) {
			// The next entry it wants, from one walk: none left, the entries are done for this member
			ros_find_t f = { .d = d, .e = e, .own = v->dmr.own_id, .at = eng.ros.ent_i, .names = ROS_SCAN };
			(void)otar_roster_each(ros_find_scan, &f);
			eng.ros.ent_i = f.hit || f.out ? f.i : total;
			if (f.out)
				return false;
			if (f.hit && f.i >= total)
				total = (uint16_t)(f.i + 1u);	// an entry stored between the two walks: still an entry
		}
		// After the entries, the net's channel (7.8): entry position total; then the net's policy (58.4): total + 1.
		// Each one's ACK, as an entry's, moves past it
		bool chan = eng.ros.ent_i == total && ros_chan_wanted(d, v->dmr.own_id);
		bool pol_now = eng.ros.ent_i == total + 1u && ros_pol_wanted(d, v->dmr.own_id);
		if (eng.ros.ent_i >= total && !chan && !pol_now) {
			if (eng.ros.ent_i == total) {
				eng.ros.ent_i++;	// no channel: the policy next
			} else {
				eng.ros.dst_i++;
				eng.ros.ent_i = 0;
			}
			continue;
		}
		if (chan || pol_now) {
			(void)pair_get(v->dmr.own_id, d->id, n->net_id);
			if (!eng.pair_ok) {
				eng.ros.failed++;
				eng.ros.ent_i++;
				return true;
			}
			eng.ros.named = false;
			eng.ros.sent_num = pol_now ? pol_out(v, n, d, eng.kmac, now) :
					   chan_out(v, n, d->id, eng.kmac, eng.ros.move, now);
			eng.ros.dst = d->id;
			eng.ros.waiting = true;
			eng.ros.ack_by = now + ACK_WAIT_MS;
			return true;
		}
		// e: the entry at ent_i, found wanted above
		(void)pair_get(v->dmr.own_id, d->id, n->net_id);
		if (!eng.pair_ok) {
			eng.ros.failed++;
			eng.ros.ent_i++;
			return true;
		}
		otar_msg_t *m = &eng.ros_m;
		memset(m, 0, sizeof *m);
		m->net_id = n->net_id;
		m->rank = n->rank;
		m->msgnum = next_msgnum(now);
		e->flags &= XP_M_SENT;	// this radio's own flags stay here
		otar_member_pack(e, m->rec);
		// Its name with it, when it was ever given one (otar.md 45): the 55-octet form for a member never named, so
		// a net that names nobody works with builds from before
		m->has_name = otar_name_get(e->id, m->name) >= 0;
		eng.ros.named = m->has_name;
		msg_out(v->dmr.own_id, d->id, eng.kmac, otar_roster_build, m);
		eng.ros.dst = d->id;
		eng.ros.sent_num = m->msgnum;
		eng.ros.waiting = true;
		eng.ros.ack_by = now + ACK_WAIT_MS;
		return true;
	}
	return false;
}

// A member: its TEK stored (or not), the next keyset, then the ACK
static __attribute__((noinline)) void tek_stored(const radio_view_t *v, uint32_t now)
{
	eng.tek_due = false;
	eng.tek_done = false;
	crypto_wipe(eng.tek, sizeof eng.tek);
	eng.ack.result = eng.tek_ok ? OTAR_ACK_STORED : OTAR_ACK_STORE_FAILED;
	if (eng.tek_ok && eng.tek_reset) {
		// The net's active keyset, this radio's keysets started again from it (7.12)
		radio_req_otar(RADIO_OTAR_RESET, eng.tek_kid | ((uint32_t)eng.tek_ks << 8) |
						 (eng.tek_reset == 2u ? OTAR_RESET_KEEP_NEXT : 0u));
	} else if (eng.tek_ok) {
		radio_req_otar(RADIO_OTAR_NEXT_AT, eng.tek_kid | (eng.tek_at << 8));
		// The net's number, not this radio's own count; with it the rank of the backup that sent the key
		radio_req_otar(RADIO_OTAR_NEXT_KS, eng.tek_ks | ((uint32_t)eng.tek_by << OTAR_NEXT_KS_BY_SHIFT));
		if (eng.tek_now)
			radio_req_otar(RADIO_OTAR_NOW, 0);	// the net's active key: this radio catches up (otar.md 9)
		if (eng.tek_drop)
			radio_req_otar(RADIO_OTAR_DROP_PREV, 0);	// ... and the key it held goes at once (7.12)
	}
	// The answer to its HELLO (9), now that the key is stored: one that couldn't be stored isn't, and it asks again.
	// Until 2026-11-28 any REKEY from its net control ended the asking, a refused one too
	if (eng.tek_ok)
		hello_key(eng.ack_to);
	eng.tek_now = false;
	eng.tek_drop = false;
	eng.tek_reset = 0;
	eng.ack.msgnum = next_msgnum(now);
	msg_out(v->dmr.own_id, eng.ack_to, eng.kmac, otar_ack_build, &eng.ack);
}

// A net control: the net's active key to member to, as a REKEY with OTAR_RK_NOW (and reset). Its message number, 0
// when nothing went (OTAR off here, the member revoked or gone, no pair key)
static __attribute__((noinline)) uint32_t act_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, bool reset,
						   uint32_t now)
{
	otar_member_t mm;
	if (!v->otar.on || !otar_roster_find(to, &mm) || (mm.flags & OTAR_M_REVOKED)) {
		otar_note_dbg(OTAR_DBG_ACT, 0x41u);
		return 0;
	}
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	uint32_t num = 0;
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	bool pk = pair_keys(v->dmr.own_id, to, n->net_id, ukek, kmac);
	int tk = pk ? codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, v->otar.kid, m->tek, OTAR_KEY_LEN) : -1;
	otar_note_dbg(OTAR_DBG_ACT, !pk ? 0x42u : tk != (int)OTAR_KEY_LEN ? (uint8_t)(0x50u | (tk < 0 ? 0xFu : (unsigned)tk & 0xFu)) : 0x43u);
	if (pk && tk == (int)OTAR_KEY_LEN) {
		m->net_id = n->net_id;
		m->rank = n->rank;
		m->msgnum = next_msgnum(now);
		m->keyset = v->otar.keyset;
		m->ckr = 1;
		m->kid = v->otar.kid;
		m->flags = (uint8_t)(OTAR_RK_NOW | (reset ? OTAR_RK_RESET : 0u));
		otar_addr_t a = { v->dmr.own_id, to };
		int bl = otar_rekey_build(eng.out, &a, ukek, kmac, m);
		out_set(to, false, bl);
		num = eng.out_len != 0 ? m->msgnum : 0u;
		if (num == 0)
			otar_note_dbg(OTAR_DBG_ACT, (uint8_t)(m->msgnum == 0 ? 0x44u : bl <= 0 ? 0x45u : 0x46u));
	}
	crypto_wipe(m, sizeof *m);
	crypto_wipe(ukek, sizeof ukek);
	crypto_wipe(kmac, sizeof kmac);
	return num;
}

// ... to a member that said HELLO without it (otar.md 9). Sent once: the member says HELLO again at its next start if
// it didn't take it
static __attribute__((noinline)) void cu_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.cu_to;
	eng.cu_to = 0;
	(void)act_send(v, n, to, eng.cu_reset, now);
}

// A net control: the withdrawn keyset (otar_cut, 7.9) to a member whose HELLO said it holds it as its next (it was off
// during the cancel run). Sent once: the member says HELLO again at its next start
static __attribute__((noinline)) void wd_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.wd_to;
	eng.wd_to = 0;
	otar_member_t mm;
	uint8_t kid;
	uint32_t ks = cut_get(&kid);
	if (ks == 0 || !otar_roster_find(to, &mm) || (mm.flags & OTAR_M_REVOKED))
		return;
	uint8_t ukek[OTAR_KEY_LEN], kmac[OTAR_KEY_LEN];
	otar_msg_t *m = &eng.ros_m;
	memset(m, 0, sizeof *m);
	if (pair_keys(v->dmr.own_id, to, n->net_id, ukek, kmac)) {
		m->net_id = n->net_id;
		m->rank = n->rank;
		m->msgnum = next_msgnum(now);
		m->keyset = ks;
		m->kid = kid;
		msg_out(v->dmr.own_id, to, kmac, otar_withdraw_build, m);
	}
	crypto_wipe(m, sizeof *m);
	crypto_wipe(ukek, sizeof ukek);
	crypto_wipe(kmac, sizeof kmac);
}

static __attribute__((noinline)) void ch_send(const radio_view_t *v, const otar_net_t *n, uint32_t now);
static __attribute__((noinline)) void po_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, uint32_t now);

// A net control: what its answers to HELLOs still owe (eng.hans[].todo), one message per call, member by member. The
// WITHDRAW (only with no run open; a rekey run replaces the withdrawn key at the member anyway) or the catch-up
// REKEY first. The time and the net's channel follow once the member has stored the key and sent its ACK
// (ACK_WAIT_MS on: sent at once they met that ACK on the air, and a member drops TIME while it stores a key); TIME
// has no answer, so it is sent a second time, an ACK's wait after the first. During a rekey run too, between its
// REKEYs (32). Dropped under radio silence, as every answer (radio-silence.md 3). True: something was sent or dropped
static __attribute__((noinline)) bool ans_step(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	bool silent = radio_silent(), changed = false;
	for (unsigned i = 0; i < HELLO_ANS_N; i++) {
		__typeof__(eng.hans[0]) *h = &eng.hans[i];
		if (h->todo == 0)
			continue;
		if (silent || h->id == 0 || xp_held(h->id)) {
			h->todo = 0;	// ... nor to a member held since its answer (46): no key, time or channel
			continue;
		}
		if (eng.out_len != 0 || eng.sending || eng.ros_due || !quiet())
			return changed;
		if (h->todo & ANS_WD) {
			if (eng.rk != NULL && eng.rk->cancel)
				continue;	// after the cancel run
			h->todo &= (uint8_t)~ANS_WD;
			changed = true;
			if (eng.rk == NULL) {
				eng.wd_to = h->id;
				wd_send(v, n, now);
				return true;
			}
		}
		if (h->todo & ANS_CU) {
			eng.cu_to = h->id;
			eng.cu_reset = (h->todo & ANS_CU_RESET) != 0;
			h->todo &= (uint8_t)~(ANS_CU | ANS_CU_RESET);
			cu_send(v, n, now);
			if (h->todo != 0) {
				h->todo |= ANS_HOLD;
				h->due = now + ACK_WAIT_MS;
			}
			return true;
		}
		if ((h->todo & ANS_HOLD) && (int32_t)(now - h->due) < 0)
			continue;
		h->todo &= (uint8_t)~ANS_HOLD;
		if (h->todo & ANS_TM) {
			h->todo &= (uint8_t)~ANS_TM;
			if (member_ok(h->id)) {
				time_out(v, n, h->id, now);
				h->todo |= ANS_TM2;
				h->due = now + ACK_WAIT_MS;
			}
			return true;
		}
		if (h->todo & ANS_CH) {
			h->todo &= (uint8_t)~ANS_CH;
			eng.ch_to = h->id;
			ch_send(v, n, now);
			return true;
		}
		if (h->todo & ANS_PO) {
			h->todo &= (uint8_t)~ANS_PO;
			po_send(v, n, h->id, now);
			return true;
		}
		if ((h->todo & ANS_TM2) && (int32_t)(now - h->due) >= 0) {
			h->todo &= (uint8_t)~ANS_TM2;
			if (member_ok(h->id))
				time_out(v, n, h->id, now);
			return true;
		}
	}
	return changed;
}

// A net control: the net's channel to a member whose HELLO it answered (7.8). Sent once, its ACK not waited for: the
// member asks again at its next start
static __attribute__((noinline)) void ch_send(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	uint32_t to = eng.ch_to;
	eng.ch_to = 0;
	otar_member_t mm;
	if (!otar_roster_find(to, &mm) || (mm.flags & OTAR_M_REVOKED))
		return;
	uint8_t kmac[OTAR_KEY_LEN];
	if (nc_kmac(v->dmr.own_id, to, n->net_id, false, now, kmac))
		(void)chan_out(v, n, to, kmac, false, now);
	crypto_wipe(kmac, sizeof kmac);
}

// A net control: the net's policy to a radio whose HELLO it answered (58.4). Sent once, its ACK not waited for, as the
// channel is
static __attribute__((noinline)) void po_send(const radio_view_t *v, const otar_net_t *n, uint32_t to, uint32_t now)
{
	otar_member_t mm;
	if (!otar_roster_find(to, &mm) || (mm.flags & OTAR_M_REVOKED))
		return;
	uint8_t kmac[OTAR_KEY_LEN];
	if (nc_kmac(v->dmr.own_id, to, n->net_id, false, now, kmac))
		(void)pol_out(v, n, &mm, kmac, now);
	crypto_wipe(kmac, sizeof kmac);
}

// Joined: Remote wipe and Share location on (otar.md 7.5, 7.7), as every net control's other remote controls are; the
// user may turn them off
#if CONFIG_DMR_AES
enum { JC_NONE, JC_SAVING, JC_SAVED, JC_FAILED, JC_WAIT, JC_GAVE_UP };
#endif

// What a join left half done belongs to that join: a net channel being made (not a save still running, which ends by
// itself), a member's SILENT copy still to go and the silence after it (the review's 1 and 4)
static void join_state_reset(void)
{
#if CONFIG_DMR_AES
	if (eng.jc.state != JC_SAVING) {
		eng.jc.state = JC_NONE;
		eng.jc.at = 0;
	}
#endif
	eng.sil_due = false;
	eng.sil_again = 0;
	crypto_wipe(eng.sil_ack, sizeof eng.sil_ack);
	eng.rk_after_start = false;
}

void ui_svc_net_joined(void)
{
	nl_add(UI_NL_JOINED, 0, SETTINGS_FIELD(otar_net.net_id));
	join_state_reset();
	pol_reset();	// the net's policy comes from its senior net control (otar.md 58.4)
	eng.manage_due = true;
	uint32_t now = hal_millis();
	eng.joined_at = now != 0 ? now : 1u;	// the authority's reset taken for a while (7.12)
	net.chan_due = true;	// the net's channel: the one it joined on, until its net control says another (7.8)
	settings_t *st = settings_begin();
	st->otar_wipe = 1u;
	st->otar_loc_off = 0u;	// Share location the same (7.7)
	st->otar_sil &= (uint8_t)~SETTINGS_OSIL_OFF;	// ... and Remote silence (7.11)
	settings_end(hal_millis());
}

// A member just joined that doesn't manage keys: it starts on the AES channel it is on, with that channel's key as
// its active one, as Net keys > Manage keys does. Its HELLO then tells the net control which key it holds, and the net
// control sends the net's active key if that isn't it (9). On another channel it stays unmanaged
#if CONFIG_DMR_AES
#define JC_WAIT_MS	30000u	// a saved net channel not tuned to by then (in no zone, or the user went elsewhere): given up
#define JC_RETRY_MS	3000u	// ... asked again this often meanwhile: the radio drops a channel change while it transmits
				// (found on the bench: the join's first messages went out just then) or before it has
				// read the channel saved

// The storage task: a copy of the channel the radio joined on (or the VFO's settings) saved as an AES channel on the
// system Generate a key makes, under key ID OTAR_CKRS (CKR 1, the net's: key IDs 1 to 3 are other CKRs, otar.md 23.5),
// named "NET" and the net's number. The channel it joined on is left as it was (a public repeater's stays clear)
static void jc_job(void *ctx)
{
	(void)ctx;
	static channel_t ch;	// large: not on the task's stack
	uint8_t system = ui_svc_aes_system_make();
	uint16_t num = codeplug_free_channel();
	bool ok = system != CODEPLUG_SYSTEM_NONE && num != 0;
	if (ok && eng.jc.from != 0) {
		ok = codeplug_channel(eng.jc.from, &ch) && ch.mode == RADIO_MODE_DMR;
	} else if (ok) {
		memset(&ch, 0, sizeof ch);
		ch.mode = RADIO_MODE_DMR;
		ch.bw = RADIO_BW_12K5;
		ch.rx_hz = eng.jc.rx_hz;
		ch.tx_hz = eng.jc.tx_hz;
		ch.color_code = eng.jc.cc;
		ch.timeslot = eng.jc.ts;
		ch.power = eng.jc.power;
	}
	// One already here (a join before, on the same frequencies): gone to again, not saved twice (the review's 6)
	uint16_t top = codeplug_channel_count();
	for (uint16_t k = 1; ok && k <= top; k++) {
		static channel_t c;
		if (codeplug_channel(k, &c) && c.mode == RADIO_MODE_DMR && c.kind == CODEPLUG_KIND_DMR_AES &&
		    c.system == system && c.aes_ref != 0 && otar_ckr(c.aes_ref) == 1u && c.rx_hz == ch.rx_hz &&
		    c.tx_hz == ch.tx_hz && c.color_code == ch.color_code && c.timeslot == ch.timeslot) {
			eng.jc.num = k;
			__atomic_store_n(&eng.jc.state, JC_SAVED, __ATOMIC_RELEASE);
			return;
		}
	}
	if (ok) {
		static const char hex[] = "0123456789ABCDEF";
		memset(ch.name, 0, sizeof ch.name);
		memcpy(ch.name, "NET ", 4);
		for (unsigned i = 0; i < 4; i++)
			ch.name[4 + i] = hex[(eng.jc.net_id >> (12u - 4u * i)) & 0x0Fu];
		ch.kind = CODEPLUG_KIND_DMR_AES;
		ch.system = system;
		ch.aes_ref = (uint16_t)(OTAR_CKRS + 1u);
		ch.aes_opts = 0;
		ok = codeplug_set_channel(num, &ch);
	}
	eng.jc.num = ok ? num : 0u;
	// num before state: the UI task reads num once it sees the state (the review's 2)
	__atomic_store_n(&eng.jc.state, ok ? JC_SAVED : JC_FAILED, __ATOMIC_RELEASE);
}
#endif

static void manage_joined(const radio_view_t *v)
{
#if CONFIG_DMR_AES
	// Nowhere to keep the net's key (a plain DMR channel or the VFO, no key updates yet): an AES channel is made for it,
	// then this radio goes there, and the next tick starts key updates on it (below)
	if (!v->otar.on && v->ch.mode == RADIO_MODE_DMR && v->ch.kind == CODEPLUG_KIND_NONE) {
		uint32_t now = hal_millis();
		switch (eng.jc.state) {
		case JC_NONE: {
			settings_t *st = settings_begin();
			eng.jc.net_id = st->otar_net.net_id;
			settings_end(0);
			eng.jc.from = v->vfo ? 0u : v->channel_number;
			eng.jc.rx_hz = v->ch.rx_hz;
			eng.jc.tx_hz = v->ch.tx_hz;
			eng.jc.cc = v->ch.color_code;
			eng.jc.ts = v->ch.timeslot;
			eng.jc.power = v->ch.power;
			eng.jc.state = JC_SAVING;
			if (!storage_job_post(jc_job, NULL))
				eng.jc.state = JC_NONE;		// another job is running: the next tick tries again
			return;
		}
		case JC_SAVED:
		case JC_FAILED: {
			// Said once: the UI goes to the channel saved, or says why none was (every system number or channel
			// taken, or the write failed)
			ui_event_t ev;
			memset(&ev, 0, sizeof ev);
			ev.kind = UI_EV_NET_CHAN_MADE;
			ev.ok = eng.jc.state == JC_SAVED;
			ev.index = eng.jc.num;
			if (ui_notify(&ev)) {
				eng.jc.state = ev.ok ? JC_WAIT : JC_GAVE_UP;
				eng.jc.at = now;
				eng.jc.since = now;
			}
			return;
		}
		case JC_WAIT:
			if ((uint32_t)(now - eng.jc.since) >= JC_WAIT_MS)
				break;
			if ((uint32_t)(now - eng.jc.at) >= JC_RETRY_MS) {
				// Not there yet: the UI tunes again, without saying it again (id 1)
				ui_event_t ev;
				memset(&ev, 0, sizeof ev);
				ev.kind = UI_EV_NET_CHAN_MADE;
				ev.ok = true;
				ev.id = 1;
				ev.index = eng.jc.num;
				if (ui_notify(&ev))
					eng.jc.at = now;
			}
			return;
		case JC_GAVE_UP:
			if ((uint32_t)(now - eng.jc.since) < JC_WAIT_MS)
				return;
			break;
		default:
			return;		// saving
		}
	}
	// A save still running is left to end (it writes the state): its result is dropped at the next join or close
	// (jc_reset), never taken for another join's (the review's 2)
	if (eng.jc.state == JC_SAVING)
		return;
	eng.jc.state = JC_NONE;
	eng.jc.at = 0;
#endif
	eng.manage_due = false;
	// Whether or not the radio holds the channel's key: one whose keys were cleared (or never loaded) manages them
	// all the same, says HELLO and gets the net's active key as a REKEY flagged now (9), all in the clear (dmr-data.md
	// 13.5). Found on air: a radio rejoined after Clear all keys stayed "Keys not managed" and never caught up
	// Only a radio not managing keys yet: starting again would reset its keysets to keyset 1 and with them its place
	// against older keysets (7.1). (Leave the net turns key updates off and erases the net's keys since 2026-11-29,
	// 39: a radio that leaves and joins again starts here and catches up as any member that joins)
	if (!v->otar.on && v->ch.mode == RADIO_MODE_DMR && v->ch.kind == CODEPLUG_KIND_DMR_AES && v->ch.aes_ref != 0) {
		radio_req_otar(RADIO_OTAR_START, (uint8_t)(v->ch.aes_ref - 1u));
		if (eng.rk_after_start)
			eng.rk_after_at = hal_millis();	// a net control's first-key rekey (Start, 6.1) waits from here, not
							// from Start: making the net's AES channel first can take longer than the give-up
	}
}

// The wait before a member's next HELLO, after its n-th went unanswered: 1 min, 5 min, then every 15 min. A net
// control away or off costs the channel one short message a quarter of an hour
static uint32_t hello_gap(uint8_t n)
{
	return n <= 1u ? 60000u : n == 2u ? 300000u : 900000u;
}

// A HELLO this radio sends by itself (at the start, a retry, on the net's voice) waits this long first: a slot of
// HELLO_GAP_MS, the time a net control gives one HELLO, picked by the radio's DMR ID among as many slots as the roster
// has entries (at most HELLO_JIT_SLOTS, a minute). A whole net switched on together, or hearing the same call, would
// otherwise ask in the same instant and again at every retry, and the net control works on one HELLO per slot (32).
// Request keys from the menu doesn't wait
static __attribute__((noinline)) uint32_t hello_jit(uint32_t own)
{
	uint16_t total = 0;
	(void)otar_roster_window(0, &eng.ros_e, 1, &total);
	uint32_t slots = total > HELLO_JIT_SLOTS ? HELLO_JIT_SLOTS : total;
	return slots < 2u ? 0u : ((own * 2654435761u) >> 16) % slots * HELLO_GAP_MS;
}

static bool nc_best(const otar_member_t *c, void *ctx)
{
	otar_member_t *nc = ctx;
	if (c->rank != 0 && !(c->flags & OTAR_M_REVOKED) && (nc->rank == 0 || c->rank < nc->rank))
		*nc = *c;
	return true;
}

// The net control a member's HELLO goes to (below) in *nc: false when the roster names none (a codeplug restored or
// erased since the join: only a join fills the roster again)
static bool nc_pick(otar_member_t *nc)
{
	nc->rank = 0;
	(void)otar_roster_each(nc_best, nc);
	return nc->rank != 0;
}

// A member asks its net control for keys (rekey request, 9): HELLO with the keysets it holds
static __attribute__((noinline)) void say_hello(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if (eng.hello.n < 0xFFu)
		eng.hello.n++;
	eng.hello.due = now + hello_gap(eng.hello.n) + hello_jit(v->dmr.own_id);
	eng.hello.state = UI_HELLO_ASKING;
	// To the best-ranked net control not revoked (net control 1 when it is there): a backup net control's keys may be
	// older
	otar_member_t *nc = &eng.ros_d;
	if (!nc_pick(nc) || !pair_keys(v->dmr.own_id, nc->id, n->net_id, eng.ukek, eng.kmac))
		return;
	uint32_t to = nc->id;
	eng.pair_id = to;
	eng.pair_serial = codeplug_kv_serial();
	eng.pair_ok = true;
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.net_id = n->net_id;
	m.msgnum = next_msgnum(now);
	m.keyset = eng.hello_differ ? 0u : v->otar.keyset;	// no keyset named: the net control sends its active key
	m.next_keyset = v->otar.has_next ? v->otar.next_keyset : 0u;
	m.flags = (uint8_t)((v->otar.has_next ? OTAR_HELLO_NEXT : 0u) | (v->otar.clock_ok ? 0u : OTAR_HELLO_NO_CLOCK));
	// Which key the active keyset's number stands for, where no next keyset's number is in the way, and whether
	// this radio's clock is one a net control may go by (38, run_proof): GPS or a net control's time, not one set
	// by hand or a backed clock nobody knows the setting of
	if (v->otar.on && !v->otar.has_next && m.keyset != 0 && key_kcv(v->otar.system, v->otar.kid, m.kcv))
		m.flags |= OTAR_HELLO_KCV;
	if (v->otar.clock_ok && (v->otar.clock_src == UTC_SRC_GPS || v->otar.clock_src == UTC_SRC_NET))
		m.flags |= OTAR_HELLO_CLOCK;
	if (v->otar.clock_ok && v->otar.clock_src == UTC_SRC_GPS)
		m.flags |= OTAR_HELLO_GPS;	// a rekey's TIME is nothing to it (48.1)
	if (eng.time_ask)
		m.flags |= OTAR_HELLO_TIME;
	m.flags |= OTAR_HELLO_DSLOT;	// this build takes the net's data on a repeater's other slot (60)
	msg_out(v->dmr.own_id, to, eng.kmac, otar_hello_build, &m);
	eng.hello.to = to;
	eng.hello.num = m.msgnum;
	eng.hello.sent_at = now;
}

// A member: its net control's ACK of its HELLO (9): up to date (or the net control manages no keys). Asked no more
// True: the message was the answer to this radio's HELLO (taken, or dropped as a replay); false: something else (a net
// control then looks at it as a member's ACK, engine_tick)
static __attribute__((noinline)) bool on_hello_ack(const radio_view_t *v, const uint8_t *msg, int len, uint32_t src,
						   const otar_net_t *n, uint32_t now)
{
	if (!eng.hello.on || src != eng.hello.to || eng.hello.num == 0)
		return false;
	if (!pair_get(v->dmr.own_id, src, n->net_id))
		return false;
	otar_addr_t a = { src, v->dmr.own_id };
	otar_msg_t *m = &eng.ros_m;
	if (!otar_open(msg, len, &a, NULL, eng.kmac, m) || m->net_id != n->net_id || m->echo != eng.hello.num ||
	    (m->result != OTAR_ACK_CURRENT && m->result != OTAR_ACK_NOT_MANAGED && m->result != OTAR_ACK_APPROVAL))
		return false;
	// Held by the net control for approval (46): said, and asked again more slowly (hello_gap) so the key comes once
	// it's approved. Not a contact: a held radio that took it as one would keep its keys past its own limit
	if (m->result == OTAR_ACK_APPROVAL) {
		if (xp_take_quiet(src, m->msgnum, now)) {
			eng.hello.due = now + hello_gap(eng.hello.n);
			eng.hello.state = UI_HELLO_HELD;
			eng.hello_differ = false;
		}
		return true;
	}
	if (!take_msgnum(src, m->msgnum, now))
		return true;
	// "Up to date" is by the keyset number this radio named. With the net control's own number and its key's check
	// value in the answer (none from an older build: zeros), the same number with another key is not up to date: this
	// radio took another net control's key under it (10). It asks again naming no keyset, and takes the authority's
	// active key, sent flagged now, under its own number (on_rekey)
	uint8_t have[KCV_LEN];
	if (m->result == OTAR_ACK_CURRENT && (m->kcv[0] | m->kcv[1] | m->kcv[2]) != 0 && v->otar.on &&
	    m->keyset == v->otar.keyset && !eng.hello_differ &&
	    !(key_kcv(v->otar.system, v->otar.kid, have) && memcmp(have, m->kcv, KCV_LEN) == 0)) {
		eng.hello_differ = true;
		eng.hello.due = now + HELLO_GAP_MS;
		return true;
	}
	// The net control manages no keys yet (a net just started): asked again, more slowly each time (hello_gap), until it
	// does. Until 2026-11-29 the member stopped asking, and once the net control turned key updates on it waited for
	// someone to press Request rekey (found on the bench)
	if (m->result == OTAR_ACK_NOT_MANAGED) {
		eng.hello.due = now + hello_gap(eng.hello.n);
		eng.hello.state = UI_HELLO_ASKING;
		eng.hello_differ = false;
		return true;
	}
	eng.hello.on = false;
	eng.hello.asked = false;
	eng.hello_differ = false;
	eng.hello.state = UI_HELLO_CURRENT;
	return true;
}

uint8_t ui_svc_net_request_keys(const radio_view_t *v)
{
	otar_net_t n;
	net_read(&n);
	bool member = (n.flags & OTAR_NET_IN) && n.rank == 0 && !(n.flags & OTAR_NET_REMOVED), pair = has_key(&n);
	crypto_wipe(&n, sizeof n);
	if (!member)
		return UI_NET_NO_MEMBER;
	// No key pair, or no net control on the roster (a codeplug restored or erased since the join): nobody can be asked
	// and nothing asked could be opened. Only a join puts that back. Until 2026-11-29 the HELLO went nowhere, unsaid
	if (!pair || !nc_pick(&eng.ros_d))
		return UI_NET_REJOIN;
	uint32_t now = hal_millis();
	if (eng.hello.n != 0 && (uint32_t)(now - eng.hello.sent_at) < HELLO_REQ_MS)
		return UI_NET_BUSY;
	if (!v->otar.on) {
		// A member that manages no keys (its key store emptied, found on the bench: another firmware ran): key updates
		// start on the net's AES channel on view, as at a join (manage_joined), and the HELLO names no keyset, so the
		// net control answers with the net's active key flagged now, which this radio takes and switches to (on_rekey).
		// Until 2026-11-29 the request was refused ("Turn on key updates first"), and that wanted the key it lacked
		if (v->ch.mode != RADIO_MODE_DMR || v->ch.kind != CODEPLUG_KIND_DMR_AES || v->ch.aes_ref == 0 ||
		    !ui_svc_net_on_chan(v))
			return UI_NET_NOT_AES;
		radio_req_otar(RADIO_OTAR_START, (uint8_t)(v->ch.aes_ref - 1u));
		eng.hello_differ = true;
	}
	eng.hello.on = true;
	eng.hello.asked = true;
	eng.hello.n = 0;
	eng.hello.due = now;
	return UI_NET_OK;
}

// A member that hears voice it can't decrypt asks for keys by itself (otar.md 30): a HELLO as Request keys sends, not
// marked asked, so radio silence holds it as the HELLO at start. Only for a call on the channel whose keys it manages,
// under an AES-256 key ID none of its keysets names (the PI header's), at most once per AUTO_REQ_GAP_MS, and not while
// a HELLO is pending (its retries go on as they are). True: a HELLO is due
// It asks too on a call heard under its next keyset's key, from a radio on the roster (32): nobody transmits under a
// key before the net changed over to it, so this radio missed the changeover (the three CHANGEOVER copies, with no
// clock or a wrong one) and transmits under the old key, which the others drop after the overlap. Its net control's
// answer, the active key flagged now, changes it over (on_rekey). Not when its own clock changes it over within
// NEXT_SOON_MIN: a member whose clock runs a little ahead is then heard under the next key by every other
static bool auto_req(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	const radio_otar_view_t *o = &v->otar;
	bool missed = v->dmr.key_missed != eng.miss_seen, next = o->next_heard != eng.next_seen;
	if (!missed && !next)
		return false;
	eng.miss_seen = v->dmr.key_missed;
	eng.next_seen = o->next_heard;
	uint8_t kid = v->dmr.key_missed_kid;
	bool held = (o->has_kid && kid == o->kid) || (o->has_next && kid == o->next_kid) || (o->has_prev && kid == o->prev_kid);
	bool managed = v->ch.mode == RADIO_MODE_DMR && v->ch.kind == CODEPLUG_KIND_DMR_AES && v->ch.system == o->system;
	if ((n->flags & OTAR_NET_REMOVED) || !o->on || !managed)
		return false;
	uint32_t caller = v->dmr.state != RDMR_IDLE ? v->dmr.call.src : v->dmr.last.src;
	// A call "under the next key" is a key ID in a voice header and a DMR ID as its source: anybody can send both
	// without a key. So all it ever does is make this radio say one HELLO, whose answer is checked (36): a net
	// control never changes over on it (run_proof). And the HELLOs are bounded: one per AUTO_REQ_GAP_MS, the gap
	// doubled with each ask no key came of, up to AUTO_REQ_MAX_MS; a key received sets it back (hello_got). Forged
	// headers sent without end draw 6 HELLOs from a member in the first 3 hours and one an hour after that
	uint32_t gap = eng.auto_n >= 5u ? AUTO_REQ_MAX_MS : AUTO_REQ_GAP_MS << eng.auto_n;
	if (eng.hello.on || radio_silent() || (eng.auto_asked && (uint32_t)(now - eng.auto_at) < gap))
		return false;
	bool want = missed && !held && v->dmr.key_missed_alg == DMR_AES_ALG_AES256;
	if (!want && next && o->has_next &&
	    !(o->by_clock && o->clock_ok && o->changeover != 0 && o->changeover <= o->now_min + NEXT_SOON_MIN))
		want = member_ok(caller);
	// A backup net control asks the authority, as a member does (hello_from); the authority has nobody to ask
	if (!want || (n->rank != 0 && authority() == v->dmr.own_id))
		return false;
	eng.auto_asked = true;
	eng.auto_at = now;
	if (eng.auto_n < 5u)
		eng.auto_n++;
	eng.hello.on = true;
	eng.hello.asked = false;
	eng.hello.n = 0;
	eng.hello.due = now + hello_jit(v->dmr.own_id);
	return true;
}

// A member tuned away from its net's channel (otar.md 35): it hears no REKEY and no CHANGEOVER there, and until
// 2026-11-28 nothing said so (on the bench one click of the channel knob left a member a channel further in its zone;
// it missed two key changes). True while it is off the channel. Off it for AWAY_SAY_MS the away state advances but
// nothing is shown (the radio hops back on schedule to catch rekeys, so tuning away is routine and the radio is free
// for other uses; the Net screen still says where the net is). Back after AWAY_STALE_MS or more, it asks for the key
// at once, with the wait every HELLO sent by
// itself has (hello_jit): its key may be stale. A HELLO it sends by itself isn't sent from another channel
// (engine_tick): nobody of the net is there to hear it
// As built 2026-11-29 (36): the wait for the net's channel ends after AWAY_HOLD_MS (the stored net channel may be the
// wrong one: a radio filled at the desk that missed the NETCHAN waited for ever, and the HELLO whose answer carries
// the right channel never went); the HELLO at a return is one of the HELLOs a member sends by itself, at most one per
// AUTO_REQ_GAP_MS (a user working two channels sent one at every return); and while a scan or dual watch runs, or the
// zone roams, the radio isn't "away" at all: the channel on view moves by itself there, nothing is said and nothing
// is held
static __attribute__((noinline)) bool away_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	if (eng.hop.st != HOP_NONE)
		return false;	// a key check-in (44): the way back restores what was here
	bool moving = v->scan != 0;
#if CONFIG_DMR_ROAMING
	moving = moving || v->roam.zone_on;
#endif
	if (moving) {
		eng.away = 0;
		return false;
	}
	if (n->rank != 0 || (n->flags & OTAR_NET_REMOVED) || ui_svc_net_on_chan(v)) {
		// Back. Not over the user's own Ask for the key, which goes as it is
		if (eng.away == 2 && n->rank == 0 && !(n->flags & OTAR_NET_REMOVED) && !eng.hello.asked &&
		    (uint32_t)(now - eng.away_at) >= AWAY_STALE_MS) {
			if (!(eng.auto_asked && (uint32_t)(now - eng.auto_at) < AUTO_REQ_GAP_MS)) {
				eng.auto_asked = true;
				eng.auto_at = now;
				eng.hello.on = true;
				eng.hello.n = 0;
				eng.hello.due = now + hello_jit(v->dmr.own_id);
			} else if (eng.hello.on && (int32_t)(now - eng.hello.due) >= 0) {
				eng.hello.due = now + hello_jit(v->dmr.own_id);	// one held while away: with its wait, not at once
			}
		}
		eng.away = 0;
		return false;
	}
	if (eng.away == 0) {
		eng.away = 1;
		eng.away_at = now;
	} else if (eng.away == 1 && (uint32_t)(now - eng.away_at) >= AWAY_SAY_MS) {
		// Nothing is shown for being off the net's channel: the radio hops back on schedule to catch rekeys and
		// CHANGEOVERs (otar.md 44), so tuning away is routine and the radio is free for other uses. The away
		// state is still tracked so a long time away makes the radio ask for the key on return (above)
		eng.away = 2;
	}
	return (uint32_t)(now - eng.away_at) < AWAY_HOLD_MS;
}

// The rekey schedule (settings_t.otar_sched, otar_sched_at): every this many days (OTAR_SCHED_HOURS set: hours), and
// when the next is due
static uint32_t sched_minutes(uint8_t s)
{
	return (s & OTAR_SCHED_HOURS) ? (uint32_t)(s & ~OTAR_SCHED_HOURS) * 60u : (uint32_t)s * 1440u;
}

static uint8_t sched_get(uint32_t *at)
{
	settings_t *st = settings_begin();
	uint8_t days = st->otar_sched;
	*at = ((uint32_t)st->otar_sched_at[0] << 16) | ((uint32_t)st->otar_sched_at[1] << 8) | st->otar_sched_at[2];
	settings_end(0);
	return days;
}

static void sched_put(uint8_t days, uint32_t at, uint32_t now)
{
	settings_t *st = settings_begin();
	st->otar_sched = days;
	st->otar_sched_at[0] = (uint8_t)(at >> 16);
	st->otar_sched_at[1] = (uint8_t)(at >> 8);
	st->otar_sched_at[2] = (uint8_t)at;
	settings_end(now);
}

// A net control's scheduled rekey (otar.md 9): when it is due by the clock and nothing else runs, a rekey whose
// changeover is SCHED_CO_MIN later by the clocks. Its key waits for the pool like Rekey now's: the radio's key presses
// fill it. A next key already waiting (a rekey not changed over yet) holds it back
static __attribute__((noinline)) bool sched_tick(const radio_view_t *v, uint32_t now)
{
	uint32_t at;
	uint8_t days = sched_get(&at);
	eng.sched_held = false;
	if (days == 0 || !v->otar.on || !v->otar.clock_ok || v->otar.now_min == 0)
		return false;
	uint32_t every = sched_minutes(days);
	uint32_t next = v->otar.now_min + every;
	// Never further away than one interval: a clock that was ahead when the schedule was set, and was set right since,
	// left the next rekey that much later, by the size of the error (a clock a year ahead: no rekey for a year)
	if (at == 0 || at > next) {
		sched_put(days, next, now);
		return true;
	}
	if (v->otar.now_min < at)
		return false;
	// Due, and held back by a next keyset not changed over yet (a rekey by hand nobody changed over, another net
	// control's, one whose changeover is far away) or by a run: shown on the Net screen (ui_net_view_t.sched_held),
	// where until 2026-11-28 the schedule stood still with nothing said
	if (v->otar.has_next || eng.rk != NULL) {
		eng.sched_held = true;
		return false;	// (under radio silence too: the schedule is the user's own, radio-silence.md 3; never over a
				// cancel run: it waits until that ends)
	}
	// The changeover SCHED_CO_MIN later, or a quarter of the way to the next one on a schedule in hours
	uint16_t co = every / 4u < SCHED_CO_MIN ? (uint16_t)(every / 4u) : (uint16_t)SCHED_CO_MIN;
	if (ui_svc_net_rekey(v, co) != UI_NET_OK)
		return false;
	eng.rk->sched = true;	// the next one is set once this one is armed (rk_step): a run that never starts isn't counted
	return true;
}

// The schedule's next rekey, an interval from now: a scheduled run took its key
static void sched_next(const radio_view_t *v, uint32_t now)
{
	uint32_t at;
	uint8_t days = sched_get(&at);
	if (days != 0 && v->otar.clock_ok && v->otar.now_min != 0)
		sched_put(days, v->otar.now_min + sched_minutes(days), now);
}

// A member's copy of its net's rekey schedule (settings_t.otar_msched, otar.md 44), from the authority's NETCHAN
static uint8_t msched_get(uint32_t *at)
{
	settings_t *st = settings_begin();
	uint8_t s = st->otar_msched;
	*at = ((uint32_t)st->otar_msched_at[0] << 16) | ((uint32_t)st->otar_msched_at[1] << 8) | st->otar_msched_at[2];
	settings_end(0);
	return s;
}

static void msched_put(uint8_t s, uint32_t at, uint32_t now)
{
	settings_t *st = settings_begin();
	st->otar_msched = s;
	st->otar_msched_at[0] = (uint8_t)(at >> 16);
	st->otar_msched_at[1] = (uint8_t)(at >> 8);
	st->otar_msched_at[2] = (uint8_t)at;
	settings_end(now);	// saved only when it changed: a NETCHAN after every HELLO's answer costs no flash
}

// The changeover of a scheduled rekey, in minutes after it starts (sched_tick)
static uint32_t sched_co(uint32_t every)
{
	return every / 4u < SCHED_CO_MIN ? every / 4u : SCHED_CO_MIN;
}

// Key check-in (otar.md 44). A member knows its net's rekey schedule (the authority's NETCHAN carries it, at the join
// and after every HELLO's answer). Off the net's channel, HOP_AFTER_MIN after each scheduled rekey starts (and a
// spread by its DMR ID, so a crowd doesn't go at once), it goes to the net's channel by itself, asks for the key
// (HELLO), takes the answer and what follows it (the time, the net's channel) and comes back to where it was: the same
// channel or VFO, and the scan it was running. Only while nothing is heard or sent on its own channel, from Home with
// no key pressed for HOP_QUIET_MS (the UI's part: ui_svc_net_hop_went); never under radio silence (it sends) or in
// dual watch. Not answered: again a minute later until the changeover, then every HOP_LATE_MS until the next rekey; at
// the changeover without the key the user is told once (UI_EV_NET_HOP_FAIL). Told "up to date" before the changeover
// without a next key (the net control's run is late): once more HOP_EARLY_MS later
#define HOP_AFTER_MIN	2u
#define HOP_SPREAD_MS	90000u
#define HOP_QUIET_MS	5000u
#define HOP_TUNE_MS	5000u	// the net's channel reached within this, else back
#define HOP_MAX_MS	20000u	// at most this long there (a send under way finishes: OTAR_SEND_WAIT_MS)
#define HOP_SETTLE_MS	4000u	// after the answer: the net's channel and the time that follow it
#define HOP_RUN_MS	(ACK_WAIT_MS + 6000u)	// after a catch-up key with a run open: the run's REKEY follows ACK_WAIT_MS later
#define HOP_RETRY_MS	60000u
#define HOP_BACK_TRIES	3u	// the way back asked again, HOP_TUNE_MS apart, while the radio is still on the net's channel
#define HOP_NAMES_MS	60000u	// at most this long there while missed names come in (on_roster)
#define HOP_EARLY_MS	300000u
#define HOP_LATE_MS	300000u

static uint32_t hop_spread(uint32_t own)
{
	return ((own * 2654435761u) >> 8) % HOP_SPREAD_MS;
}

// Quiet enough to leave the user's channel for a few seconds
static bool hop_quiet(const radio_view_t *v, uint32_t now)
{
	if (v->state != RS_IDLE || v->hotspot || v->aprs_tx || radio_silent() || eng.out_len != 0 || eng.sending ||
	    eng.hello.asked)
		return false;
	if (v->scan != SCAN_OFF && !((v->scan == SCAN_ZONE || v->scan == SCAN_VFO) && v->scan_phase == SCAN_PH_LISTEN))
		return false;	// dual watch, or a scan stopped on a signal
	return (v->last_rx_ms == 0 || (uint32_t)(now - v->last_rx_ms) >= HOP_QUIET_MS) &&
	       (v->last_tx_ms == 0 || (uint32_t)(now - v->last_tx_ms) >= HOP_QUIET_MS);
}

static void hop_fail_say(void)
{
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_HOP_FAIL;
	otar_chan_t *c = &eng.ros_m.chan;	// scratch, as away_tick's
	chan_get(c);
	memcpy(ev.name, c->name, OTAR_CHAN_NAME);
	(void)ui_notify(&ev);
	eng.hop.said = true;
}

// Minutes into the cycle being worked on, and whether its changeover has passed
static bool hop_late(const radio_view_t *v)
{
	uint32_t at;
	uint8_t s = msched_get(&at);
	return s != 0 && (uint32_t)(v->otar.now_min - eng.hop.cyc) >= sched_co(sched_minutes(s));
}

static void hop_back_say(void)
{
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_HOP_BACK;
	ev.ok = eng.hop.answered != 0;
	ev.index = eng.hop.pos;
	ev.id = (uint32_t)eng.hop.zone | (eng.hop.vfo ? 0x10000u : 0u) | ((uint32_t)eng.hop.scan << 24);
	(void)ui_notify(&ev);
}

// Back to where the radio was. The HELLO answered (eng.hop.answered): this cycle is done unless "up to date" came
// before the changeover with no next key
static void hop_back(const radio_view_t *v, uint32_t now)
{
	bool ok = eng.hop.answered != 0;
	hop_back_say();
	// Leaving: until the UI has tuned back, away_tick holds off (back on the net's channel it would ask by itself)
	eng.hop.st = HOP_LEAVING;
	eng.hop.t = now;
	eng.hop.backs = 0;
	eng.hop.kept = false;
	eng.hello.on = false;
	bool late = hop_late(v);
	if (!ok)
		eng.hop.try_at = now + (late ? HOP_LATE_MS : HOP_RETRY_MS);
	else if (v->otar.has_next || late || eng.hello.state == UI_HELLO_REJOIN || eng.hello.state == UI_HELLO_HELD)
		eng.hop.done = eng.hop.cyc;	// the key it needed, or the answer that says why not
	else
		eng.hop.try_at = now + HOP_EARLY_MS;	// "up to date", or the catch-up key alone: the run may be late
}

// A check-in under way
static bool hop_step(const radio_view_t *v, uint32_t now)
{
	if (eng.hop.st == HOP_LEAVING) {
		if (ui_svc_net_on_chan(v)) {
			if ((uint32_t)(now - eng.hop.t) < HOP_TUNE_MS)
				return false;
			// Still there: the radio drops a retune while it transmits (radio_sm_request), and a reply of its own
			// can start between the answer and the way back. Asked again, unless the user has taken over (found
			// on air 2026-12-03: a member stayed on the net's channel after a check-in amid the net control's run)
			if (!eng.hop.kept && eng.hop.backs < HOP_BACK_TRIES) {
				if (v->state == RS_TX || eng.sending || eng.out_len != 0)
					return false;	// once it's done
				eng.hop.backs++;
				eng.hop.t = now;
				hop_back_say();
				return true;
			}
			// Kept there (the user's doing, or the way back refused every time): on the net's channel, not away,
			// and the key it just took needs no HELLO of a return
			eng.hop.st = HOP_NONE;
			eng.away = 0;
			eng.hello.on = false;
			return false;
		}
		// Away again, as before, and already said: no "Off the net channel" after every check-in. Its own HELLO
		// isn't left asking from the user's channel (away_tick lets one go from anywhere after AWAY_HOLD_MS): the
		// next go asks
		eng.hop.st = HOP_NONE;
		eng.away = 2;
		eng.away_at = eng.hop.away != 0 ? eng.hop.away_at : now;
		eng.hello.on = false;
		return false;
	}
	if (eng.hop.st == HOP_GOING) {
		if (ui_svc_net_on_chan(v)) {
			eng.hop.st = HOP_THERE;
			eng.hop.t = now;
			eng.hello.on = true;	// asked at once: the spread was the wait
			eng.hello.n = 0;
			eng.hello.due = now;
			return true;
		}
		if ((uint32_t)(now - eng.hop.t) >= HOP_TUNE_MS) {
			hop_back(v, now);
			return true;
		}
		return false;
	}
	if (v->state == RS_TX && !v->tx_auto)
		eng.hop.user = true;	// the user's PTT on the net's channel: back once it ends
	if (eng.hop.answered == 0 && (!eng.hello.on || eng.hello.state == UI_HELLO_HELD))
		eng.hop.answered = now;	// ... "held" too (46): no key will come before it is approved
	// A member a keyset behind, asking during a run, is sent the net's active key first (the catch-up) and the run's
	// key ACK_WAIT_MS after: it waits for that too, or it changes over without it (found in review: it came back
	// after the catch-up and was a keyset behind again at every changeover)
	bool run_key = eng.hop.answered != 0 && eng.hello.state == UI_HELLO_GOT && !v->otar.has_next && !hop_late(v);
	uint32_t settle = run_key ? HOP_RUN_MS : HOP_SETTLE_MS;
	bool idle = eng.out_len == 0 && !eng.sending && v->state != RS_TX;
	// The settle counts from the end of its own sending: each message the net control sends after the answer (the
	// net's channel, the time, the names it missed, otar.md 45) is ACKed, so it stays while they come, never past
	// HOP_NAMES_MS there. Found on air 2026-12-03: counted from the answer alone, it left before the first name came,
	// behind the net's channel and its ACK at 1.7 s on air each
	if (!idle && eng.hop.answered != 0)
		eng.hop.answered = now;
	if (idle && (eng.hop.user || (eng.hop.answered != 0 && (uint32_t)(now - eng.hop.answered) >= settle) ||
		     (eng.hop.answered == 0 && (uint32_t)(now - eng.hop.t) >= HOP_MAX_MS) ||
		     (uint32_t)(now - eng.hop.t) >= HOP_NAMES_MS)) {
		hop_back(v, now);
		return true;
	}
	return false;
}

static __attribute__((noinline)) bool hop_tick(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	// The net control's last answer to a HELLO, wherever it was asked (at the start, by the user, at a return): one
	// after a cycle's changeover means this radio holds that cycle's key (found on air: a member restarted after the
	// changeover said "Key check failed" for a key it had)
	if (!eng.hello.on && (eng.hello.state == UI_HELLO_CURRENT || eng.hello.state == UI_HELLO_GOT) &&
	    eng.hello.num != eng.hop.ans_num && v->otar.clock_ok) {
		eng.hop.ans_num = eng.hello.num;
		eng.hop.heard = v->otar.now_min;
	}
	if (eng.hop.st != HOP_NONE)
		return hop_step(v, now);
	uint32_t at;
	uint8_t s = msched_get(&at);
	if (s == 0 || n->rank != 0 || !(n->flags & OTAR_NET_IN) || (n->flags & OTAR_NET_REMOVED) || !v->otar.on ||
	    !v->otar.clock_ok || v->otar.now_min == 0)
		return false;
	uint32_t every = sched_minutes(s);
	if (every == 0)
		return false;	// (a NETCHAN with a count of 0 is refused: otar_open)
	// The cycle the clock is in: its rekey's minute, at + q * every for the q that puts it at or before now
	int32_t d = (int32_t)(v->otar.now_min - at);
	int32_t q = d >= 0 ? d / (int32_t)every : -(int32_t)(((uint32_t)-d + every - 1u) / every);
	uint32_t c = at + (uint32_t)q * every;
	uint32_t into = v->otar.now_min - c;
	if (into < HOP_AFTER_MIN || eng.hop.done == c)
		return false;
	if (eng.hop.cyc != c) {
		eng.hop.cyc = c;
		eng.hop.try_at = now + hop_spread(v->dmr.own_id);
		eng.hop.tries = 0;
		eng.hop.said = false;
	}
	bool late = into >= sched_co(every);
	bool there = ui_svc_net_on_chan(v);
	if (v->otar.has_next || (late && there) ||
	    (eng.hop.heard != 0 && (uint32_t)(eng.hop.heard - c) < every && eng.hop.heard - c >= sched_co(every))) {
		eng.hop.done = c;	// the run reached it, it was there at the changeover, or answered after it
		return false;
	}
	if (there)
		return false;		// the run reaches it as it does every radio
	// Said only by a clock from GPS or a net control's time: one from the real-time clock or set by hand may be wrong,
	// and a check-in that failed by it isn't one the user can do anything about
	if (late && !eng.hop.said && (v->otar.clock_src == UTC_SRC_GPS || v->otar.clock_src == UTC_SRC_NET)) {
		hop_fail_say();
		return true;
	}
	if ((int32_t)(now - eng.hop.try_at) < 0 || !hop_quiet(v, now))
		return false;
	otar_chan_t *ch = &eng.ros_m.chan;
	chan_get(ch);
	uint16_t num = ch->rx_hz != 0 ? move_find(v, ch) : 0u;
	if (num == 0) {
		eng.hop.try_at = now + HOP_LATE_MS;	// no AES channel here on the net's key: told at the changeover
		return false;
	}
	eng.hop.st = HOP_GOING;
	eng.hop.t = now;
	eng.hop.answered = 0;
	eng.hop.user = false;
	if (eng.hop.tries < 0xFFu)
		eng.hop.tries++;
	eng.hop.vfo = v->vfo;
	eng.hop.zone = v->zone_index;
	eng.hop.pos = v->zone_pos;
	eng.hop.scan = v->scan;
	eng.hop.away = eng.away;
	eng.hop.away_at = eng.away_at;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_HOP;
	ev.index = num;
	memcpy(ev.name, ch->name, OTAR_CHAN_NAME);
	(void)ui_notify(&ev);
	return true;
}

void ui_svc_net_hop_went(bool ok)
{
	if (eng.hop.st != HOP_GOING || ok)
		return;
	eng.hop.st = HOP_NONE;	// the UI couldn't go (not on Home, a key just pressed): again later
	eng.hop.try_at = hal_millis() + HOP_RETRY_MS;
}

void ui_svc_net_hop_user(void)
{
	if (eng.hop.st == HOP_GOING || eng.hop.st == HOP_THERE)
		eng.hop.user = true;
	else if (eng.hop.st == HOP_LEAVING)
		eng.hop.kept = true;
}

bool ui_svc_net_hopping(uint32_t *since)
{
	if (since != NULL)
		*since = eng.hop.t;
	return eng.hop.st != HOP_NONE;
}

// A member: radio silence turned on or off by a net control (7.11), saved as the user's own is (radio-silence.md), and
// marked as the net control's so that only its SILENCE off, never the user's own, is ended by one
static void sil_set(bool on)
{
#if CONFIG_RADIO_SILENCE
	settings_t *st = settings_begin();
	st->otar_sil = on ? (uint8_t)(st->otar_sil | SETTINGS_OSIL_BY_NC) : (uint8_t)(st->otar_sil & ~SETTINGS_OSIL_BY_NC);
	settings_end(hal_millis());
	ui_svc_setting_set(UI_SET_SILENCE, on);
	ui_svc_apply(UI_SET_SILENCE, on);
	radio_silence_set(on);	// at once: the radio task takes the setting at its next turn
#else
	(void)on;
#endif
}

// A member: the wipe a ZEROIZE asked for, its ACK gone first (on_zeroize)
static void zz_wipe_start(void)
{
	eng.zz_wipe = false;
	eng.zz_hold = false;
	crypto_wipe(eng.zz_ack, sizeof eng.zz_ack);
	eng.zz_again = 0;
	crypto_wipe(eng.out, sizeof eng.out);
	eng.out_len = 0;
#if CONFIG_ZEROIZE
	if (eng.zz_whole)
		(void)ui_svc_wipe_all_start();	// WIPE (7.10): keys and codeplug, whatever Wipe what says
	else
		(void)ui_svc_clear_keys_start();
	eng.zz_run = true;	// followed until it is done (zz_follow): the job slot may be taken right now
#endif
	eng.zz_whole = false;
}

#if CONFIG_ZEROIZE
// The wipe a net control asked for, followed until it has run. The wipe is a storage job, and the job slot may hold
// another write at the moment it starts (a channel save, a key being stored): asking for its state posts it once the
// slot is free (ui_svc_zeroize.c), which until 2026-11-28 only the wipe's own screen did, a screen a remote wipe never
// opens. And at the start: a wipe owed from before a power cut (settings otar_wipe_pend)
static __attribute__((noinline)) void zz_follow(void)
{
	if (!eng.zz_boot) {
		eng.zz_boot = true;
		uint8_t owed = SETTINGS_FIELD(otar_wipe_pend);
		if ((owed == 1u || owed == 2u) && !eng.zz_run && !eng.zz_wipe) {
			eng.zz_whole = owed == 2u;
			zz_wipe_start();
		}
	}
	if (eng.zz_run) {
		uint8_t failed;
		if (ui_svc_wipe_state(&failed) != UI_WIPE_RUNNING)
			eng.zz_run = false;	// done (the radio restarts) or failed: the mark stays for the next start
	}
}
#endif

// A member wiping: its ACK waits until the settings hold the wipe's mark (on_zeroize), at most ZZ_SAVE_MS: a radio
// whose settings can't be saved still answers and wipes
static __attribute__((noinline)) bool zz_held(uint32_t now)
{
	settings_stats_t s;
	settings_get_stats(&s);
	if (!s.dirty || (int32_t)(now - eng.zz_hold_by) >= 0)
		eng.zz_hold = false;
	return eng.zz_hold;
}

// Check all members: member mm's INVENTORY answered (eng.inv), against this radio's keysets. OK: its active keyset is
// this radio's, the same key; behind: an older one; else another key (the same number with another key, or ahead).
// A member that manages no keys answers none
static void rc_result(const radio_view_t *v, rc_member_t *mm)
{
	if (eng.inv.n == 0) {
		mm->state = UI_RC_NO_KEYS;
		return;
	}
	// Its active keyset is the older of the two it holds (the next is always above it, 7.1; round the ring, 36)
	unsigned a = eng.inv.n == 2u && otar_ks_newer(eng.inv.keyset[0], eng.inv.keyset[1]) ? 1u : 0u;
	mm->keyset = eng.inv.keyset[a];
	if (v->otar.on && mm->keyset == v->otar.keyset && eng.inv.same[a]) {
		mm->state = UI_RC_OK;
		unsigned b = 1u - a;
		if (eng.inv.n == 2u && eng.inv.same[b] && v->otar.has_next && eng.inv.keyset[b] == v->otar.next_keyset)
			mm->next = eng.inv.keyset[b];
	} else if (v->otar.on && authority() == v->dmr.own_id && mm->keyset != v->otar.next_keyset &&
		   ks_far_ahead((uint16_t)mm->keyset, v->otar.keyset)) {
		mm->state = UI_RC_REJOIN;	// far "ahead" of the authority: 32,767 or more behind (36)
	} else {
		mm->state = v->otar.on && otar_ks_newer(v->otar.keyset, mm->keyset) ? UI_RC_BEHIND : UI_RC_OTHER;
	}
}

// Check all members' step: one INVENTORY in flight (eng.inv, as Ask its keys), each member asked in turn, the one asked
// least first, so every member is asked once before one that didn't answer is asked again. INVENTORY goes during a
// rekey run (engine_tick), whose REKEYs take the transport between: a check waits for each answer, a run doesn't
static __attribute__((noinline)) bool rc_step(const radio_view_t *v, uint32_t now)
{
	rollcall_t *rc = eng.rc;
	if (rc == NULL || !rc->on)
		return false;
	if (rc->cur != 0xFF) {
		rc_member_t *mm = &rc->m[rc->cur];
		if (eng.inv.id != mm->id || eng.inv.state == UI_INV_NO_ANSWER || eng.inv.state == UI_INV_NONE) {
			mm->state = mm->tries < RC_TRIES ? UI_RC_WAIT : UI_RC_NO_ANSWER;	// asked again after the others
			rc->cur = 0xFF;
			return true;
		}
		if (eng.inv.state != UI_INV_GOT)
			return false;
		if (!rc->got) {
			rc->got = true;
			rc->got_at = now;
		}
		// The active keyset's answer: the next keyset's follows it when the member holds one
		if (eng.inv.n == 1u && (uint32_t)(now - rc->got_at) < RC_NEXT_MS)
			return false;
		rc_result(v, mm);
		rc->cur = 0xFF;
		return true;
	}
	if (eng.inv_to != 0 || eng.inv.state == UI_INV_ASKING)
		return false;
	int best = -1;
	for (uint8_t i = 0; i < rc->n; i++)
		if (rc->m[i].state == UI_RC_WAIT && (best < 0 || rc->m[i].tries < rc->m[best].tries))
			best = i;
	if (best < 0) {
		rc->on = false;		// done: each member answered or was asked RC_TRIES times
		return true;
	}
	rc_member_t *mm = &rc->m[best];
	mm->tries++;
	mm->state = UI_RC_ASKING;
	rc->cur = (uint8_t)best;
	rc->got = false;
	inv_ask(mm->id, now);
	return true;
}

static void wn_step(const radio_view_t *v);

// A MOVE taken (7.13): once its ACK has gone (or can't, under radio silence), the UI goes there and says so. A channel
// the move makes (move_make) is written first, by the housekeeping task (move_job): the codeplug's zone and channel
// writes are deeper than the UI task's stack allows
static __attribute__((noinline)) void move_tick(const radio_view_t *v)
{
	if (eng.mv.job == 1u)
		return;		// the channel being made
	if (eng.mv.job == 0u) {
		if (!eng.mv.due || !((eng.out_len == 0 && !eng.sending) || radio_silent()))
			return;
		if (eng.mv.from != 0) {
			eng.mv.vfo = v->vfo;
			eng.mv.zone = v->zone_index;
			eng.mv.job = 1u;
			if (!storage_job_post(move_job, NULL))
				eng.mv.job = 0u;	// another job runs: the next tick tries again
			return;
		}
	}
	eng.mv.job = 0u;
	eng.mv.due = false;
	ui_event_t ev;
	memset(&ev, 0, sizeof ev);
	ev.kind = UI_EV_NET_MOVED;
	ev.ok = eng.mv.num != 0;
	ev.index = eng.mv.num;
	memcpy(ev.name, eng.mv.name, sizeof ev.name);
	(void)ui_notify(&ev);
}

// A message's header for engine_tick's dispatch: its type and net. The whole otar_msg_t otar_peek fills stays in this
// frame, not in engine_tick's, under which every handler runs (the MD-380's and the AT-D578UV III's UI tasks ran over)
typedef struct {
	uint8_t type;
	uint16_t net_id;
} msg_head_t;

static __attribute__((noinline)) bool msg_head(const uint8_t *msg, int len, msg_head_t *h)
{
	otar_msg_t m;
	if (!otar_peek(msg, len, &m))
		return false;
	h->type = m.type;
	h->net_id = m.net_id;
	return true;
}

static bool engine_tick(const radio_view_t *v, uint32_t now)
{
	bool changed = false;
	otar_net_t n;
	gs_track(v, now);
	if (net.start_keygen) {
		// otar.md 6.1: a net control that just started a net makes its first keyset. Get onto an AES channel on the
		// net's key (manage_joined) and, once key updates are on there, generate the first key (rk_after_start ->
		// ui_svc_net_rekey). Without this, Start left the net control on keyset 0 and every member's HELLO got
		// answered "not managed" (6.2), so no net ever carried a key.
		net.start_keygen = false;
		eng.manage_due = true;
		eng.rk_after_start = true;
		eng.rk_after_mins = otar_policy_co_min(pol.p.co);	// the first changeover, as a rekey by hand uses (58.2)
		eng.rk_after_at = now != 0 ? now : 1u;
	}
#if CONFIG_ZEROIZE
	if (!eng.zz_boot || eng.zz_run)
		zz_follow();
#endif
	// The windows after a join (7.12) end once and for all. Left as times alone, each opened again for OTAR_RESET_MS
	// whenever the millisecond clock came round to it, every 49.7 days: a member took a reset again then
	if (eng.joined_at != 0 && (uint32_t)(now - eng.joined_at) >= OTAR_RESET_MS)
		eng.joined_at = 0;
	if (eng.fresh_id != 0 && (uint32_t)(now - eng.fresh_at) >= OTAR_RESET_MS)
		eng.fresh_id = 0;
	net_read(&n);
	bool in = (n.flags & OTAR_NET_IN) != 0 && v->dmr.own_id != 0;
	if (in != eng.open) {
		otar_svc_open(in);
		eng.open = in;
		// In a net the net decides (otar.md 40): a permission turned off under a build before 2026-11-29 is on again
		if (in && !(n.flags & OTAR_NET_REMOVED)) {
			settings_t *st = settings_begin();
			bool off = st->otar_wipe != 1u || st->otar_loc_off != 0u || (st->otar_sil & SETTINGS_OSIL_OFF);
			st->otar_wipe = 1u;
			st->otar_loc_off = 0u;
			st->otar_sil &= (uint8_t)~SETTINGS_OSIL_OFF;
			settings_end(off ? now : 0u);
		}
		if (!in)
			eng.joined_at = 0;	// out of the net: a reset is taken only after the next join (7.12)
		// (a wipe owed, settings otar_wipe_pend, is not looked for again here: the start ran it, zeroize_boot, and a
		// mark its failed run left would otherwise wipe the keys of this join, zeroize.md 4.6)
		eng.sched_ms = now - SCHED_LOOK_MS;	// the schedule looked at now (the look is signed: sched_ms is never far off)
		memset(&eng.hello, 0, sizeof eng.hello);
		eng.hello_differ = false;
		eng.away = 0;
		eng.run_wait = 0;
		eng.resume_at = (uint8_t)((now >> 11) - 1u);	// a run from before the restart looked for at once
		eng.hello.on = true;
		eng.hello.due = now + HELLO_AFTER_MS + (in ? hello_jit(v->dmr.own_id) : 0u);
		memset(eng.hans, 0, sizeof eng.hans);
		eng.oos_mask = 0;
		eng.oos_id = 0;
		eng.pair_ok = false;
		memset(&eng.ros, 0, sizeof eng.ros);
		eng.untold_look = true;	// a revoke not told before the restart is told now
		eng.untold_done = 0;
		eng.ros_due = false;
		eng.pend.on = false;
		memset(&eng.zz, 0, sizeof eng.zz);
		memset(&eng.wn, 0, sizeof eng.wn);
		memset(&eng.loc, 0, sizeof eng.loc);
		memset(eng.lans, 0, sizeof eng.lans);
		gs_reset();
		eng.inv_to = 0;
		eng.cu_to = 0;
		eng.wd_to = 0;
		eng.ch_to = 0;
		eng.inv_next = false;
		eng.tm_left = 0;
		eng.tm_inflight = false;
		eng.tm_show = false;
		eng.time_ask = false;
		memset(eng.gps_ids, 0, sizeof eng.gps_ids);
		memset(&eng.inv, 0, sizeof eng.inv);
		memset(&eng.wda, 0, sizeof eng.wda);
		eng.cut_resume = in;	// a cancel run pending from before a restart (cut_resume)
		if (!in) {
			// Out of the net (Leave, a wipe): its keys leave this file's RAM, and a message built for it is never
			// sent (a wipe's own ACK is in the transport's hands by now, or goes with zz_wipe below)
			eng_scrub();
			if (!eng.zz_wipe && !eng.left_keep) {
				crypto_wipe(eng.out, sizeof eng.out);
				eng.out_len = 0;
			}
			join_state_reset();
			rk_free();
#if CONFIG_ZONE_SHARE
			nz_left();
#endif
			if (eng.rc != NULL)
				vPortFree(eng.rc);	// Check all members' answers go with the net
			eng.rc = NULL;
			fl_free();		// ... and Fleet status's
		}
	}
	if (!in) {
		// The LEFT this radio sealed as it left (left_notice): handed to the transport once, whatever comes of it
		if (eng.left_keep && eng.out_len != 0 && (!eng.sending || otar_send_state() != OTAR_SEND_SENDING)) {
			eng.sending = false;
			(void)otar_send(eng.out_dst, eng.out_group, eng.out, eng.out_len);
			crypto_wipe(eng.out, sizeof eng.out);
			eng.out_len = 0;
			eng.left_keep = false;
		}
		eng.miss_seen = v->dmr.key_missed;	// calls heard out of a net don't ask for keys once in one
		eng.next_seen = v->otar.next_heard;
		crypto_wipe(&n, sizeof n);
		if (eng.zz_wipe)
			zz_wipe_start();	// out of the net meanwhile: the wipe all the same
#if CONFIG_ZONE_SHARE
		nz_reap();
#endif
		return false;
	}
	msgnum_tick(now);
	bool mn_ok = msgnum_ready();
	// The transport
	if (eng.sending) {
		otar_send_state_t st = otar_send_state();
		if (st != OTAR_SEND_SENDING) {
			eng.sending = false;
			uint8_t ty = eng.sent_type;
			bool rk_msg = ty == OTAR_REKEY || ty == OTAR_WITHDRAW;
			if (st == OTAR_SEND_FAILED && rk_msg && eng.rk != NULL && eng.rk->cur != 0xFF &&
			    eng.rk->m[eng.rk->cur].id == eng.sent_dst) {
				eng.rk->m[eng.rk->cur].state = UI_RK_FAIL;	// not delivered: tried again later
				eng.rk->m[eng.rk->cur].due = now + rk_retry(eng.rk, &eng.rk->m[eng.rk->cur]);
				eng.rk->cur = 0xFF;
				changed = true;
			}
			if (st == OTAR_SEND_FAILED && (ty == OTAR_ROSTER || ty == OTAR_NETCHAN || ty == OTAR_MOVE || ty == OTAR_POLICY) &&
			    eng.ros.waiting)
				eng.ros.ack_by = now;	// not delivered: a try gone
			if (st == OTAR_SEND_FAILED && ty == OTAR_ZEROIZE && eng.zz.waiting)
				eng.zz.ack_by = now;
			if (st == OTAR_SEND_FAILED && ty == OTAR_LOCATE && eng.loc.waiting)
				eng.loc.ans_by = now;
			if (st == OTAR_SEND_FAILED && ty == OTAR_STATUS_Q)
				gs_send_failed(now);
			if (ty == OTAR_TIME && eng.tm_inflight) {	// a TIME isn't answered: delivered is its link ACK
				eng.tm_inflight = false;
				if (st == OTAR_SEND_FAILED)
					eng.tm_failed++;
				else
					eng.tm_sent++;
				changed = true;
			}

		}
	}
	if (eng.out_len != 0 && !eng.sending && !(eng.zz_hold && zz_held(now))) {
		if (silenced(&n))
			eng.silence_dropped++;
		else if (otar_send(eng.out_dst, eng.out_group, eng.out, eng.out_len)) {
			eng.sending = true;
			eng.sent_type = eng.out[2];
			eng.sent_dst = eng.out_dst;
		}
		eng.left_keep = false;
		crypto_wipe(eng.out, sizeof eng.out);
		eng.out_len = 0;
	}
	// A member wiping (on_zeroize): its ACK handed to the transport and gone (sent or failed), or out of time. Nothing
	// else runs meanwhile
	if (eng.zz_wipe) {
		bool gone = eng.out_len == 0 && !eng.sending;
		if (gone && eng.zz_again == 1) {
			eng.zz_again = radio_silent() ? 0u : 2u;	// under radio silence nothing goes: no second copy to wait for
			eng.zz_again_at = now + ZZ_AGAIN_MS;
		} else if (gone && eng.zz_again == 2 && (int32_t)(now - eng.zz_again_at) >= 0 &&
			   (int32_t)(now - eng.zz_wipe_by) < 0) {
			memcpy(eng.out, eng.zz_ack, OTAR_ACK_LEN);
			eng.out_len = OTAR_ACK_LEN;
			eng.out_dst = eng.zz_ack_to;
			eng.out_group = false;
			eng.zz_again = 0;
		} else if ((gone && eng.zz_again == 0) || (int32_t)(now - eng.zz_wipe_by) >= 0) {
			zz_wipe_start();
		}
		crypto_wipe(&n, sizeof n);
		return true;
	}
	// A member's stored TEK: the next keyset, then the ACK
	if (eng.tek_due && !eng.tek_job && eng.rk == NULL) {
		if (!eng.tek_done) {
			eng.tek_job = true;
			if (!storage_job_post(tek_job, NULL))
				eng.tek_job = false;
		} else {
			tek_stored(v, now);
			changed = true;
		}
	}
	// A member's stored ROSTER entry: the ACK
	if (eng.ros_due && !net.want_put && !net.job_running && net.put_done) {
		ros_stored(v, now);
		changed = true;
	}
	// Messages in
	uint8_t *msg = eng.in;
	uint32_t src, dst;
	bool group;
	int len = otar_take(msg, &src, &dst, &group);
	if (len > 0) {
		msg_head_t h;
		if (msg_head(msg, len, &h) && h.net_id == n.net_id) {
			// A net control of another rank rekeys a backup net control as any member (otar.md 10); one with a run of
			// its own takes the authority's only (on_rekey)
			if (h.type == OTAR_REKEY && !group && src != v->dmr.own_id)
				on_rekey(v, msg, len, src, &n, now);
			else if (h.type == OTAR_CHANGEOVER && group && src != v->dmr.own_id)
				on_changeover(v, msg, len, src, dst, &n, now);
			else if ((h.type == OTAR_ZEROIZE || h.type == OTAR_WIPE || h.type == OTAR_KILL) && !group)
				on_zeroize(v, msg, len, src, &n, now, h.type);
			else if (h.type == OTAR_SILENCE && !group && src != v->dmr.own_id)
				on_silence(v, msg, len, src, &n, now);
			else if (h.type == OTAR_CONSENT && !group && src != v->dmr.own_id && n.rank != 0)
				tp_on_consent(v, msg, len, src, &n, now);
			else if (h.type == OTAR_TRACK && !group && src != v->dmr.own_id && n.rank == 0)
				on_track(v, msg, len, src, &n, now);
			else if (h.type == OTAR_FENCE && !group && src != v->dmr.own_id && n.rank == 0)
				on_fence(v, msg, len, src, &n, now);
			else if (h.type == OTAR_EMERGENCY && !group && src != v->dmr.own_id && n.rank != 0)
				on_emergency(v, msg, len, src, &n, now);
			else if (h.type == OTAR_LISTEN && !group && src != v->dmr.own_id)
				on_listen(v, msg, len, src, &n, now);
			else if (h.type == OTAR_KEYPAIR && !group && src != v->dmr.own_id && n.rank != 0)
				on_keypair(v, msg, len, src, &n, now);
			else if (h.type == OTAR_ROSTER && !group)
				on_roster(v, msg, len, src, &n, now);
			else if (h.type == OTAR_INVENTORY && !group && src != v->dmr.own_id)
				on_inventory(v, msg, len, src, &n, now);
			else if (h.type == OTAR_TIME && !group && src != v->dmr.own_id)
				on_time(v, msg, len, src, &n, now);
			else if (h.type == OTAR_LOCATE && !group && src != v->dmr.own_id)
				on_locate(v, msg, len, src, &n, now);
			else if (h.type == OTAR_LEFT && !group && src != v->dmr.own_id && n.rank != 0)
				on_left(v, msg, len, src, &n, now);
			else if (h.type == OTAR_SAYHELLO && !group && src != v->dmr.own_id && authority() != v->dmr.own_id)
				on_sayhello(v, msg, len, src, &n, now);
			else if (h.type == OTAR_POSITION && !group && n.rank != 0 && eng.loc.waiting && src == eng.loc.id)
				on_position(v, msg, len, src, &n, now);
			else if (h.type == OTAR_POSITION && !group && n.rank != 0)
				trk_position(v, msg, len, src, &n, now);	// tracking's (53): from here, not on_position's frame
			else if (h.type == OTAR_STATUS_Q && !group && src != v->dmr.own_id)
				gs_on_query(v, msg, len, src, &n, now);
			else if (h.type == OTAR_STATUS && !group && n.rank != 0)
				gs_on_status(v, msg, len, src, &n, now);
			else if ((h.type == OTAR_NETCHAN || h.type == OTAR_MOVE) && !group && src != v->dmr.own_id)
				on_netchan(v, msg, len, src, &n, now);
			else if (h.type == OTAR_POLICY && !group && src != v->dmr.own_id)
				on_policy(v, msg, len, src, &n, now);
			else if (h.type == OTAR_WITHDRAW && !group && src != v->dmr.own_id && eng.rk == NULL)
				on_withdraw(v, msg, len, src, &n, now);
			else if ((h.type == OTAR_ACK || h.type == OTAR_HELLO) && !group && n.rank != 0) {
				// A backup net control's own HELLO (to the authority) is answered as a member's is
				if (!(h.type == OTAR_ACK && eng.hello.on && src == eng.hello.to && eng.hello.num != 0 &&
				      on_hello_ack(v, msg, len, src, &n, now))
#if CONFIG_ZONE_SHARE
				    && !(h.type == OTAR_ACK && nz_ack(v, msg, len, src, &n, now))	// a ZONE's (47.2)
#endif
				    && !(h.type == OTAR_ACK && tp_ack(v, msg, len, src, &n, now))	// a CONSENT's (51)
				    && !(h.type == OTAR_ACK && em_ack(v, msg, len, src, &n, now))	// its EMERGENCY's (54)
				    && !(h.type == OTAR_ACK && ls_ack(v, msg, len, src, &n, now))	// a LISTEN's (55)
				   )
					on_member(v, msg, len, src, &n, now);
			} else if (h.type == OTAR_ACK && !group && n.rank == 0 && !em_ack(v, msg, len, src, &n, now) &&
				   !kp_ack(v, msg, len, src, &n, now))
				(void)on_hello_ack(v, msg, len, src, &n, now);
			changed = true;
		}
		crypto_wipe(msg, OTAR_MSG_MAX);
		mn_ok = msgnum_ready();		// a member's "old message number" may have skipped them past the reservation
	}
	// A member: the next keyset's ACK of an INVENTORY
	if (eng.inv_next && eng.out_len == 0 && !eng.sending) {
		eng.inv_next = false;
		if (eng.pair_ok && eng.pair_id == eng.inv_ack_to)
			inv_ack(v, true, now);
	}
	// A member: the WITHDRAW's answer once its keyset is seen gone (wd_answer)
	if (eng.wda.on && eng.out_len == 0 && !eng.sending)
		wd_answer(v, &n, now);
	// A net control after a restart: a cancel run whose withdrawn keyset is still above the active one is taken up
	// again (its run was in RAM), so a member still holding it is told before it could change over to it
	// ... and first a rekey run whose key this radio made and still holds as its next keyset (rk_resume): the members
	// it hadn't reached get the key, and the CHANGEOVER goes at the changeover
	// (once this radio's message numbers are ready: the CHANGEOVER takes one; and, with a next keyset that changes
	// over by the clock, once this radio has a clock: until then it can't tell whether that time has passed, and
	// members that changed over meanwhile would answer every REKEY of the run "old", minute after minute)
	// The wait for a clock is the rekey run's alone: a cancel run (no mark: Cancel new key cleared it) is taken up at
	// once, clock or not. Until 2026-11-29 it waited too, and members with a clock changed over to the withdrawn key
	if (eng.cut_resume && n.rank != 0 && v->otar.on && eng.rk == NULL && mn_ok &&
	    (uint8_t)(now >> 11) != eng.resume_at) {
		eng.resume_at = (uint8_t)(now >> 11);	// a try every 2 s while it can't be done yet
		settings_t *st = settings_begin();
		bool marked = st->otar_run[0] != 0;
		settings_end(0);
		if (!marked) {
			eng.cut_resume = false;
			cut_resume(v, now);
		} else if ((v->otar.clock_ok || !v->otar.has_next || v->otar.changeover == 0) && rk_resume(v, &n, now)) {
			eng.cut_resume = false;
			if (eng.rk == NULL)
				cut_resume(v, now);
		} else if (!v->otar.clock_ok && v->otar.has_next && v->otar.changeover != 0) {
			changed = sh_step(v, &n, now) || changed;	// no clock: ask a member for the HELLO that proves it (38)
		}
	}
	if (eng.manage_due && (n.rank == 0 || n.rank == 1))
		manage_joined(v);	// rank 1 too: the net control's own first-key start (otar.md 6.1, armed in start_now)
	// A member without key updates on the net's channel, an AES channel on the net's key: they start there, as at a join.
	// The net channel saved at a join may be reached only later (in no zone then, or the radio in a menu), and until
	// 2026-11-29 key updates then never started (the review's 5). At most every 10 s: the radio takes the request at
	// its next turn
	else if (n.rank == 0 && !(n.flags & OTAR_NET_REMOVED) && !v->otar.on && v->ch.mode == RADIO_MODE_DMR &&
		 v->ch.kind == CODEPLUG_KIND_DMR_AES && v->ch.aes_ref != 0 && otar_ckr(v->ch.aes_ref) == 1u &&
		 ui_svc_net_on_chan(v) && (eng.start_at == 0 || (uint32_t)(now - eng.start_at) >= 10000u)) {
		radio_req_otar(RADIO_OTAR_START, (uint8_t)(v->ch.aes_ref - 1u));
		eng.start_at = now != 0 ? now : 1u;
	}
	if (eng.rk_after_start && n.rank != 0) {
		if (v->otar.on) {
			eng.rk_after_start = false;
			(void)ui_svc_net_rekey(v, eng.rk_after_mins);
			changed = true;
		} else if (eng.jc.state == JC_NONE && !eng.manage_due && (uint32_t)(now - eng.rk_after_at) >= 10000u) {
			eng.rk_after_start = false;	// the radio didn't start them (another channel meanwhile): not asked again.
							// Held off while the net's AES channel is still being made (eng.jc / manage_due)
		}
	}
	// A member back on asks its net control for keys with HELLO (9), again until it is answered; not once it is
	// removed from the net
	// Radio silence (radio-silence.md 3): the automatic HELLO waits until it ends; the user's Request keys goes. Voice
	// of the net it can't decrypt makes it ask too (otar.md 30)
	// Off the net's channel (away_tick): the HELLO it sends by itself waits until it is back, where its net control
	// can hear it; the user's Ask for the key goes from where the radio is (its screen says where the net is)
	changed = hop_tick(v, &n, now) || changed;
	changed = xp_tick(v, &n, now) || changed;	// key expiry (46)
	bool off_chan = away_tick(v, &n, now);
	iw_tick(v, &n, now);	// a net control told of a stranger, a revoked radio or a clear call on the net (49)
	changed = auto_req(v, &n, now) || changed;
	// A backup net control asks the authority as a member does: until 2026-11-29 no net control said HELLO, and a
	// backup that missed a key switch, was off through one, or took another backup's key stayed where it was with
	// nothing shown. The authority has nobody to ask (its HELLO stays unsaid), nor has a net control with a run open
	if (eng.hello.on && v->otar.on && !(n.flags & OTAR_NET_REMOVED) && mn_ok &&
	    (int32_t)(now - eng.hello.due) >= 0 && eng.out_len == 0 && !eng.sending && (eng.hello.asked || !off_chan) &&
	    ((eng.hello.asked && eng.hello.n < HELLO_ASKED_MAX) || !radio_silent()) &&
	    (n.rank == 0 || (eng.rk == NULL && authority() != v->dmr.own_id))) {
		say_hello(v, &n, now);
		changed = true;
	}
	// A net control: TIME copies, an INVENTORY and its answer's wait, the rekey schedule
	// One transmission and one awaited answer at a time (quiet): also for these
	bool air = quiet();
	if (eng.tm_left > 0 && mn_ok && eng.out_len == 0 && !eng.sending && air && (int32_t)(now - eng.tm_next) >= 0) {
		tm_send(v, &n, now);
		changed = true;
	}
	// What the answers to HELLOs still owe: the WITHDRAW or the catch-up REKEY, the time, the net's channel
	if (n.rank != 0 && mn_ok)
		changed = ans_step(v, &n, now) || changed;
	// INVENTORY and LOCATE go during a rekey run too: a run by the clocks stays open until its changeover, up to a day,
	// and both were held back all that time (found on the bench, 2026-11-27: Get location stuck on "asking")
	if (eng.inv_to != 0 && n.rank != 0 && mn_ok && eng.out_len == 0 && !eng.sending && air) {
		inv_send(v, &n, now);
		changed = true;
	}
	if (eng.inv.state == UI_INV_ASKING && eng.inv_to == 0 && (int32_t)(now - eng.inv.by) >= 0) {
		eng.inv.state = UI_INV_NO_ANSWER;
		changed = true;
	}
	// (signed: a scheduled rekey that didn't start sets the next look SCHED_AGAIN_MS ahead)
	if ((int32_t)(now - eng.sched_ms) >= (int32_t)SCHED_LOOK_MS) {
		eng.sched_ms = now;
		if (n.rank != 0)
			changed = sched_tick(v, now) || changed;
		else
			eng.sched_held = false;
	}
	// A member: radio silence a net control turned on, once its ACK has gone (on_silence). A silence the net control
	// turned on that the user ended meanwhile isn't the net control's any more
	bool sil_gone = eng.out_len == 0 && !eng.sending;
	if (eng.sil_due && sil_gone && eng.sil_again == 1 && (int32_t)(now - eng.sil_by) < 0) {
		eng.sil_again = 2;
		eng.sil_again_at = now + ZZ_AGAIN_MS;
	} else if (eng.sil_due && sil_gone && eng.sil_again == 2 && (int32_t)(now - eng.sil_again_at) >= 0 &&
		   (int32_t)(now - eng.sil_by) < 0) {
		memcpy(eng.out, eng.sil_ack, OTAR_ACK_LEN);
		eng.out_len = OTAR_ACK_LEN;
		eng.out_dst = eng.sil_ack_to;
		eng.out_group = false;
		eng.sil_again = 0;
	} else if (eng.sil_due && ((sil_gone && eng.sil_again == 0) || (int32_t)(now - eng.sil_by) >= 0)) {
		eng.sil_due = false;
		eng.sil_again = 0;
		crypto_wipe(eng.sil_ack, sizeof eng.sil_ack);
		if (stn.due)
			stun_set(true);	// otar.md 52: dark and dumb, but not silent, so it can still be found (65.4)
		else
			sil_set(true);
		stn.due = false;
		changed = true;
	} else if (!eng.sil_due && !radio_silent() && (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_BY_NC) != 0u) {
		settings_t *st = settings_begin();
		st->otar_sil &= (uint8_t)~SETTINGS_OSIL_BY_NC;
		settings_end(now);
	}
	// A SILENCE asked for: a try, its ACK's wait, the next try
	if (eng.sil.waiting && (int32_t)(now - eng.sil.ack_by) >= 0) {
		eng.sil.waiting = false;
		if (eng.sil.tries < SIL_TRIES)
			eng.sil.send = true;
		else
			eng.sil.state = UI_SIL_NO_ANSWER;
		changed = true;
	}
	// During a rekey run too (32): a run by the clocks stays open until its changeover, up to a day, and a lost radio
	// isn't silenced or wiped a day late. Between the run's sends, one message at a time, as LOCATE and INVENTORY
	if (eng.sil.send && n.rank != 0 && mn_ok && eng.out_len == 0 && !eng.sending && air) {
		sil_send(v, &n, now);
		changed = true;
	}
	// A silent revoke asked for: the same, then the revoke (also after no answer: the radio may be lost)
	if (eng.sr.waiting && (int32_t)(now - eng.sr.ack_by) >= 0) {
		eng.sr.waiting = false;
		if (eng.sr.tries < SR_TRIES)
			eng.sr.send = true;
		else
			sr_end(UI_SR_NO_ANSWER);
		changed = true;
	}
	// During a rekey run too (the member is out of the run already, ui_svc_net_silent_revoke), between its REKEYs
	if (eng.sr.send && n.rank != 0 && mn_ok && eng.out_len == 0 && !eng.sending && air) {
		sr_send(v, &n, now);
		changed = true;
	}
	if (eng.sr.revoke_due && n.rank != 0) {
		sr_revoke();
		changed = true;
	}
	// Approve keys (46): the active key to the member approved, between a run's REKEYs too
	if (n.rank != 0)
		changed = xp_apv_step(v, &n, now, mn_ok && eng.out_len == 0 && !eng.sending && air) || changed;
	// Wipe the net: the next member, once the last one's wipe is over (otar.md 40)
	if (n.rank != 0)
		wn_step(v);
	// A ZEROIZE asked for: a try, its ACK's wait, the next try
	if (eng.zz.waiting && (int32_t)(now - eng.zz.ack_by) >= 0) {
		eng.zz.waiting = false;
		if (eng.zz.tries < ZZ_TRIES)
			eng.zz.send = true;
		else
			eng.zz.state = UI_ZZ_NO_ANSWER;
		changed = true;
	}
	if (eng.zz.send && n.rank != 0 && mn_ok && eng.out_len == 0 && !eng.sending && air) {
		zz_send(v, &n, now);
		changed = true;
	}
	// A LOCATE asked for: the same
	if (eng.loc.waiting && (int32_t)(now - eng.loc.ans_by) >= 0) {
		eng.loc.waiting = false;
		if (eng.loc.tries < LOC_TRIES) {
			eng.loc.send = true;
		} else {
			eng.loc.state = UI_LOC_NO_ANSWER;
			eng.loc.got_at = now;
		}
		changed = true;
	}
	if (eng.loc.send && n.rank != 0 && mn_ok && eng.out_len == 0 && !eng.sending && air) {
		loc_send(v, &n, now);
		changed = true;
	}
	changed = gs_step(v, &n, now, mn_ok && eng.out_len == 0 && !eng.sending && air) || changed;	// Get status (57)
	if (n.rank != 0)
		changed = fl_step(v, now) || changed;	// Fleet status (59): through Get status's question
	// CHANGEOVER copies, then this radio
	if (eng.co_left > 0 && eng.out_len == 0 && !eng.sending && (int32_t)(now - eng.co_next) >= 0) {
		queue_out(eng.co_tg, true, eng.co_msg, eng.co_len);
		eng.co_left--;
		eng.co_next = now + CO_GAP_MS;
		if (eng.co_left == 0 && eng.co_then_local) {
			radio_req_otar(RADIO_OTAR_NOW, 0);
			crypto_wipe(eng.co_msg, sizeof eng.co_msg);
		}
		changed = true;
	}
#if CONFIG_ZONE_SHARE
	// Zones over the air (47): a ZONE received; the net control's run
	changed = nz_rx(v, &n, now) || changed;
	if (n.rank != 0 && mn_ok)
		changed = nz_step(v, &n, now, air) || changed;
	else if (n.rank == 0)
		nz_stop();	// demoted mid-run: the run ends
#endif
	if (n.rank != 0 && mn_ok)
		changed = tp_step(v, &n, now, air) || changed;	// two-person rule (51): the question to the other net control
	if (mn_ok)
		changed = trk_step(v, &n, now, air) || changed;	// position tracking (53)
	if (mn_ok)
		changed = em_step(v, &n, now) || changed;	// a secure emergency (54)
	changed = ls_step(v, &n, now, air) || changed;	// remote listen (55)
	if (mn_ok)
		changed = kp_step(v, &n, now, air) || changed;	// key pair rotation (56)
	if (n.rank != 0 && mn_ok) {
		changed = rk_step(v, &n, now) || changed;
		changed = untold_step() || changed;
		changed = owed_step() || changed;
		changed = pol_step() || changed;
		changed = ros_step(v, &n, now) || changed;
		changed = rc_step(v, now) || changed;
	}
	crypto_wipe(&n, sizeof n);
	return changed;
}

// Every member a run sends to: the roster but this radio and the revoked
// Each due from now: the clock wraps, and a due of 0 reads as far in the future once the radio has been on 24.8 days
// From one walk of the roster: until 2026-12-05 a walk per two members, 32 on a full roster at each rekey
typedef struct {
	rekey_t *rk;
	uint32_t own, now;
} rk_fill_t;

static bool rk_fill_one(const otar_member_t *m, void *ctx)
{
	rk_fill_t *f = ctx;
	if (m->id != f->own && !(m->flags & OTAR_M_REVOKED))
		f->rk->m[f->rk->n++] = (rk_member_t){ .id = m->id, .state = UI_RK_WAIT, .due = f->now };
	return f->rk->n < OTAR_ROSTER_MAX - 1u;
}

static void rk_fill(rekey_t *rk, uint32_t own, uint32_t now)
{
	if (rk->n >= OTAR_ROSTER_MAX - 1u)
		return;
	rk_fill_t f = { rk, own, now };
	(void)otar_roster_each(rk_fill_one, &f);
}

// A net control after a restart (otar.md 7.9): the cancel run of its withdrawn keyset (otar_cut) taken up again while
// that keyset is above the active one, net control 1 only. Its changeover isn't known any more: open CANCEL_RESUME_MS
// (past the longest Key change), backing off; members that dropped it answer at once and are done
static void cut_resume(const radio_view_t *v, uint32_t now)
{
	uint8_t kid;
	uint32_t cut = cut_live(v, &kid, now);
	if (cut == 0 || authority() != v->dmr.own_id)	// cut_live: none unless above the active keyset
		return;
	rekey_t *rk = pvPortMalloc(sizeof *rk);
	if (rk == NULL)
		return;
	memset(rk, 0, sizeof *rk);
	rk->keyed = true;
	rk->armed = true;
	rk->cancel = true;
	rk->kid = kid;
	rk->keyset = cut;
	rk->system = v->otar.system;
	rk->cur = 0xFF;
	rk->cancel_by = now + CANCEL_RESUME_MS;
	rk->drop_at = now - 2000u;	// this radio's own copy dropped too, if it still holds it
	rk_fill(rk, v->dmr.own_id, now);
	eng.rk = rk;
}

// A net control after a restart (otar.md 9): the rekey run it had open (settings otar_run: the next keyset is one
// this radio made) taken up again. The run was in RAM, so who had the key already isn't known: every member on the
// roster, not revoked, is sent the REKEY again, one at a time as in any run; one that holds the keyset answers HELD at
// once and counts. The key is the stored one, its number and changeover the radio task's (settings_t.otar). When the
// changeover came while this radio was off (its clock changed it over at the start), only the CHANGEOVER is left to
// send, as at a run's end: the members without a clock wait for it, and one never reached asks with HELLO
// True: done with the mark (the run is rebuilt, the CHANGEOVER is going, or there is nothing left to take up); false:
// not yet, asked again a little later with the mark kept (no memory for the run right now; the CHANGEOVER can't be
// sent from the channel on view, which has no talkgroup). Until 2026-11-29 the mark was cleared either way, and the
// members without a clock were never told (eng.run_wait says so on the Net screen meanwhile)
static __attribute__((noinline)) bool rk_resume(const radio_view_t *v, const otar_net_t *n, uint32_t now)
{
	settings_t *st = settings_begin();
	bool on = st->otar_run[0] != 0;
	uint8_t kid = st->otar_run[1];
	settings_end(0);
	if (!on)
		return true;
	if (v->otar.has_next && v->otar.next_kid == kid) {
		rekey_t *rk = pvPortMalloc(sizeof *rk);
		if (rk == NULL) {
			eng.run_wait = 1;
			return false;
		}
		memset(rk, 0, sizeof *rk);
		if (codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, kid, rk->tek, OTAR_KEY_LEN) == (int)OTAR_KEY_LEN) {
			(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, rk->tek, OTAR_KEY_LEN, rk->kcv);
			rk->keyed = true;
			rk->armed = true;
			rk->kid = kid;
			rk->system = v->otar.system;
			rk->keyset = v->otar.next_keyset != 0 ? v->otar.next_keyset : otar_ks_after(v->otar.keyset);
			rk->changeover = v->otar.changeover;
			// What is left to the changeover stands for the time the run asked for: a clock set back from here on
			// times the changeover again (rk_step)
			if (rk->changeover > v->otar.now_min && v->otar.now_min != 0)
				rk->mins = rk->changeover - v->otar.now_min > 0xFFFFu ? 0xFFFFu : (uint16_t)(rk->changeover - v->otar.now_min);
			rk->cur = 0xFF;
			rk_fill(rk, v->dmr.own_id, now);
			eng.rk = rk;
			eng.co_hand = false;
			if (rk->changeover != 0)
				auto_time(v);	// as at a rekey by the clocks: the members without a clock (7.4)
			eng.run_wait = 0;
			return true;
		}
		crypto_wipe(rk, sizeof *rk);	// the key is gone from the codeplug: nothing to send, and the Net screen says so
		vPortFree(rk);
		eng.run_wait = 2;
		run_mark(false, 0, now);
		return true;
	} else if (!v->otar.has_next && v->otar.has_kid && v->otar.kid == kid) {
		if (!co_start(v, kid, v->otar.keyset, n->net_id, n->rank, false)) {
			eng.run_wait = 1;	// not from this channel (no talkgroup): once the radio is on the net's
			return false;
		}
	}
	eng.run_wait = 0;
	run_mark(false, 0, now);
	return true;
}

uint8_t ui_svc_net_rekey(const radio_view_t *v, uint16_t mins)
{
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	crypto_wipe(&n, sizeof n);
	if (!nc)
		return UI_NET_NOT_NC;
	if (!v->otar.on) {
		// Key updates off (a net just started): on an AES channel on the net's key (CKR 1) they start there, under the
		// channel's key ID whether or not this radio holds that key, and the rekey follows once they have (engine_tick).
		// The run hands every member a new key; until 2026-11-29 a new net control was told "Turn on OTAR first", then
		// "Channel has no key: load or generate one" (found on the bench)
		if (v->ch.mode != RADIO_MODE_DMR || v->ch.kind != CODEPLUG_KIND_DMR_AES || v->ch.aes_ref == 0 ||
		    otar_ckr(v->ch.aes_ref) != 1u)
			return UI_NET_NOT_MANAGED;
		radio_req_otar(RADIO_OTAR_START, (uint8_t)(v->ch.aes_ref - 1u));
		eng.rk_after_start = true;
		eng.rk_after_mins = mins;
		eng.rk_after_at = hal_millis();
		return UI_NET_OK;
	}
	// A cancel run gives way to a new run (the new keyset replaces the withdrawn one where a member still holds it), but
	// only once the new run exists: a refusal below leaves the cancel run going
	if ((eng.rk != NULL && !eng.rk->cancel) || eng.tek_due || eng.tek_job || eng.ros.on || eng.wn.on)
		return UI_NET_BUSY;
	// The key ID: the first free one after the key in use. Key IDs are one octet and come round again after 255
	// rekeys: never one a keyset still names, whether or not the codeplug holds its key (a member refuses a new key
	// under the ID of its active or previous one, and this radio's own record would be overwritten)
	uint8_t kid = v->otar.kid;
	bool free_found = false;
	for (unsigned i = 0; i < 255u && !free_found; i++) {
		kid = (uint8_t)(kid + 1u);
		// ... and never 0 (36): no store reads key ID 0 as "none" (each mark has its own flag), but 0 is what
		// otar_run, otar_erase and otar_cut_kid hold when there is none, and the silent revoke's key never takes it
		free_found = kid != 0 &&
			     !(v->otar.has_kid && kid == v->otar.kid) && !(v->otar.has_next && kid == v->otar.next_kid) &&
			     !(v->otar.has_prev && kid == v->otar.prev_kid) && !ui_svc_aes_key_there(v->otar.system, kid);
	}
	if (!free_found)
		return UI_NET_NO_KID;
	rekey_t *rk = pvPortMalloc(sizeof *rk);
	if (rk == NULL)
		return UI_NET_BUSY;
	memset(rk, 0, sizeof *rk);
	rk->kid = kid;
	rk->system = v->otar.system;
	// The number after the active one: after 65535 comes 2 (36). Until 2026-11-29 the numbers ended at 65535 and
	// Send new key was refused from there on, 7.5 years into a rekey every hour
	rk->keyset = otar_ks_after(v->otar.keyset);
	// Above the last keyset withdrawn (7.9): a member that missed the WITHDRAW still holds that number with the old key,
	// and would refuse another key under it
	uint8_t cut_kid;
	uint32_t cut = cut_live(v, &cut_kid, hal_millis());
	if (cut != 0 && otar_ks_ahead((uint16_t)cut, v->otar.keyset) < KEYSET_STEP_MAX)
		rk->keyset = otar_ks_after((uint16_t)cut);
	rk->mins = v->otar.clock_ok ? mins : 0u;	// by the clocks, else by hand; counted from when the key is made
	rk->cur = 0xFF;
	rk_fill(rk, v->dmr.own_id, hal_millis());
	eng.run_wait = 0;	// a new key: what was said of a run lost before the restart is over
	rk_free();	// a cancel run, if any (see above)
	eng.rk = rk;
	eng.co_hand = false;
	if (rk->mins != 0)
		auto_time(v);	// the members without a clock get this one first (7.4)
	nl_add(UI_NL_REKEY, 0, mins);
	return UI_NET_OK;
}

uint8_t ui_svc_net_change_over(const radio_view_t *v)
{
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	uint16_t net_id = n.net_id;
	uint8_t rank = n.rank;
	crypto_wipe(&n, sizeof n);
	if (!nc)
		return UI_NET_NOT_NC;
	if (!v->otar.on || !v->otar.has_next)
		return UI_NET_NO_NEXT;
	if (v->dmr.target_private || v->dmr.target_id == 0)
		return UI_NET_NO_TG;
	uint32_t next_ks = v->otar.next_keyset != 0 ? v->otar.next_keyset : otar_ks_after(v->otar.keyset);
	if (!co_start(v, v->otar.next_kid, next_ks, net_id, rank, true))
		return UI_NET_NO_NEXT;
	eng.co_hand = eng.rk != NULL;
	return UI_NET_OK;
}

// CHANGEOVER copies to the talkgroup for key kid (keyset), under its group key "co" (7.3); then this radio too when
// then_local. False: no talkgroup, or the codeplug doesn't hold the key
static bool co_start(const radio_view_t *v, uint8_t kid, uint32_t keyset, uint16_t net_id, uint8_t rank, bool then_local)
{
	uint8_t tek[OTAR_KEY_LEN], k[OTAR_KEY_LEN];
	if (v->dmr.target_private || v->dmr.target_id == 0 ||
	    codeplug_traffic_key(v->otar.system, DMR_AES_ALG_AES256, kid, tek, sizeof tek) != (int)sizeof tek)
		return false;
	otar_group_mac_key(tek, OTAR_GK_CO, k);
	crypto_wipe(tek, sizeof tek);
	static otar_msg_t m;	// off the UI task's stack: the build below goes deep (otar_msg.c's body key)
	memset(&m, 0, sizeof m);
	m.net_id = net_id;
	m.rank = rank;
	m.msgnum = next_msgnum(hal_millis());
	m.keyset = keyset;
	m.kid = kid;
	otar_addr_t a = { v->dmr.own_id, v->dmr.target_id };
	eng.co_len = (uint8_t)otar_changeover_build(eng.co_msg, &a, k, &m);
	crypto_wipe(k, sizeof k);
	eng.co_tg = v->dmr.target_id;
	eng.co_left = CO_COPIES;
	eng.co_next = hal_millis();
	eng.co_then_local = then_local;
	return true;
}

// The rekey run a move or a cancel applies to: made, stored and this radio's next (not a cancel run already)
static rekey_t *run_planned(const radio_view_t *v, uint8_t *why)
{
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	crypto_wipe(&n, sizeof n);
	rekey_t *rk = eng.rk;
	*why = !nc ? UI_NET_NOT_NC : UI_NET_NO_NEXT;
	if (!nc || rk == NULL || !rk->armed || rk->cancel || !v->otar.has_next || v->otar.next_kid != rk->kid)
		return NULL;
	*why = UI_NET_OK;
	return rk;
}

// Every member asked again (a move's REKEY, a cancel's WITHDRAW), except one out of sync
static void run_again(rekey_t *rk, uint32_t now)
{
	for (uint8_t i = 0; i < rk->n; i++)
		if (rk->m[i].state != UI_RK_SYNC) {
			rk->m[i].state = UI_RK_WAIT;
			rk->m[i].due = now;
			rk->m[i].tries = 0;
			rk->m[i].sent = 0;	// an ACK of what was sent before no longer counts (its echo)
		}
	rk->cur = 0xFF;
}

uint8_t ui_svc_net_move(const radio_view_t *v, uint16_t mins)
{
	uint8_t why;
	rekey_t *rk = run_planned(v, &why);
	if (rk == NULL)
		return why;
	if (mins != 0 && (!v->otar.clock_ok || v->otar.now_min == 0))
		return UI_NET_NO_CLOCK;
	uint32_t now = hal_millis();
	rk->changeover = mins != 0 ? v->otar.now_min + mins : 0u;
	rk->mins = mins;
	radio_req_otar(RADIO_OTAR_NEXT_AT, rk->kid | (rk->changeover << 8));
	run_again(rk, now);
	eng.co_hand = false;
	if (mins != 0)
		auto_time(v);	// the members without a clock get this one first (7.4)
	return UI_NET_OK;
}

uint8_t ui_svc_net_cancel_change(const radio_view_t *v)
{
	uint8_t why;
	rekey_t *rk = run_planned(v, &why);
	if (rk == NULL)
		return why;
	// Net control 1 (the authority) only: a member's HELLO goes to it, and only its withdrawn number is known to the next
	// rekey; members take WITHDRAW from it alone (on_withdraw)
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;
	// Not within CANCEL_LATE_MIN of a changeover by the clocks: members are reached one at a time, and those not yet
	// told would change over to the withdrawn key alone
	if (rk->changeover != 0 && v->otar.clock_ok && rk->changeover < v->otar.now_min + CANCEL_LATE_MIN)
		return UI_NET_TOO_LATE;
	uint32_t now = hal_millis();
	rk->cancel = true;
	rk->cancel_by = now + CANCEL_RUN_MS;
	if (rk->changeover != 0 && v->otar.clock_ok && rk->changeover > v->otar.now_min) {
		uint32_t left = (rk->changeover - v->otar.now_min + 5u) * 60000u;	// past the changeover, 5 min to spare
		if (left > CANCEL_RUN_MS)
			rk->cancel_by = now + left;
	}
	rk->drop_at = now;
	crypto_wipe(rk->tek, sizeof rk->tek);	// sent no more
	run_mark(false, 0, now);	// after a restart the cancel run is taken up (cut_resume), not the rekey
	cut_put(rk->keyset, rk->kid, now);
	radio_req_otar(RADIO_OTAR_DROP_NEXT, rk->kid);
	run_again(rk, now);
	eng.co_hand = false;
	return UI_NET_OK;
}

void ui_svc_net_rekey_view(ui_rekey_view_t *r)
{
	memset(r, 0, sizeof *r);
	rekey_t *rk = eng.rk;
	if (rk == NULL)
		return;
	r->on = true;
	r->cancel = rk->cancel;
	r->kid = rk->kid;
	r->members = rk->n;
	for (uint8_t i = 0; i < rk->n; i++)
		r->done = (uint8_t)(r->done + (rk->m[i].state == UI_RK_OK));
	r->changeover = rk->changeover;
	unsigned bits = entropy_bits();
	r->presses = !rk->keyed && bits < ENTROPY_FULL ?
		(uint8_t)((ENTROPY_FULL - bits + ENTROPY_KEY_BITS - 1u) / ENTROPY_KEY_BITS) : 0;
}

bool ui_svc_net_rekey_member(uint16_t i, uint32_t *id, uint8_t *state, uint8_t *tries)
{
	rekey_t *rk = eng.rk;
	if (rk == NULL || i >= rk->n)
		return false;
	*id = rk->m[i].id;
	*state = rk->m[i].state;
	*tries = rk->m[i].tries;
	return true;
}
// A member added (again) by key fill: what was asked of the radio before (a wipe, silence, a silent revoke, its keys,
// its location) is no longer shown on its screen; one still under way is left to finish. Found on the bench: a radio
// wiped and joined again still showed "Radio wipe: wiped". Its HELLOs in the next OTAR_RESET_MS get the net's active
// key flagged reset (hello_answer)
void ui_svc_net_member_added(uint32_t id)
{
	eng.fresh_id = id;	// its first HELLOs get the net's active key flagged reset (7.12)
	eng.fresh_at = hal_millis();
	xp_release(id, eng.fresh_at);	// joined in person: approved (46)
	if (id == eng.zz.id && eng.zz.state != UI_ZZ_SENDING)
		memset(&eng.zz, 0, sizeof eng.zz);
	if (id == eng.sil.id && eng.sil.state != UI_SIL_SENDING)
		memset(&eng.sil, 0, sizeof eng.sil);
	if (id == eng.sr.id && eng.sr.state != UI_SR_SENDING && !eng.sr.revoke_due)
		memset(&eng.sr, 0, sizeof eng.sr);
	if (id == eng.inv.id && eng.inv.state != UI_INV_ASKING)
		memset(&eng.inv, 0, sizeof eng.inv);
	if (id == eng.loc.id && eng.loc.state != UI_LOC_ASKING)
		memset(&eng.loc, 0, sizeof eng.loc);
	gs_forget(id);
}

uint8_t ui_svc_net_roster_send(uint32_t only)
{
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	crypto_wipe(&n, sizeof n);
	if (!nc)
		return UI_NET_NOT_NC;
	if (eng.rk != NULL)
		return UI_NET_BUSY;
	uint32_t keep = eng.ros.on && (eng.ros.only != only || eng.ros.one) ? 0 : only;	// two at once: the whole roster
	ros_start(keep, false, false);
	return UI_NET_OK;
}

uint8_t ui_svc_net_set_channel(const radio_view_t *v)
{
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	crypto_wipe(&n, sizeof n);
	if (!nc)
		return UI_NET_NOT_NC;
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;	// members take the net's channel from the authority only (7.8)
	otar_chan_t c;
	if (!chan_of(v, &c))
		return UI_NET_NOT_DMR;
	if (eng.rk != NULL || eng.ros.on)
		return UI_NET_BUSY;
	chan_put(&c, hal_millis());
	ros_start(0, false, false);
	eng.ros.chan_only = true;
	return UI_NET_OK;
}

// Net control 1: move the net to channel num (otar.md 7.13). It becomes the net's channel, each member is sent MOVE on the
// channel this radio is on now, and this radio goes there once every member is done
uint8_t ui_svc_net_move_net(const radio_view_t *v, uint16_t num)
{
	static channel_t ch;	// large: not on the UI task's stack
	otar_net_t n;
	net_read(&n);
	bool nc = (n.flags & OTAR_NET_IN) && n.rank != 0;
	crypto_wipe(&n, sizeof n);
	if (!nc)
		return UI_NET_NOT_NC;
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;	// members take the net's channel from the authority only (7.8)
	if (!v->otar.on)
		return UI_NET_NOT_MANAGED;
	if (!codeplug_channel(num, &ch) || ch.mode != RADIO_MODE_DMR || ch.kind != CODEPLUG_KIND_DMR_AES ||
	    ch.system != v->otar.system || ch.aes_ref == 0 || otar_ckr(ch.aes_ref) != 1u)
		return UI_NET_NOT_AES;	// only to a channel on the net's keys: never the clear
	if (eng.rk != NULL || eng.ros.on)
		return UI_NET_BUSY;
	otar_chan_t c;
	memset(&c, 0, sizeof c);
	c.rx_hz = ch.rx_hz;
	c.tx_hz = ch.tx_hz;
	c.cc_ts = (uint8_t)((ch.color_code & 0x0Fu) | (ch.timeslot == 2u ? OTAR_CHAN_TS2 : 0u));
	size_t nl = strlen(ch.name);
	memcpy(c.name, ch.name, nl < OTAR_CHAN_NAME ? nl : OTAR_CHAN_NAME);
	chan_put(&c, hal_millis());
	ros_start(0, false, false);
	eng.ros.chan_only = true;
	eng.ros.move = true;
	eng.ros.move_num = num;
	return UI_NET_OK;
}

// A run's result on the Net screen: its age in s (*age_s), and true once it is older than STATUS_KEEP_MS and goes.
// Until 2026-11-30 "Roster: 0 sent, no answer 4" stayed for as long as the radio was on, hours after it mattered
#define STATUS_KEEP_MS	(60u * 60u * 1000u)
static bool status_old(uint32_t at, uint32_t *age_s)
{
	uint32_t age = hal_millis() - at;
	*age_s = age / 1000u;
	return age >= STATUS_KEEP_MS;
}

void ui_svc_net_roster_view(ui_roster_view_t *r)
{
	memset(r, 0, sizeof *r);
	r->on = eng.ros.on;
	r->chan_only = eng.ros.chan_only;
	r->pol_only = eng.ros.pol_only;
	r->move = eng.ros.move;
	r->no_chan = eng.ros.no_chan;
	r->done = eng.ros.done;
	if (r->done && status_old(eng.ros.done_at, &r->age_s))
		r->done = false;	// an old result goes from the Net screen
	r->sent = eng.ros.sent;
	r->failed = eng.ros.failed;
	r->asked = eng.ros.asked;
}

static void eng_view(ui_net_view_t *v)
{
	v->pend = eng.pend.on;
	v->pend_from = eng.pend.from_rank;
	v->pend_lost = eng.pend.e.rank;
	v->hello = eng.hello.state;
	v->sched_days = sched_get(&v->sched_at);
	v->sched_held = eng.sched_held;
	v->run_wait = eng.run_wait;
}

// This radio's rank in its net, 0 when not in one or a member
static uint8_t own_rank(void)
{
	otar_net_t n;
	net_read(&n);
	uint8_t r = (n.flags & OTAR_NET_IN) ? n.rank : 0;
	crypto_wipe(&n, sizeof n);
	return r;
}

// A roster change waits for these. A revoke waits for no more: not for a rekey run, which may stay open for a day
static bool roster_busy(void)
{
	return eng.ros.on || net.want_put || net.job_running || eng.sr.state == UI_SR_SENDING || eng.sr.revoke_due;
}

static bool net_busy(void)
{
	return eng.rk != NULL || roster_busy();
}

static void ros_start(uint32_t only, bool one, bool to_it)
{
	memset(&eng.ros, 0, sizeof eng.ros);
	eng.ros.on = true;
	eng.ros.only = only;
	eng.ros.one = one;
	eng.ros.to_it = to_it;
}

// A member's OTAR_M_OWED or OTAR_M_DSLOT stored (owed_note): one roster write, between runs and other roster writes
static bool owed_step(void)
{
	if (eng.owed_n == 0 || eng.ros.on || net.want_put || net.job_running)
		return false;
	uint32_t id = eng.owed_q[0].id;
	uint8_t bit = eng.owed_q[0].bit;
	bool set = eng.owed_q[0].set;
	memmove(&eng.owed_q[0], &eng.owed_q[1], sizeof eng.owed_q[0] * (size_t)(--eng.owed_n));
	otar_member_t m;
	if (!otar_roster_find(id, &m) || ((m.flags & bit) != 0) == set)
		return false;
	m.flags = set ? (uint8_t)(m.flags | bit) : (uint8_t)(m.flags & ~bit);
	net.member = m;
	net.put_done = false;
	net.want_put = true;
	return true;
}

// The net's policy changed on the authority: a run of its own to every radio, once no other run goes (otar.md 58.4).
// It goes between an open rekey run's REKEYs, as a revoke's does (ros_step)
static bool pol_step(void)
{
	if (!pol.run_due || eng.ros.on || net.want_put || net.job_running)
		return false;
	pol.run_due = false;
	ros_start(0, false, false);
	eng.ros.pol_only = true;
	return true;
}

static bool untold_scan(const otar_member_t *m, void *ctx)
{
	if ((m->flags & (OTAR_M_REVOKED | OTAR_M_UNTOLD)) != (OTAR_M_REVOKED | OTAR_M_UNTOLD))
		return true;
	*(uint32_t *)ctx = m->id;
	return false;
}

// A net control's revokes not told to the net yet (OTAR_M_UNTOLD): a run just over has its mark cleared (one roster
// write), then the next one found gets its run. Only between runs and roster writes, and the roster is walked only
// when something may have changed (a revoke, a run over, a start)
static bool untold_step(void)
{
	if (eng.ros.on || net.want_put || net.job_running)
		return false;
	if (eng.untold_done != 0) {
		otar_member_t m;
		uint32_t id = eng.untold_done;
		eng.untold_done = 0;
		eng.untold_look = true;
		if (!otar_roster_find(id, &m) || !(m.flags & OTAR_M_UNTOLD))
			return false;
		m.flags &= (uint8_t)~OTAR_M_UNTOLD;
		net.member = m;
		net.put_done = false;
		net.want_put = true;
		net.page_ok = false;
		return true;
	}
	if (!eng.untold_look)
		return false;
	uint32_t id = 0;
	(void)otar_roster_each(untold_scan, &id);
	eng.untold_look = id != 0;
	if (id == 0)
		return false;
	ros_start(id, true, true);
	return true;
}

// m into this radio's roster (the housekeeping task), then its entry to the net
static void put_and_tell(const otar_member_t *m, bool to_it)
{
	net.member = *m;
	net.put_done = false;
	net.want_put = true;
	net.page_ok = false;
	ros_start(m->id, true, to_it);
}

uint8_t ui_svc_net_set_rank(const radio_view_t *v, uint32_t id, uint8_t rank)
{
	uint8_t own = own_rank();
	if (own == 0)
		return UI_NET_NOT_NC;
	// The authority: net control 1, and after a take over the best-ranked net control left (10). Members take ranks
	// from it alone (on_roster); until 2026-11-28 only rank 1 could send them, so after a take over nobody could
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;
	if (net_busy())
		return UI_NET_BUSY;
	// A member (0) or a net control ranked below this radio: never its own rank or a better one (members refuse an
	// entry ranked above its sender, and two net controls of one rank would have no order)
	otar_member_t m;
	if ((rank != 0 && rank <= own) || rank > OTAR_RANK_MAX || id == v->dmr.own_id || !otar_roster_find(id, &m) ||
	    (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	m.rank = rank;
	put_and_tell(&m, true);
	eng.ros.pol_to_it = true;	// the policy after its entry: a net control gets the PIN, a member drops it (58.3)
	nl_add(UI_NL_RANK, id, rank);
	return UI_NET_OK;
}

uint8_t ui_svc_net_set_name(const radio_view_t *v, uint32_t id, const char *name)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	// The authority alone names, as it alone ranks (otar.md 10, 45): members take a name from it alone
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;
	if (name == NULL || !otar_name_ok(name))
		return UI_NET_BAD_NAME;
	// Not held by a rekey run, as a revoke isn't: on a net that rekeys every hour one is open most of the time. The
	// entry's one-entry run goes between the run's REKEYs (ros_step)
	if (roster_busy())
		return UI_NET_BUSY;
	otar_member_t m;
	if (!otar_roster_find(id, &m))
		return UI_NET_NO_MEMBER;
	// The entry as it is (its rank, flags and key unchanged), its name with it, then to every member, the member
	// itself too; a revoked one is sent nothing (ros_wanted)
	net.name_put = true;
	memset(net.name, 0, sizeof net.name);
	memcpy(net.name, name, strlen(name));
	put_and_tell(&m, true);
	return UI_NET_OK;
}

_Static_assert(UI_NET_NAME_MAX == OTAR_NAME_LEN + 1u, "a name and its terminator");
// Names as the lists show them, a few kept: a list draws its rows each frame, and each look is a walk of the
// codeplug area (otar_roster_each's note). Kept until the codeplug changes or a second passes
static struct {
	bool ok;
	uint8_t serial, next;
	uint32_t at;
	struct {
		uint32_t id;
		char name[UI_NET_NAME_MAX];
	} e[8];
} names;

void ui_svc_net_name(uint32_t id, char out[UI_NET_NAME_MAX])
{
	uint32_t now = hal_millis();
	if (!names.ok || names.serial != codeplug_kv_serial() || now - names.at >= 1000u) {
		memset(&names, 0, sizeof names);
		names.ok = true;
		names.serial = codeplug_kv_serial();
		names.at = now;
	}
	for (unsigned i = 0; i < sizeof names.e / sizeof names.e[0]; i++)
		if (names.e[i].id == id && id != 0) {
			memcpy(out, names.e[i].name, UI_NET_NAME_MAX);
			return;
		}
	char nm[OTAR_NAME_LEN + 1];
	if (otar_name_get(id, nm) > 0) {
		memcpy(out, nm, sizeof nm);
	} else {	// its DMR ID in digits
		char d[10];
		unsigned n = 0;
		uint32_t x = id;
		do {
			d[n++] = (char)('0' + x % 10u);
			x /= 10u;
		} while (x != 0 && n < sizeof d);
		for (unsigned i = 0; i < n; i++)
			out[i] = d[n - 1u - i];
		out[n] = 0;
	}
	uint8_t k = names.next;
	names.next = (uint8_t)((k + 1u) % (sizeof names.e / sizeof names.e[0]));
	names.e[k].id = id;
	memcpy(names.e[k].name, out, UI_NET_NAME_MAX);
}

static bool index_scan(const otar_member_t *m, void *ctx)
{
	int32_t *c = ctx;	// the DMR ID looked for, the index found, the count so far
	if (m->id == (uint32_t)c[0]) {
		c[1] = c[2];
		return false;
	}
	c[2]++;
	return true;
}

int ui_svc_net_member_index(uint32_t id)
{
	int32_t c[3] = { (int32_t)id, -1, 0 };
	(void)otar_roster_each(index_scan, c);
	return c[1];
}

uint8_t ui_svc_net_revoke(const radio_view_t *v, uint32_t id)
{
	uint8_t own = own_rank();
	if (own == 0)
		return UI_NET_NOT_NC;
	// During a rekey run too (it stays open until its changeover, up to a day): the radio is out of the run at once,
	// so it is sent no REKEY (nor a cancel's WITHDRAW) from here on, and its entry goes to the net between the run's
	// REKEYs (ros_step). A key it took before the revoke it keeps: Cancel the change or the next rekey answers that
	// A roster run going on (another revoke's, minutes with members out of reach): this one is stored at once and
	// told after it, in turn. Only the roster write itself (a second or so) and a silent revoke are waited for
	if (net.want_put || net.job_running || eng.sr.state == UI_SR_SENDING || eng.sr.revoke_due)
		return UI_NET_BUSY;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (m.rank != 0 && m.rank <= own)
		return UI_NET_HIGHER;
	// Stored as not told; untold_step starts its run once the entry is written and no other run goes on, here or after
	// a restart, and clears the mark when the run is over. The radio is told too: Removed from the net (7.5)
	m.flags |= OTAR_M_REVOKED | OTAR_M_UNTOLD;
	rk_drop_id(id);
	net.member = m;
	net.put_done = false;
	net.want_put = true;
	net.page_ok = false;
	eng.untold_look = true;
	nl_add(UI_NL_REVOKE, id, 0);
	return UI_NET_OK;
}

typedef struct {
	uint8_t own;
	bool found;
	otar_member_t *best;
} tow_t;

static bool tow_scan(const otar_member_t *m, void *ctx)
{
	tow_t *t = ctx;
	if (m->rank != 0 && m->rank < t->own && !(m->flags & OTAR_M_REVOKED) && (!t->found || m->rank < t->best->rank)) {
		*t->best = *m;
		t->found = true;
	}
	return true;
}

// The net control a take over by this radio (rank own) revokes: the best-ranked one above it that isn't revoked
static bool take_over_who(uint8_t own, otar_member_t *best)
{
	if (own < 2u)
		return false;
	tow_t t = { own, false, best };
	(void)otar_roster_each(tow_scan, &t);
	return t.found;
}

uint8_t ui_svc_net_take_over_who(void)
{
	otar_member_t best;
	return take_over_who(own_rank(), &best) ? best.rank : 0;
}

uint8_t ui_svc_net_take_over(const radio_view_t *v, uint8_t *lost)
{
	(void)v;
	uint8_t own = own_rank();
	*lost = 0;
	if (own < 2u)
		return UI_NET_NOT_NC;
	if (net_busy())
		return UI_NET_BUSY;
	otar_member_t best;
	if (!take_over_who(own, &best))
		return UI_NET_NO_LOST;
	*lost = best.rank;
	best.flags |= OTAR_M_REVOKED;
	put_and_tell(&best, false);
	nl_add(UI_NL_TAKE_OVER, best.id, 0);
	return UI_NET_OK;
}

static uint8_t net_wipe(const radio_view_t *v, uint32_t id, bool whole, bool kill)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	// A removed radio too (until 2026-11-28 it was refused, so "remove, then wipe" couldn't be done). One removed
	// silently, or one that was off when it was removed, still holds its pair keys with this net control and this
	// radio on its roster: it takes the wipe as any member, by rank. One that was told "Removed" erased its key pair
	// (ros_stored) and can open nothing more: the wipe shows "no answer", which is why Remove asks to wipe first
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.rank != 0 && m.rank <= own_rank()))
		return UI_NET_NO_MEMBER;	// not a net control of this rank or above (7.5)
	if (eng.zz.state == UI_ZZ_SENDING || eng.wn.on)
		return UI_NET_BUSY;
	if (whole) {	// the whole radio can't be undone: a second net control's yes first (51)
		uint8_t g = tp_gate(v, kill ? OTAR_TP_KILL : OTAR_TP_SANITIZE, id);
		if (g != UI_NET_OK)
			return g;
	}
	memset(&eng.zz, 0, sizeof eng.zz);
	eng.zz.id = id;
	eng.zz.state = UI_ZZ_SENDING;
	eng.zz.whole = whole;
	eng.zz.kill = kill;
	eng.zz.send = true;
	nl_add(UI_NL_WIPE, id, (uint16_t)((whole ? 1u : 0u) | (kill ? 2u : 0u)));
	return UI_NET_OK;
}

uint8_t ui_svc_net_wipe(const radio_view_t *v, uint32_t id, bool whole)
{
	return net_wipe(v, id, whole, false);
}

// Kill (otar.md 65.3): Sanitize's message under a type of its own, its own two-person action
uint8_t ui_svc_net_kill(const radio_view_t *v, uint32_t id)
{
	return net_wipe(v, id, true, true);
}

bool ui_svc_net_wipe_kill(uint32_t id)
{
	return id != 0 && id == eng.zz.id && eng.zz.kill;
}

bool ui_svc_net_wipe_whole(uint32_t id)
{
	return id != 0 && id == eng.zz.id && eng.zz.whole;
}

// Wipe the net (otar.md 40): the authority sends each other radio of the member list the keys-only ZEROIZE, one at a
// time through the single wipe's machinery (its tries, its wait for the ACK), each under that member's own pair keys:
// no group message, which anybody holding the traffic key could forge
uint8_t ui_svc_net_wipe_net(const radio_view_t *v, bool whole)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (authority() != v->dmr.own_id)
		return UI_NET_NOT_FIRST;
	if (eng.zz.state == UI_ZZ_SENDING || eng.wn.on || eng.rk != NULL)
		return UI_NET_BUSY;
	uint8_t g = tp_gate(v, whole ? OTAR_TP_SANITIZE_NET : OTAR_TP_ZEROIZE_NET, 0);	// a second net control's yes (51)
	if (g != UI_NET_OK)
		return g;
	memset(&eng.wn, 0, sizeof eng.wn);
	uint16_t total = 0;
	(void)otar_roster_window(0, &eng.ros_e, 1, &total);
	eng.wn.total = (uint8_t)(total > 0 ? total - 1u : 0u);
	eng.wn.whole = whole;
	eng.wn.on = true;
	nl_add(UI_NL_WIPE_NET, 0, whole);
	return UI_NET_OK;
}

void ui_svc_net_wipe_net_view(ui_wn_view_t *r)
{
	r->on = eng.wn.on;
	r->tried = eng.wn.tried;
	r->whole = eng.wn.whole;
	r->total = eng.wn.total;
	r->wiped = eng.wn.wiped;
	r->failed = eng.wn.failed;
	memcpy(r->no_ans, eng.wn.no_ans, sizeof r->no_ans);
}

uint8_t ui_svc_net_wipe_net_self(void)
{
	if (!eng.wn.tried)
		return UI_NET_BUSY;
#if CONFIG_ZEROIZE
	// As each member's: its keys (the net ends with them, zeroize.c), or the whole radio to its factory state
	(void)(eng.wn.whole ? ui_svc_wipe_all_start() : ui_svc_clear_keys_start());
#endif
	return UI_NET_OK;
}

// ... its step at each tick: the last member's answer counted, the next member asked; after the last, this radio's
// own wipe when every member answered "wiped"
static __attribute__((noinline)) void wn_step(const radio_view_t *v)
{
	if (!eng.wn.on || eng.zz.state == UI_ZZ_SENDING)
		return;
	if (eng.wn.cur != 0) {
		if (eng.zz.id == eng.wn.cur && eng.zz.state == UI_ZZ_WIPED) {
			eng.wn.wiped++;
		} else {
			if (eng.wn.failed < UI_WN_SHOW) {
				eng.wn.no_ans[eng.wn.failed] = eng.wn.cur;
				memcpy(eng.wn.no_nums[eng.wn.failed], eng.zz.nums, sizeof eng.wn.no_nums[0]);
			}
			eng.wn.failed++;
		}
		eng.wn.cur = 0;
	}
	// The next member but this radio, revoked ones too: one walk
	uint16_t next;
	uint32_t id = roster_next(v->dmr.own_id, eng.wn.at, 0, &next);
	if (id != 0) {
		eng.wn.at = next;
		memset(&eng.zz, 0, sizeof eng.zz);
		eng.zz.id = eng.wn.cur = id;
		eng.zz.whole = eng.wn.whole;
		eng.zz.state = UI_ZZ_SENDING;
		eng.zz.send = true;
		return;
	}
	eng.wn.on = false;
	eng.wn.tried = true;
	eng.wn.ended_at = hal_millis();
	if (eng.wn.failed == 0)
		(void)ui_svc_net_wipe_net_self();
}

uint8_t ui_svc_net_silence(const radio_view_t *v, uint32_t id, bool on)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED) ||
	    (m.rank != 0 && m.rank <= own_rank()))
		return UI_NET_NO_MEMBER;	// as a wipe: a net control only of a lower rank (7.11)
	if (eng.sil.state == UI_SIL_SENDING)
		return UI_NET_BUSY;
	memset(&eng.sil, 0, sizeof eng.sil);
	eng.sil.id = id;
	eng.sil.on = on;
	eng.sil.state = UI_SIL_SENDING;
	eng.sil.send = true;
	nl_add(UI_NL_SILENCE, id, on);
	return UI_NET_OK;
}

uint8_t ui_svc_net_silence_state(uint32_t id, bool *on)
{
	*on = eng.sil.on;
	return id != 0 && id == eng.sil.id ? eng.sil.state : (uint8_t)UI_SIL_NONE;
}

uint8_t ui_svc_net_silent_revoke(const radio_view_t *v, uint32_t id)
{
	uint8_t own = own_rank();
	if (own == 0)
		return UI_NET_NOT_NC;
	if (!v->otar.on)
		return UI_NET_NOT_MANAGED;
	if (roster_busy())
		return UI_NET_BUSY;	// not for a rekey run: as Revoke (ui_svc_net_revoke)
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (m.rank != 0 && m.rank <= own)
		return UI_NET_HIGHER;
	// Above the net's every number, a withdrawn one too: the member may hold any of them, and takes only a higher one
	uint8_t ckid;
	uint32_t ks = v->otar.keyset;
	if (v->otar.has_next && ks_newer(v->otar.next_keyset, ks))
		ks = v->otar.next_keyset;
	uint32_t cut = cut_live(v, &ckid, hal_millis());
	if (ks_newer(cut, ks))
		ks = cut;
	if (eng.rk != NULL && ks_newer(eng.rk->keyset, ks))
		ks = eng.rk->keyset;	// ... and the number of a run whose key isn't this radio's next yet
	rk_drop_id(id);		// out of an open rekey run from now: its only REKEY is the throwaway's
	memset(&eng.sr, 0, sizeof eng.sr);
	eng.sr.id = id;
	eng.sr.keyset = otar_ks_after((uint16_t)ks);	// round the ring (36)
	eng.sr.state = UI_SR_SENDING;
	eng.sr.send = true;
	nl_add(UI_NL_SREVOKE, id, 0);
	return UI_NET_OK;
}

uint8_t ui_svc_net_silent_revoke_state(uint32_t id)
{
	return id != 0 && id == eng.sr.id ? eng.sr.state : (uint8_t)UI_SR_NONE;
}

bool ui_svc_net_out_of_sync(uint32_t id)
{
	return id != 0 && id == eng.oos_id;
}

uint8_t ui_svc_net_wipe_state(uint32_t id)
{
	return id != 0 && id == eng.zz.id ? eng.zz.state : (uint8_t)UI_ZZ_NONE;
}

uint8_t ui_svc_net_accept(bool yes)
{
	if (!eng.pend.on)
		return UI_NET_NO_LOST;
	if (yes) {
		if (net.want_put || net.job_running)
			return UI_NET_BUSY;	// a roster write is under way: it still waits, to be accepted again
		net.member = eng.pend.e;
		net.put_done = false;
		net.want_put = true;
		net.page_ok = false;
		rk_drop_id(eng.pend.e.id);	// the lost net control, revoked: out of this radio's own rekey run
	}
	eng.pend.on = false;
	return UI_NET_OK;
}

// In a net the net decides (otar.md 40): while this radio is in one (not removed) its three permissions stay on, and
// Leave the net is the only way out of them. Until 2026-11-29 a member could turn each off
static bool net_decides(const settings_t *st)
{
	return (st->otar_net.flags & (OTAR_NET_IN | OTAR_NET_REMOVED)) == OTAR_NET_IN;
}

void ui_svc_net_set_remote_wipe(bool on)
{
	settings_t *st = settings_begin();
	on = on || net_decides(st);
	st->otar_wipe = on ? 1u : 0u;
	settings_end(hal_millis());
}

void ui_svc_net_set_share_location(bool on)
{
	settings_t *st = settings_begin();
	on = on || net_decides(st);
	st->otar_loc_off = on ? 0u : 1u;
	settings_end(hal_millis());
}

void ui_svc_net_set_remote_silence(bool on)
{
	settings_t *st = settings_begin();
	on = on || net_decides(st);
	st->otar_sil = on ? (uint8_t)(st->otar_sil & ~SETTINGS_OSIL_OFF) : (uint8_t)(st->otar_sil | SETTINGS_OSIL_OFF);
	settings_end(hal_millis());
}

bool ui_svc_net_silence_held(void)
{
	settings_t *st = settings_begin();
	bool held = net_decides(st) && (st->otar_sil & SETTINGS_OSIL_BY_NC) != 0u;
	settings_end(0);
	return held;
}

bool ui_svc_net_decides(void)
{
	settings_t *st = settings_begin();
	bool d = net_decides(st);
	settings_end(0);
	return d;
}

uint8_t ui_svc_net_locate(const radio_view_t *v, uint32_t id)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (eng.loc.state == UI_LOC_ASKING)
		return UI_NET_BUSY;
	memset(&eng.loc, 0, sizeof eng.loc);
	eng.loc.id = id;
	eng.loc.state = UI_LOC_ASKING;
	eng.loc.send = true;
	return UI_NET_OK;
}

void ui_svc_net_locate_view(uint32_t id, ui_loc_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id == 0 || id != eng.loc.id)
		return;
	r->state = eng.loc.state;
	uint32_t now = hal_millis();
	if (r->state != UI_LOC_GOT) {
		// No position: the answer's own age (a "no fix" from hours ago isn't today's)
		if (r->state != UI_LOC_ASKING)
			r->age_s = (uint32_t)(now - eng.loc.got_at) / 1000u;
		return;
	}
	r->lat = eng.loc.lat;
	r->lon = eng.loc.lon;
	r->alt_m = eng.loc.alt_m;
	r->age_s = eng.loc.age_s + (uint32_t)(now - eng.loc.got_at) / 1000u;
#if CONFIG_POSITION
	// From where this radio is, exactly (no ambiguity: it is only shown here)
	position_fix_t f;
	if (position_fix(&f, now) != POSITION_SRC_NONE) {
		r->range = true;
		dmr_gps_range(f.lat, f.lon, eng.loc.lat, eng.loc.lon, &r->dist_m, &r->bearing);
	}
#endif
}

static uint8_t time_start(const radio_view_t *v)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (!v->otar.on || !gps_clock(v))
		return UI_NET_NO_CLOCK;	// GPS only (48): never a time set by hand, the board's or the net's own
	if (eng.tm_left != 0)
		return UI_NET_BUSY;
	otar_member_t first;
	uint16_t total = 0;
	(void)otar_roster_window(0, &first, 1, &total);
	eng.tm_i = 0;
	eng.tm_left = total;	// each member in turn (7.4)
	eng.tm_auto = false;	// Send the time: to every member
	eng.tm_next = hal_millis();
	eng.tm_sent = 0;
	eng.tm_failed = 0;
	eng.tm_show = false;
	eng.tm_done_at = 0;
	return UI_NET_OK;
}

// Send the time on the Net screen: as time_start, its results shown there. Until 2026-11-30 only a toast said it was
// being sent, and nothing whether it arrived
uint8_t ui_svc_net_send_time(const radio_view_t *v)
{
	uint8_t r = time_start(v);
	if (r == UI_NET_OK)
		eng.tm_show = true;
	return r;
}

void ui_svc_net_time_view(ui_time_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (!eng.tm_show)
		return;
	r->on = eng.tm_left != 0 || eng.tm_inflight;
	if (!r->on && eng.tm_done_at == 0) {
		uint32_t t = hal_millis();
		eng.tm_done_at = t != 0 ? t : 1u;	// the run just ended (0 means running)
	}
	r->shown = r->on || !status_old(eng.tm_done_at, &r->age_s);
	r->sent = eng.tm_sent;
	r->failed = eng.tm_failed;
}

uint8_t ui_svc_net_set_schedule(const radio_view_t *v, uint8_t days)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (days != 0 && !v->otar.clock_ok)
		return UI_NET_NO_CLOCK;
	sched_put(days, days != 0 ? v->otar.now_min + sched_minutes(days) : 0, hal_millis());
	// The members' key check-in goes by it (44): to every member now, with the net's channel, when this radio is the
	// authority and nothing else runs; else at each member's next HELLO, whose answer carries it
	otar_chan_t c;
	chan_get(&c);
	if (c.rx_hz != 0 && authority() == v->dmr.own_id && eng.rk == NULL && !eng.ros.on) {
		ros_start(0, false, false);
		eng.ros.chan_only = true;
	}
	return UI_NET_OK;
}

void ui_svc_net_quick(ui_net_quick_t *q)
{
	uint8_t f = SETTINGS_FIELD(otar_net.flags);
	q->in_net = (f & OTAR_NET_IN) != 0;
	q->rank = q->in_net ? SETTINGS_FIELD(otar_net.rank) : 0u;
	q->starting = net.starting;
	q->pend = eng.pend.on;
}

// ---- Policy and the net PIN (otar.md 58) ----
void ui_svc_net_policy_view(ui_pol_view_t *r)
{
	const otar_policy_t *p = pol_cur();
	memset(r, 0, sizeof *r);
	r->flags = p->flags;
	r->co = p->co;
	r->co_min = otar_policy_co_min(p->co);
	r->pin_set = p->pin_set;
	r->lw = otar_policy_lw(p->xp);
	r->sv = otar_policy_sv(p->xp);
	r->dslot = (p->flags & OTAR_POL_DSLOT) != 0;
	r->pin_wait_ms = ui_svc_net_pin_wait_ms();
	uint32_t at;
	r->sched = own_rank() != 0 ? sched_get(&at) : msched_get(&at);
}

// The senior net control alone sets the policy (58.2); its members take it from it alone
static uint8_t pol_setter(const radio_view_t *v)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	return authority() == v->dmr.own_id ? UI_NET_OK : UI_NET_NOT_FIRST;
}

uint8_t ui_svc_net_set_policy(const radio_view_t *v, uint8_t flags, uint8_t co)
{
	uint8_t r = pol_setter(v);
	if (r != UI_NET_OK)
		return r;
	otar_policy_t p = *pol_cur();
	p.flags = (uint8_t)(flags & OTAR_POL_FLAGS);
	p.co = co < OTAR_POL_CO_N ? co : p.co;
	pol_store(&p);
	crypto_wipe(&p, sizeof p);
	pol.run_due = true;	// to every radio (pol_step)
	return UI_NET_OK;
}

uint8_t ui_svc_net_set_opts(const radio_view_t *v, uint8_t lw, uint8_t sv)
{
	uint8_t r = pol_setter(v);
	if (r != UI_NET_OK)
		return r;
	otar_policy_t p = *pol_cur();
	p.xp = otar_policy_xp_with(p.xp, lw, sv);
	pol_store(&p);
	crypto_wipe(&p, sizeof p);
	pol.run_due = true;
	return UI_NET_OK;
}

// Lone worker and survival mode as the net sets them (58.6), for every radio of it, net controls too, while it is in
// the net and not removed. -1: the radio's own setting
int32_t ui_svc_net_lone(void)
{
	if (!in_net_decides())
		return -1;
	uint8_t i = otar_policy_lw(pol_cur()->xp);
	return i != 0 ? (int32_t)otar_policy_lw_min(i) : -1;
}

int32_t ui_svc_net_surv(void)
{
	if (!in_net_decides())
		return -1;
	uint8_t s = otar_policy_sv(pol_cur()->xp);
	return s != 0 ? (int32_t)s : -1;
}

// The net's data on a repeater's other slot (otar.md 60)
typedef struct {
	uint32_t own;
	uint16_t n;
} dsm_t;

static bool dslot_scan(const otar_member_t *m, void *ctx)
{
	dsm_t *f = ctx;
	if (m->id != f->own && !(m->flags & (OTAR_M_REVOKED | OTAR_M_DSLOT)))
		f->n++;
	return true;
}

uint16_t ui_svc_net_dslot_missing(uint32_t own)
{
	if (own_rank() == 0)
		return 0;
	dsm_t f = { .own = own };
	(void)otar_roster_each(dslot_scan, &f);
	return f.n;
}

bool ui_svc_net_dslot(void)
{
	return in_net_decides() && (pol_cur()->flags & OTAR_POL_DSLOT) != 0;
}

uint8_t ui_svc_net_pin_set(const radio_view_t *v, const char *pin, uint8_t len)
{
	uint8_t r = pol_setter(v);
	if (r != UI_NET_OK)
		return r;
	if (!otar_pin_valid(pin, len))
		return UI_NET_BAD_PIN;
	otar_policy_t p = *pol_cur();
	entropy_take(p.salt, sizeof p.salt);
	otar_pin_hash(p.salt, pin, p.hash);
	p.pin_set = true;
	p.wrong = 0;
	pol_store(&p);
	crypto_wipe(&p, sizeof p);
	pol.last_wrong_ms = 0;
	pol.run_due = true;	// the backups get the new PIN's hash (58.3)
	return UI_NET_OK;
}

uint32_t ui_svc_net_pin_wait_ms(void)
{
	const otar_policy_t *p = pol_cur();
	if (!p->pin_set)
		return 0;
	uint32_t d = otar_pin_delay_ms(p->wrong), gone = hal_millis() - pol.last_wrong_ms;
	return gone >= d ? 0u : d - gone;
}

uint8_t ui_svc_net_pin_try(const char *pin, uint8_t len, uint32_t *wait_ms)
{
	*wait_ms = 0;
	const otar_policy_t *cur = pol_cur();
	if (!cur->pin_set)
		return UI_NP_NONE;
	uint32_t w = ui_svc_net_pin_wait_ms();
	if (w != 0) {
		*wait_ms = w;
		return UI_NP_WAIT;
	}
	otar_policy_t p = *cur;
	bool right = otar_pin_check(&p, pin, len);
	if (right && p.wrong == 0) {
		crypto_wipe(&p, sizeof p);
		return UI_NP_RIGHT;
	}
	// The count kept over a restart (58.3): the record written with it
	p.wrong = right ? 0u : (uint8_t)(p.wrong < OTAR_PIN_WRONG_MAX ? p.wrong + 1u : OTAR_PIN_WRONG_MAX);
	pol_store(&p);
	crypto_wipe(&p, sizeof p);
	if (right)
		return UI_NP_RIGHT;
	pol.last_wrong_ms = hal_millis();
	*wait_ms = ui_svc_net_pin_wait_ms();
	return UI_NP_WRONG;
}

uint8_t ui_svc_net_inventory(const radio_view_t *v, uint32_t id)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	otar_member_t m;
	if (id == v->dmr.own_id || !otar_roster_find(id, &m) || (m.flags & OTAR_M_REVOKED))
		return UI_NET_NO_MEMBER;
	if (eng.inv_to != 0 || eng.inv.state == UI_INV_ASKING || (eng.rc != NULL && eng.rc->on))
		return UI_NET_BUSY;	// one INVENTORY at a time: Check all members asks each in turn
	inv_ask(id, hal_millis());
	return UI_NET_OK;
}

typedef struct {
	rollcall_t *rc;
	uint32_t own;
} rc_fill_t;

static bool rc_fill(const otar_member_t *m, void *ctx)
{
	rc_fill_t *f = ctx;
	if (m->id != f->own && !(m->flags & OTAR_M_REVOKED))
		f->rc->m[f->rc->n++] = (rc_member_t){ .id = m->id, .state = UI_RC_WAIT };
	return f->rc->n < OTAR_ROSTER_MAX - 1u;
}

uint8_t ui_svc_net_rollcall(const radio_view_t *v)
{
	if (own_rank() == 0)
		return UI_NET_NOT_NC;
	if (eng.rc != NULL && eng.rc->on)
		return UI_NET_BUSY;	// running: its progress shows; once done, another starts
	if (eng.rc == NULL)
		eng.rc = pvPortMalloc(sizeof *eng.rc);
	rollcall_t *rc = eng.rc;
	if (rc == NULL)
		return UI_NET_BUSY;
	memset(rc, 0, sizeof *rc);
	rc->cur = 0xFF;
	// Every member but this radio and the revoked, in roster order, from one walk (until 2026-12-05 a walk per member)
	rc_fill_t f = { rc, v->dmr.own_id };
	(void)otar_roster_each(rc_fill, &f);
	if (rc->n == 0) {
		vPortFree(rc);
		eng.rc = NULL;
		return UI_NET_NO_MEMBER;
	}
	rc->on = true;
	return UI_NET_OK;
}

void ui_svc_net_rollcall_view(ui_rc_view_t *r)
{
	memset(r, 0, sizeof *r);
	const rollcall_t *rc = eng.rc;
	if (rc == NULL)
		return;
	r->on = rc->on;
	r->done = !rc->on;
	r->members = rc->n;
	for (uint8_t i = 0; i < rc->n; i++)
		r->ok = (uint8_t)(r->ok + (rc->m[i].state == UI_RC_OK));
}

bool ui_svc_net_rollcall_member(uint16_t i, ui_rc_member_t *m)
{
	memset(m, 0, sizeof *m);
	const rollcall_t *rc = eng.rc;
	if (rc == NULL || i >= rc->n)
		return false;
	m->id = rc->m[i].id;
	m->state = rc->m[i].state;
	m->keyset = rc->m[i].keyset;
	m->next = rc->m[i].next;
	return true;
}

void ui_svc_net_inventory_view(uint32_t id, ui_inv_view_t *r)
{
	memset(r, 0, sizeof *r);
	if (id != eng.inv.id)
		return;
	r->state = eng.inv.state;
	r->n = eng.inv.n;
	for (unsigned i = 0; i < 2u; i++) {
		r->keyset[i] = eng.inv.keyset[i];
		r->same[i] = eng.inv.same[i];
	}
}

#define UI_SVC_OTAR_PART
#include "ui_svc_otar_zone.c"	// zones over the air (otar.md 47), the fork's
#include "ui_svc_otar_watch.c"	// intruder alert (otar.md 49)
#include "ui_svc_otar_log.c"	// net log (otar.md 50)
#include "ui_svc_otar_tp.c"	// two-person rule (otar.md 51)
#include "ui_svc_otar_stun.c"	// stun and revive (otar.md 52)
#include "ui_svc_otar_trk.c"	// position tracking (otar.md 53)
#include "ui_svc_otar_em.c"	// secure emergency and duress (otar.md 54)
#include "ui_svc_otar_listen.c"	// remote listen (otar.md 55)
#include "ui_svc_otar_kp.c"	// key pair rotation (otar.md 56)
#include "ui_svc_otar_status.c"	// Get status (otar.md 57), the fork's
#include "ui_svc_otar_fleet.c"	// Fleet status (otar.md 59)
#undef UI_SVC_OTAR_PART
#endif
