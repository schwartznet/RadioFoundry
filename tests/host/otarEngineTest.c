// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The OTAR engine (core/ui/ui_svc_otar.c, docs/spec/otar.md 7-10, 23) on the host: the real engine, messages and
// crypto, with the radio core, codeplug, settings, storage jobs and transport faked here. The test plays the other
// radio with its own key pair, building and opening real messages (otar_msg.c): first the engine is a member and the
// test its net control, then the engine is net control 1 and the test a member.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "ui_svc.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "otar/otar_api.h"
#include "otar/otar_crypto.h"
#include "otar/otar_keys.h"
#include "otar/otar_msg.h"
#include "otar/otar_net.h"
#include "radio/radio.h"
#include "input/input.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "support/entropy.h"
#include "support/hkdf.h"
#include "support/kcv.h"
#include "support/utc_clock.h"
#include "dmr/call/dmr_lc.h"
#include "radio/silence.h"
#include "radio/scan.h"
#if CONFIG_POSITION
#include "position/position.h"
#endif
#include "FreeRTOS.h"

static int failures, checks;
#define ACK_WAIT_TEST_MS	21000u	// past the engine's ACK_WAIT_MS (20 s)
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#define ENGINE_ID	4675810u	// the radio under test
#define PEER_ID		4678512u	// the test's radio
#define OTHER_NC	4674131u	// a second net control on the roster
#define NET_ID		0x8B16u

// --- the clock
static uint32_t now_ms = 1000;
uint32_t hal_millis(void) { return now_ms; }
uint32_t hal_micros(void) { return now_ms * 1000u; }
// The source the radio task's clock gives (a net control sends TIME only from GPS, otar.md 47)
static uint8_t utc_src = UTC_SRC_GPS;
bool utc_clock_now(uint32_t ms, int64_t *s, uint8_t *src)
{
	*s = OTAR_EPOCH_UNIX + 30LL * 86400 + ms / 1000u;
	if (src)
		*src = utc_src;
	return true;
}
void utc_clock_set(int64_t s, uint32_t ms, uint8_t src) { (void)s; (void)ms; (void)src; }

// --- the heap
void *pvPortMalloc(size_t n) { return malloc(n); }
void vPortFree(void *p) { free(p); }
// --- the scheduler, suspended by the emergency wipe's hook (zeroize_otar_hook): it resumes what it suspends
static int suspended;
void vTaskSuspendAll(void) { suspended++; }
long xTaskResumeAll(void) { suspended--; return 0; }

// --- settings: the live copy, and what a save has written. auto_save off: nothing reaches the "flash"
static settings_t live, saved;
static bool auto_save = true;
static unsigned xp_save_n;	// saves that changed key expiry's bytes: each a flash write on the radio (settings.c)
static unsigned mn_save_n;	// ... that changed the message numbers' reservation (otar_msgnum)
settings_t *settings_begin(void) { return &live; }
void settings_end(uint32_t ms)
{
	(void)ms;
	if (auto_save) {
		mn_save_n += live.otar_msgnum != saved.otar_msgnum;
		xp_save_n += memcmp(live.otar_xp_bits, saved.otar_xp_bits, sizeof live.otar_xp_bits) != 0 ||
			     memcmp(live.otar_xp_touch, saved.otar_xp_touch, sizeof live.otar_xp_touch) != 0;
		saved = live;
	}
}
void settings_end_soon(uint32_t ms) { settings_end(ms); }
bool settings_u32_is_saved(size_t off, uint32_t v)
{
	uint32_t a, b;
	memcpy(&a, (uint8_t *)&live + off, 4);
	memcpy(&b, (uint8_t *)&saved + off, 4);
	return a == v && b == v;
}
uint32_t settings_read_field(size_t off, size_t size)
{
	uint32_t v = 0;
	memcpy(&v, (uint8_t *)&live + off, size <= 4 ? size : 4);
	return v;
}

// What the settings store says of itself: changes wait for their save while auto_save is off
void settings_get_stats(settings_stats_t *s)
{
	memset(s, 0, sizeof *s);
	s->dirty = memcmp(&live, &saved, sizeof live) != 0;
}
// The settings ring's scrub (after a Leave or a revoke): counted; scrub_fail makes it fail
static int scrubs;
static bool scrub_fail;
static bool scrub_busy;		// ... and this, refused for now (a hold, a codeplug write pending): nothing touched
bool settings_scrub(void)
{
	scrubs++;
	if (!scrub_fail)
		saved = live;
	return !scrub_fail;
}
settings_scrub_t settings_scrub_ring(void)
{
	scrubs++;
	if (scrub_busy)
		return SETTINGS_SCRUB_BUSY;
	if (!scrub_fail)
		saved = live;
	return scrub_fail ? SETTINGS_SCRUB_FAILED : SETTINGS_SCRUB_DONE;
}

// --- storage jobs: run at once; job_hold: the next one posted waits for job_release (the housekeeping task is busy)
static bool job_hold;
static void (*job_fn)(void *);
static void *job_ctx;
bool storage_job_post(void (*fn)(void *), void *ctx)
{
	if (job_hold && job_fn == NULL) {
		job_fn = fn;
		job_ctx = ctx;
		return true;
	}
	fn(ctx);
	return true;
}
static void job_release(void)
{
	job_hold = false;
	if (job_fn != NULL)
		job_fn(job_ctx);
	job_fn = NULL;
}

// --- the codeplug: a key-value area in RAM (the roster lives here, otar_net.c) and the traffic keys
#define KV_MAX 128
static struct { uint16_t key; uint16_t len; uint8_t v[352]; } kv[KV_MAX];	// 352: the owed list of zones (otar.md 47.4)
static int kv_n;
static uint8_t kv_ser;
static void pol_flags(uint8_t flags);	// the net's policy record with these rules (otar.md 58)
uint8_t codeplug_kv_serial(void) { return kv_ser; }
static int kv_walks;	// walks of the area begun (each reads it whole on a radio)
static long kv_reads;	// entries read from the area, each a flash read on a radio
void codeplug_kv_begin(codeplug_kv_cursor_t *c, uint16_t lo, uint16_t hi)
{
	kv_walks++;
	memset(c, 0, sizeof *c);
	c->lo = lo;
	c->hi = hi;
}
int codeplug_kv_next(codeplug_kv_cursor_t *c, uint16_t *key, void *buf, uint16_t max)
{
	while (c->at < kv_n) {
		int i = c->at++;
		kv_reads++;
		if (kv[i].key < c->lo || kv[i].key > c->hi)
			continue;
		*key = kv[i].key;
		if (buf != NULL)
			memcpy(buf, kv[i].v, kv[i].len < max ? kv[i].len : max);
		return kv[i].len;
	}
	return -1;
}
bool codeplug_kv_set(uint16_t key, const void *value, uint16_t len)
{
	kv_ser++;
	for (int i = 0; i < kv_n; i++)
		if (kv[i].key == key) {
			kv[i].len = len;
			memcpy(kv[i].v, value, len);
			return true;
		}
	if (kv_n >= KV_MAX || len > sizeof kv[0].v)
		return false;
	kv[kv_n].key = key;
	kv[kv_n].len = len;
	memcpy(kv[kv_n].v, value, len);
	kv_n++;
	return true;
}
// The contact list (otar.md 62): CT_MAX slots, 1-based; ct_writes counts the writes and deletes
#define CT_MAX 6
static struct { bool used; contact_t c; } ct[CT_MAX + 1];
static int ct_writes;
static bool ct_unread;	// the list can't be read
bool codeplug_contacts_each(codeplug_contact_fn fn, void *ctx)
{
	if (ct_unread)
		return false;
	for (uint16_t i = 1; i <= CT_MAX; i++)
		if (!fn(i, ct[i].used ? &ct[i].c : NULL, ctx))
			break;
	return true;
}
uint16_t codeplug_contact_find_index(uint32_t id, bool group, contact_t *out)
{
	for (uint16_t i = 1; i <= CT_MAX; i++)
		if (ct[i].used && ct[i].c.id == id && (ct[i].c.type != CONTACT_PRIVATE) == group) {
			if (out != NULL)
				*out = ct[i].c;
			return i;
		}
	return 0;
}
bool codeplug_set_contact(uint16_t index, const contact_t *c)
{
	if (index == 0 || index > CT_MAX)
		return false;
	ct_writes++;
	ct[index].used = true;
	ct[index].c = *c;
	return true;
}
bool codeplug_delete_contact(uint16_t index)
{
	if (index == 0 || index > CT_MAX)
		return false;
	ct_writes++;
	ct[index].used = false;
	return true;
}
static void ct_put(uint16_t i, const char *name, uint32_t id, uint8_t type)
{
	ct[i].used = true;
	memset(&ct[i].c, 0, sizeof ct[i].c);
	strcpy(ct[i].c.name, name);
	ct[i].c.id = id;
	ct[i].c.type = type;
}
static const char *ct_name(uint32_t id)
{
	uint16_t i = codeplug_contact_find_index(id, false, NULL);
	return i != 0 ? ct[i].c.name : NULL;
}
static int ct_count(void)
{
	int n = 0;
	for (int i = 1; i <= CT_MAX; i++)
		n += ct[i].used;
	return n;
}

static void pol_flags(uint8_t flags)
{
	otar_policy_t p;
	otar_policy_get(&p);
	p.flags = flags;
	CHECK(otar_policy_put(&p));
}
static bool kv_remove_fail;	// a remove that fails (a flash write refused)
bool codeplug_kv_remove(uint16_t key)
{
	if (kv_remove_fail)
		return false;
	kv_ser++;
	for (int i = 0; i < kv_n; i++)
		if (kv[i].key == key) {
			kv[i] = kv[--kv_n];
			return true;
		}
	return false;
}
// A batch, in order (the firmware's is one journaled rewrite; otar_roster_migrate's move)
bool codeplug_kv_write(const codeplug_kv_op_t *ops, uint8_t n)
{
	for (uint8_t i = 0; i < n; i++)
		if (!(ops[i].len == CODEPLUG_KV_REMOVE ? (codeplug_kv_remove(ops[i].key) || true) :
		      codeplug_kv_set(ops[i].key, ops[i].value, ops[i].len)))
			return false;
	return true;
}
static struct { bool used; uint8_t k[32]; } tek[256];
int codeplug_traffic_key(uint8_t system, uint8_t alg, uint16_t id, uint8_t *key, uint16_t cap)
{
	(void)system; (void)alg;
	if (id > 255 || !tek[id].used || cap < 32)
		return 0;
	memcpy(key, tek[id].k, 32);
	return 32;
}
bool codeplug_traffic_key_set(uint8_t system, uint8_t alg, uint16_t id, const uint8_t *key, uint8_t len)
{
	(void)system; (void)alg;
	if (id > 255 || len != 32)
		return false;
	tek[id].used = true;
	memcpy(tek[id].k, key, 32);
	return true;
}
static int out_n_now(void);
// The wipe (Clear all keys): counted, with how many messages had gone by then; the net and key pair go, as on the radio
// As ui_svc_zeroize.c: the wipe is a storage job, posted when it starts or, while the job slot is taken (wipe_busy), at
// a later look at its state (ui_svc_wipe_state)
static int wipes, wipe_out_n;
static int wipe_alls;		// a WIPE's wipe (keys and codeplug): counted apart from Clear all keys
static int wipe_kind;		// a wipe started and not run yet: 1 the keys, 2 all
static bool wipe_busy;		// the job slot holds another write
static void wipe_post(void)
{
	if (wipe_kind == 0 || wipe_busy)
		return;
	if (wipe_kind == 1)
		wipes++;
	else
		wipe_alls++;
	wipe_kind = 0;
	wipe_out_n = out_n_now();
	memset(&live.otar_net, 0, sizeof live.otar_net);
	live.otar_wipe_pend = 0;	// as zeroize_run
}
bool ui_svc_clear_keys_start(void)
{
	if (wipe_kind == 0)
		wipe_kind = 1;
	wipe_post();
	return true;
}
bool ui_svc_wipe_all_start(void)
{
	if (wipe_kind == 0)
		wipe_kind = 2;
	wipe_post();
	return true;
}
uint8_t ui_svc_wipe_state(uint8_t *failed)
{
	*failed = 0;
	wipe_post();
	return wipe_kind != 0 ? UI_WIPE_RUNNING : UI_WIPE_DONE;
}
static int noise_wants;
void ui_svc_noise_want(uint32_t ms) { (void)ms; noise_wants++; }
// The radio silence setting as the UI saves it (a net control's SILENCE): counted, and the flag the radio core sets
static int sil_sets;
bool ui_svc_setting_set(uint8_t id, int32_t value)
{
	if (id == UI_SET_SILENCE)
		sil_sets++;
	(void)value;
	return true;
}
void ui_svc_apply(uint8_t id, int32_t value) { (void)id; (void)value; }

// --- randomness: deterministic, always full (the engine's own key presses aren't what is tested here)
static uint8_t rnd_ctr;
static unsigned pool_bits = ENTROPY_FULL;	// what the pool holds (a test empties it)
unsigned entropy_bits(void) { return pool_bits; }
void entropy_take(uint8_t *out, size_t n) { for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(0xA5 ^ (rnd_ctr++ * 31u)); }
void entropy_stir(const void *d, size_t n, unsigned bits) { (void)d; (void)n; (void)bits; }

// --- the radio core: the engine's requests applied to a keyset state, as radio_aes.c does
static otar_keys_t keys;
static int req_time, req_now, req_drop_prev, req_forget;
static int req_gps_time;		// GPS-marked TIMEs taken (otar.md 47), the last one's time
static uint32_t req_gps_value;
static int drop_mode;		// DROP_NEXT: 0 made, 1 the next one lost, 2 held until drop_release, 3 never made
static int drop_asks;
static uint32_t drop_held = 0xFFFFu;
// The radio in an over: its requests are held, in the order asked, and made when the over ends (req_release), as
// radio_aes.c holds them (radio_aes_otar_defer)
static bool req_hold;
static struct { uint8_t op; uint32_t value; } req_held[8];
static int req_held_n;
// The radio task's own part between overs, for the tests that turn it on (radio_sim; as radio_aes.c's poll): a next
// keyset changed over by the clock, the previous keyset's overlap, and its key erased when the overlap ends (or is cut
// short by the next changeover, or by a restart). Off for the older tests, which change over and drop by hand
static bool radio_sim;
static bool sim_prev_live;	// the previous keyset is in its overlap
static uint32_t sim_prev_end;
// The last previous key whose overlap ended, and when. radio_aes.c erases it at once, as here; were it to erase it
// later (with the next key's store), it may still be there for up to PREV_LINGER_MS, which keys_exact allows
#define PREV_LINGER_MS	OTAR_OWED_MS
static bool sim_late;
static uint8_t sim_late_kid;
static uint32_t sim_late_at;
static void sim_drop_prev(void)
{
	uint8_t kids[OTAR_CKRS];
	sim_prev_live = false;
	uint8_t nk = otar_drop_prev(&keys, kids);
	for (uint8_t i = 0; i < nk; i++) {
		tek[kids[i]].used = false;
		sim_late = true;
		sim_late_kid = kids[i];
		sim_late_at = now_ms;
	}
}
static void sim_change_over(void)
{
	if (keys.flags & OTAR_F_PREV)
		sim_drop_prev();	// an older previous keyset: its overlap is cut short
	if (!otar_change_over(&keys))
		return;
	sim_prev_live = true;
	sim_prev_end = now_ms + OTAR_GRACE_MS;
}
static void sim_poll(void)
{
	if (!radio_sim || !otar_on(&keys))
		return;
	if (otar_due(&keys, true, 30u * 1440u + now_ms / 60000u))
		sim_change_over();
	else if ((sim_prev_live && (int32_t)(now_ms - sim_prev_end) >= 0) || (!sim_prev_live && (keys.flags & OTAR_F_PREV)))
		sim_drop_prev();	// the overlap is over, or the previous keyset was held from before a restart
}

static int reloads;
void radio_req_reload(void) { reloads++; }
// Remote listen (otar.md 55): the transmission a member makes
static bool ptt_down;
static uint32_t ptt_target;
static bool ptt_private;
void radio_req_ptt(bool down) { ptt_down = down; }
// The input task's PTT: held for max_ms, then released by itself
static uint32_t ptt_until;
input_inject_t input_inject_ptt(bool down, uint32_t max_ms)
{
	ptt_down = down;
	ptt_until = now_ms + max_ms;
	return INPUT_INJ_OK;
}
void radio_req_dmr_target(uint32_t id, bool private_call) { ptt_target = id; ptt_private = private_call; }
void radio_req_dmr_target_clear(void) { ptt_target = 0; ptt_private = false; }
static uint8_t net_slot_req = 0xFFu;	// the last RADIO_OTAR_NET_SLOT (otar.md 60)
void radio_req_otar(uint8_t op, uint32_t value)
{
	if (op == RADIO_OTAR_NET_SLOT) {
		net_slot_req = (uint8_t)value;
		return;
	}
	if (req_hold && op != RADIO_OTAR_TIME && op != RADIO_OTAR_GPS_TIME) {
		if (req_held_n < 8)
			req_held[req_held_n++] = (__typeof__(req_held[0])){ op, value };
		return;
	}
	switch (op) {
	case RADIO_OTAR_START: otar_start(&keys, 0, (uint8_t)value); break;
	case RADIO_OTAR_FORGET:
		// As radio_aes.c (otar.md 39): the keys go (radioCoreTest tests which), key updates off
		req_forget++;
		otar_stop(&keys);
		break;
	case RADIO_OTAR_NEXT_AT: {
		// As radio_aes.c (radio_sim): the next keyset's old key, named by no keyset now, is erased
		uint8_t old;
		bool replaced = radio_sim && otar_kid(&keys, OTAR_NEXT, 1, &old) && old != (uint8_t)value;
		(void)otar_set_next(&keys, 1, (uint8_t)value, value >> 8, (value >> 8) != 0);
		if (replaced)
			tek[old].used = false;
		break;
	}
	case RADIO_OTAR_NEXT_KS:
		// As radio_aes.c: only a number newer than the active one, round the ring (otar.md 36)
		// ... with the rank of the backup net control that sent the key, kept in the flags
		if ((keys.flags & OTAR_F_NEXT) && (value >> OTAR_NEXT_KS_BY_SHIFT) <= 7u &&
		    otar_ks_newer((uint16_t)value, keys.ks_active)) {
			keys.ks_next = (uint16_t)value;
			keys.flags = (uint8_t)((keys.flags & (uint8_t)~OTAR_F_BY_MASK) |
					       ((value >> OTAR_NEXT_KS_BY_SHIFT) << OTAR_F_BY_SHIFT));
		}
		break;
	case RADIO_OTAR_NOW:
		if (radio_sim)
			sim_change_over();
		else
			(void)otar_change_over(&keys);
		req_now++;
		break;
	case RADIO_OTAR_DROP_NEXT:
		drop_asks++;
		if (drop_mode == 1) {	// lost
			drop_mode = 0;
			break;
		}
		if (drop_mode == 2) {	// held: the radio task hasn't got to it yet (drop_release)
			drop_held = value;
			break;
		}
		if (drop_mode == 3)	// never made (the request keeps being lost)
			break;
		// As radio_aes.c: only the next keyset named, its key erased
		if ((keys.flags & OTAR_F_NEXT) && keys.kid_next[0] == (uint8_t)value) {
			otar_clear_next(&keys);
			tek[value & 0xFFu].used = false;
		}
		break;
	case RADIO_OTAR_TIME: req_time++; break;
	case RADIO_OTAR_GPS_TIME:
		req_gps_time++;
		req_gps_value = value;
		break;
	case RADIO_OTAR_RESET: {
		// As radio_aes.c: the keysets start again on the key ID at the keyset number, every other key erased; with
		// OTAR_RESET_KEEP_NEXT a next keyset above that number stays, and nothing goes back to a lower number
		static const uint8_t which[] = { OTAR_ACTIVE, OTAR_NEXT, OTAR_PREV };
		uint8_t old;
		const otar_keys_t was = keys;
		uint16_t ks = (uint16_t)(value >> 8);
		bool keep = false;
		if (value & OTAR_RESET_KEEP_NEXT) {
			if (otar_ks_newer(was.ks_active, ks))
				break;
			keep = (was.flags & OTAR_F_NEXT) && otar_ks_newer(was.ks_next, ks) && was.kid_next[0] != (uint8_t)value;
		}
		for (unsigned i = 0; i < sizeof which; i++)
			if (otar_kid(&keys, which[i], 1, &old) && old != (uint8_t)value && !(keep && old == was.kid_next[0]))
				tek[old].used = false;
		uint8_t sys = otar_system(&keys);
		otar_start(&keys, sys, (uint8_t)value);
		keys.ks_active = ks;
		if (keep) {
			(void)otar_set_next(&keys, 1, was.kid_next[0], was.changeover, (was.flags & OTAR_F_OWN_CLOCK) != 0);
			keys.ks_next = was.ks_next;
		}
		break;
	}
	case RADIO_OTAR_DROP_PREV: {
		// As radio_aes.c: the previous keyset ended now, its keys erased
		uint8_t kids[OTAR_CKRS];
		req_drop_prev++;
		sim_prev_live = false;
		uint8_t nk = otar_drop_prev(&keys, kids);
		for (uint8_t i = 0; i < nk; i++)
			tek[kids[i]].used = false;
		break;
	}
	default: break;
	}
}
static void req_release(void)
{
	req_hold = false;
	for (int i = 0; i < req_held_n; i++)
		radio_req_otar(req_held[i].op, req_held[i].value);
	req_held_n = 0;
}
static radio_view_t view;

// The codeplug's channels, for Move the net (otar.md 7.13): set by each test
#define CHANS_MAX 8
static channel_t chans[CHANS_MAX + 1];
static uint16_t chans_n;
uint16_t codeplug_channel_count(void) { return chans_n; }
bool codeplug_channel_used(uint16_t n) { return n >= 1 && n <= chans_n && chans[n].rx_hz != 0; }
bool codeplug_channel(uint16_t n, channel_t *out)
{
	if (!codeplug_channel_used(n))
		return false;
	*out = chans[n];
	return true;
}
// A DMR channel, number chans_n + 1; aes: an AES channel on system sys with key reference 1
static uint16_t chan_add(const char *name, uint32_t rx, uint32_t tx, uint8_t cc, uint8_t ts, bool aes, uint8_t sys)
{
	channel_t *c = &chans[++chans_n];
	memset(c, 0, sizeof *c);
	snprintf(c->name, sizeof c->name, "%s", name);
	c->mode = RADIO_MODE_DMR;
	c->rx_hz = rx;
	c->tx_hz = tx;
	c->color_code = cc;
	c->timeslot = ts;
	c->kind = aes ? CODEPLUG_KIND_DMR_AES : CODEPLUG_KIND_NONE;
	c->system = aes ? sys : 0xFFu;
	c->aes_ref = aes ? 1u : 0u;
	return chans_n;
}
// A member joining with nowhere to keep the net's key (manage_joined): the system Generate a key makes, and channels
// saved after the test's own
static uint8_t sys_make = 2;	// the system made (CODEPLUG_SYSTEM_NONE: none could be)
static int sys_makes;
uint8_t ui_svc_aes_system_make(void)
{
	sys_makes++;
	return sys_make;
}
uint16_t codeplug_free_channel(void)
{
	for (uint16_t n = 1; n <= CHANS_MAX; n++)
		if (chans[n].rx_hz == 0)
			return n;
	return 0;
}
bool codeplug_set_channel(uint16_t n, const channel_t *c)
{
	if (n < 1 || n > CHANS_MAX)
		return false;
	chans[n] = *c;
	if (n > chans_n)
		chans_n = n;
	return true;
}
// The zone in use (index 0), for a channel a MOVE makes (otar.md 7.13); zone_on false: the virtual zone only
static zone_t zone0;
static bool zone_on;
bool codeplug_zones_stored(void) { return zone_on; }
bool codeplug_zone(uint16_t i, zone_t *out)
{
	if (!zone_on || i != 0)
		return false;
	*out = zone0;
	return true;
}
bool codeplug_set_zone(uint16_t i, const zone_t *z)
{
	if (i != 0)
		return false;
	zone0 = *z;
	return true;
}
uint16_t codeplug_zone_capacity(void) { return 4; }
// The UI's events: the last one and how many
static ui_event_t ev_last;
static int ev_n;
bool ui_notify(const ui_event_t *ev)
{
	ev_last = *ev;
	ev_n++;
	return true;
}
static bool no_clock;		// the radio has no clock yet (after a restart, before a GPS fix)
static bool clock_rtc;		// the clock is the real-time clock's (key check-in, otar.md 44), not GPS
static int32_t clock_ahead_min;	// the radio's clock is this many minutes ahead of the real time (set by hand, wrong)
static uint16_t next_heard_n;	// calls heard under the next keyset's key
static bool view_prev;		// the view shows the previous keyset (its overlap runs)
static const radio_view_t *v_now(void)
{
	memset(&view.otar, 0, sizeof view.otar);
	live.otar = keys;	// the radio task writes its keysets back to the settings at every change (radio_aes.c)
	if (auto_save)
		saved.otar = keys;
	view.otar.has_prev = (view_prev || sim_prev_live) && otar_kid(&keys, OTAR_PREV, 1, &view.otar.prev_kid);
	view.otar.next_heard = next_heard_n;
	view.otar.by_clock = (keys.flags & OTAR_F_OWN_CLOCK) != 0;
	view.dmr.own_id = ENGINE_ID;
	view.otar.on = otar_on(&keys);
	view.otar.system = 0;
	view.otar.keyset = keys.ks_active;
	view.otar.has_kid = otar_kid(&keys, OTAR_ACTIVE, 1, &view.otar.kid);
	view.otar.has_next = otar_kid(&keys, OTAR_NEXT, 1, &view.otar.next_kid);
	view.otar.next_keyset = keys.ks_next;
	view.otar.changeover = keys.changeover;
	view.otar.clock_ok = !no_clock;
	view.otar.now_min = no_clock ? 0u : (uint32_t)((int32_t)(30u * 1440u + now_ms / 60000u) + clock_ahead_min);
	view.otar.clock_src = no_clock ? 0u : clock_rtc ? UTC_SRC_RTC : utc_src;
	return &view;
}

// --- radio silence, and where the radio is (the position service: fake_fix, or none)
#if CONFIG_RADIO_SILENCE
volatile bool radio_silence_flag;
#endif
static bool fake_fix;
static int32_t fake_lat, fake_lon, fake_alt;
static uint32_t fake_ms;
#if CONFIG_POSITION
static uint8_t fake_position(position_fix_t *out)
{
	memset(out, 0, sizeof *out);
	if (!fake_fix)
		return POSITION_SRC_NONE;
	out->lat = fake_lat;
	out->lon = fake_lon;
	out->alt_m = fake_alt;
	out->ms = fake_ms;
	return POSITION_SRC_GPS;
}
uint8_t position_report(position_fix_t *out, uint32_t *err_m, uint32_t now) { (void)now; *err_m = 5; return fake_position(out); }
uint8_t position_fix(position_fix_t *out, uint32_t now) { (void)now; return fake_position(out); }
#endif
// From here to there: 1 m per 100 units (1e-5 degree) of latitude, the bearing north or south (enough to see it carried)
void dmr_gps_range(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, uint32_t *meters, uint16_t *bearing)
{
	(void)lon1; (void)lon2;
	int32_t d = lat2 - lat1;
	*meters = (uint32_t)(d < 0 ? -d : d) / 100u;
	*bearing = d < 0 ? 180u : 0u;
}

// --- the transport
typedef struct { uint32_t src, dst; bool group; int len; uint8_t m[OTAR_MSG_MAX]; uint32_t at; } pkt_t;
static pkt_t inbox[8], outbox[16];
static int in_n, out_n;
void otar_svc_open(bool open) { (void)open; }
bool otar_send(uint32_t dst, bool group, const uint8_t *msg, int len)
{
	if (out_n < 16) {
		outbox[out_n] = (pkt_t){ ENGINE_ID, dst, group, len, { 0 }, 0 };
		memcpy(outbox[out_n].m, msg, (size_t)len);
		outbox[out_n].at = now_ms;
		out_n++;
	}
	return true;
}
// The messages sent but SAYHELLO, the ask of a net control waiting for a clock (43.3); and those
static int not_sayhello(void)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += outbox[i].m[2] != OTAR_SAYHELLO;
	return k;
}
static int sayhellos_to(uint32_t id)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += outbox[i].m[2] == OTAR_SAYHELLO && outbox[i].dst == id && !outbox[i].group;
	return k;
}
static otar_send_state_t send_state = OTAR_SEND_SENT;	// what the transport says of the last message
otar_send_state_t otar_send_state(void) { return send_state; }
void otar_note_ack(otar_ack_note_t what, uint8_t result) { (void)what; (void)result; }
void otar_note_dbg(unsigned slot, uint8_t v) { (void)slot; (void)v; }
static int out_n_now(void) { return out_n; }
int otar_take(uint8_t out[OTAR_MSG_MAX], uint32_t *src, uint32_t *dst, bool *group)
{
	if (in_n == 0)
		return 0;
	pkt_t p = inbox[0];
	memmove(&inbox[0], &inbox[1], sizeof inbox[0] * (size_t)(--in_n));
	memcpy(out, p.m, (size_t)p.len);
	*src = p.src;
	*dst = p.dst;
	*group = p.group;
	return p.len;
}
static void deliver(uint32_t src, uint32_t dst, bool group, const uint8_t *m, int len)
{
	inbox[in_n] = (pkt_t){ src, dst, group, len, { 0 }, 0 };
	memcpy(inbox[in_n].m, m, (size_t)len);
	in_n++;
}

// The wait before a HELLO the engine sends by itself (the engine's hello_jit, otar.md 32): a slot of 2 s picked by its
// DMR ID among as many slots as the roster has entries, at most 30
static uint32_t jit_of(uint32_t id, unsigned roster)
{
	unsigned slots = roster > 30u ? 30u : roster;
	return slots < 2u ? 0u : ((id * 2654435761u) >> 16) % slots * 2000u;
}
static uint32_t jit(unsigned roster) { return jit_of(ENGINE_ID, roster); }

// Run the engine for ms, a tick every 100 ms
static void run(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 100) {
		now_ms += 100;
		(void)ui_svc_net_tick(v_now(), now_ms);
	}
}

// --- the test's radio
static uint8_t peer_priv[32], peer_pub[32], eng_pub[32];
static uint8_t ukek[32], kmac[32];	// the pair's, worked out by the test
static uint32_t peer_msgnum = 100;
// The test's radio's clock, as its HELLO says it: GPS or the net's unless a test sets it by hand (peer_hand_clock) or
// sets the HELLO's clock flags itself. A HELLO without OTAR_HELLO_CLOCK gets a GPS net control's TIME (otar.md 47)
static bool peer_hand_clock;

static void roster_add(uint32_t id, uint8_t rank, const uint8_t pub[32])
{
	otar_member_t m;
	memset(&m, 0, sizeof m);
	m.id = id;
	m.rank = rank;
	memcpy(m.pub, pub, 32);
	CHECK(otar_roster_put(&m));
}

// The engine's settings: in net NET_ID with rank, its key pair from priv
static void setup(uint8_t rank)
{
	x25519_ws_t ws;
	live.otar_net.flags = 0;	// out of the net first: the engine starts again when it is back in
	run(200);
	uint32_t msgnum = live.otar_msgnum;
	memset(&live, 0, sizeof live);
	live.otar_msgnum = msgnum;
	for (int i = 0; i < 32; i++) {
		live.otar_net.priv[i] = (uint8_t)(i * 7 + 1);
		peer_priv[i] = (uint8_t)(i * 13 + 5);
	}
	x25519_public(eng_pub, live.otar_net.priv, &ws);
	x25519_public(peer_pub, peer_priv, &ws);
	live.otar_net.net_id = NET_ID;
	live.otar_net.rank = rank;
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	kv_n = 0;
	kv_ser++;	// a new codeplug: what the engine read of the last one is read again
	in_n = 0;
	CHECK(otar_pair_keys(peer_priv, eng_pub, NET_ID, PEER_ID, ENGINE_ID, ukek, kmac, &ws));
}

// A message from the test's radio to the engine, built under the pair's keys
static int build(uint8_t type, otar_msg_t *m, uint8_t *out)
{
	otar_addr_t a = { PEER_ID, ENGINE_ID };
	m->net_id = NET_ID;
	if (m->msgnum == 0)
		m->msgnum = ++peer_msgnum;
	if (type == OTAR_HELLO && !peer_hand_clock && !(m->flags & (OTAR_HELLO_NO_CLOCK | OTAR_HELLO_KCV | OTAR_HELLO_CLOCK)))
		m->flags |= OTAR_HELLO_CLOCK;
	switch (type) {
	case OTAR_REKEY: return otar_rekey_build(out, &a, ukek, kmac, m);
	case OTAR_ACK: return otar_ack_build(out, &a, kmac, m);
	case OTAR_HELLO: return otar_hello_build(out, &a, kmac, m);
	case OTAR_ROSTER: return otar_roster_build(out, &a, kmac, m);
	case OTAR_TIME: return otar_time_build(out, &a, kmac, m);
	case OTAR_ZEROIZE: return otar_zeroize_build(out, &a, kmac, m);
	case OTAR_INVENTORY: return otar_inventory_build(out, &a, kmac, m);
	case OTAR_LOCATE: return otar_locate_build(out, &a, kmac, m);
	case OTAR_POSITION: return otar_position_build(out, &a, kmac, m);
	case OTAR_NETCHAN: return otar_netchan_build(out, &a, kmac, m);
	case OTAR_MOVE: return otar_move_build(out, &a, kmac, m);
	case OTAR_WITHDRAW: return otar_withdraw_build(out, &a, kmac, m);
	case OTAR_WIPE: return otar_wipe_build(out, &a, kmac, m);
	case OTAR_KILL: return otar_kill_build(out, &a, kmac, m);
	case OTAR_SILENCE: return otar_silence_build(out, &a, kmac, m);
	case OTAR_SAYHELLO: return otar_sayhello_build(out, &a, kmac, m);
	case OTAR_LEFT: return otar_left_build(out, &a, kmac, m);
	case OTAR_CONSENT: return otar_consent_build(out, &a, kmac, m);
	case OTAR_TRACK: return otar_track_build(out, &a, kmac, m);
	case OTAR_FENCE: return otar_fence_build(out, &a, kmac, m);
	case OTAR_EMERGENCY: return otar_emergency_build(out, &a, kmac, m);
	case OTAR_LISTEN: return otar_listen_build(out, &a, kmac, m);
	case OTAR_KEYPAIR: return otar_keypair_build(out, &a, kmac, m);
	case OTAR_STATUS_Q: return otar_status_q_build(out, &a, kmac, m);
	case OTAR_STATUS: return otar_status_build(out, &a, kmac, m);
	case OTAR_POLICY: return otar_policy_build(out, &a, kmac, m);
	default: return 0;
	}
}

// The engine's last message to the test's radio, opened; false when there is none
static bool last_out(otar_msg_t *m)
{
	if (out_n == 0)
		return false;
	pkt_t *p = &outbox[out_n - 1];
	otar_addr_t a = { ENGINE_ID, p->dst };
	return p->dst == PEER_ID && otar_open(p->m, p->len, &a, ukek, kmac, m);
}

static void rekey_msg(otar_msg_t *m, uint32_t keyset, uint8_t kid, uint8_t fill, uint8_t flags)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	m->keyset = keyset;
	m->ckr = 1;
	m->kid = kid;
	m->flags = flags;
	memset(m->tek, fill, 32);
}

static void kcv_of(uint8_t fill, uint8_t out[3])
{
	uint8_t k[32];
	memset(k, fill, 32);
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, k, 32, out));
}

// ===================== GPS net time (otar.md 47): the engine a member, the test its net control
// An older net control's TIME, 22 octets without the flags: made from a new one (its body is CTR, so the time's 4
// octets are the same), the MAC made again over the shorter message
static int time_v1(uint8_t *buf, const otar_msg_t *m)
{
	otar_msg_t c = *m;
	c.flags = 0;
	(void)build(OTAR_TIME, &c, buf);
	uint8_t mb[6 + OTAR_TIME_V1_LEN], tag[OTAR_CMAC_LEN];
	const uint32_t ad[2] = { PEER_ID, ENGINE_ID };
	for (int i = 0; i < 2; i++) {
		mb[i * 3] = (uint8_t)(ad[i] >> 16);
		mb[i * 3 + 1] = (uint8_t)(ad[i] >> 8);
		mb[i * 3 + 2] = (uint8_t)ad[i];
	}
	memcpy(&mb[6], buf, OTAR_HDR + 4u);
	otar_cmac(kmac, mb, 6u + OTAR_HDR + 4u, tag);
	memcpy(&buf[OTAR_HDR + 4u], tag, OTAR_MAC);
	return (int)OTAR_TIME_V1_LEN;
}

static void test_gps_time_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX], replay[OTAR_MSG_MAX];
	otar_msg_t m;
	int g0 = req_gps_time, t0 = req_time;
	// Marked from GPS: handed to the radio task as GPS time, which takes it over any clock but its own GPS
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.time_s = 30u * 86400u + 7u;
	m.flags = OTAR_TIME_GPS;
	int n = build(OTAR_TIME, &m, buf);
	CHECK(n == (int)OTAR_TIME_LEN);
	memcpy(replay, buf, (size_t)n);
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(500);
	CHECK(req_gps_time == g0 + 1 && req_time == t0 && req_gps_value == (uint32_t)(OTAR_EPOCH_UNIX + 30 * 86400 + 7));
	// ... played back: not taken (its message number isn't fresh)
	deliver(PEER_ID, ENGINE_ID, false, replay, n);
	run(500);
	CHECK(req_gps_time == g0 + 1);
	// Not marked, in either length: the old TIME, kept only without another clock (7.4)
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.time_s = 30u * 86400u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TIME, &m, buf));
	run(500);
	CHECK(req_gps_time == g0 + 1 && req_time == t0 + 1);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.time_s = 30u * 86400u;
	m.msgnum = ++peer_msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, time_v1(buf, &m));
	run(500);
	CHECK(req_gps_time == g0 + 1 && req_time == t0 + 2);
	// From a radio the roster has as a member, or a revoked net control: never taken
	otar_member_t e;
	CHECK(otar_roster_find(PEER_ID, &e));
	e.rank = 0;
	CHECK(otar_roster_put(&e));
	memset(&m, 0, sizeof m);
	m.time_s = 30u * 86400u;
	m.flags = OTAR_TIME_GPS;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TIME, &m, buf));
	run(500);
	e.rank = 1;
	e.flags = OTAR_M_REVOKED;
	CHECK(otar_roster_put(&e));
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.time_s = 30u * 86400u;
	m.flags = OTAR_TIME_GPS;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TIME, &m, buf));
	run(500);
	CHECK(req_gps_time == g0 + 1 && req_time == t0 + 2);
}

// ===================== the engine as a member, the test as its net control (rank 1)
static void test_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;		// the net is on keyset 4
	out_n = 0;
	run(25000);			// HELLO after 20 s
	otar_msg_t r;
	CHECK(out_n == 1 && outbox[0].dst == PEER_ID && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 4);
	// It names its active key, not only the number: the key's check value, where no next keyset's number is in the
	// way, and that its clock is the GPS's (otar.md 38), its own (48.1)
	uint8_t kcv4[3];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[77].k, 32, kcv4));
	CHECK(r.flags == (OTAR_HELLO_KCV | OTAR_HELLO_CLOCK | OTAR_HELLO_GPS | OTAR_HELLO_DSLOT) && memcmp(r.kcv, kcv4, 3) == 0 &&
	      r.next_keyset == 0);

	// A REKEY to keyset 5: stored under the net's number 5, ACKed with its check value
	uint8_t buf[OTAR_MSG_MAX], kcv5[3];
	otar_msg_t m;
	rekey_msg(&m, 5, 78, 0x55, 0);
	int n = build(OTAR_REKEY, &m, buf);
	uint8_t replay[OTAR_MSG_MAX];
	memcpy(replay, buf, (size_t)n);
	int replay_n = n;
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	out_n = 0;
	run(1000);
	kcv_of(0x55, kcv5);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && memcmp(r.kcv, kcv5, 3) == 0);
	CHECK(keys.ks_next == 5 && keys.kid_next[0] == 78);

	// The same message again, recorded and played back: never ACKed (otar.md 23.1); once, the "old message number"
	// answer with the last number taken (7.6), then nothing
	uint32_t first_num = m.msgnum;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, replay, replay_n);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_MSGNUM && r.keyset == first_num &&
	      r.echo == first_num && r.ckr == 0);
	deliver(PEER_ID, ENGINE_ID, false, replay, replay_n);
	run(1000);
	CHECK(out_n == 1);

	// A net control's retry (a new message number): HELD; the same keyset and key ID with another key, from the
	// authority: its key replaces the one held (10; another net control's is refused, test_two_runs)
	rekey_msg(&m, 5, 78, 0x55, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD);
	rekey_msg(&m, 5, 78, 0x66, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.kid_next[0] == 78 && keys.ks_next == 5 && tek[78].k[0] == 0x66);

	// Back to an older keyset: refused as old, nothing changed (7.1)
	rekey_msg(&m, 3, 79, 0x44, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 4 && keys.kid_active[0] == 77);

	// The net's active key flagged now (a member behind): stored, made next under keyset 6, changed over at once
	int now_before = req_now;
	rekey_msg(&m, 6, 80, 0x60, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && req_now == now_before + 1);
	CHECK(keys.ks_active == 6 && keys.kid_active[0] == 80);

	// TIME under the pair's keys: taken. TIME under a key from the traffic key (any holder of it): ignored (7.4)
	int t0 = req_time;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.time_s = 30u * 86400u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TIME, &m, buf));
	run(500);
	CHECK(req_time == t0 + 1);
	uint8_t gk[32];
	otar_group_mac_key(tek[80].k, "time", gk);
	otar_addr_t ga = { PEER_ID, 42001 };
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.rank = 1;
	m.msgnum = 0xFFFFFFF0u;	// the attack: the highest numbers, to lock the net control out
	m.time_s = 1;
	n = otar_time_build(buf, &ga, gk, &m);
	deliver(PEER_ID, 42001, true, buf, n);
	run(500);
	CHECK(req_time == t0 + 1);
	// ... and the net control's next REKEY still goes through
	rekey_msg(&m, 7, 81, 0x71, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && r.echo == m.msgnum);

	// The net changed over by hand while this radio was off: the catch-up names keyset 7, which it holds as next.
	// HELD, and it changes over (9)
	now_before = req_now;
	rekey_msg(&m, 7, 81, 0x71, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && req_now == now_before + 1 && keys.ks_active == 7);

	// Too far ahead (one sender parking the net on a number nobody reaches), or a key ID in use: refused (7.1)
	rekey_msg(&m, 7 + 9, 90, 0x90, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && keys.ks_active == 7);
	rekey_msg(&m, 8, 81, 0x82, 0);		// 81 is the active key's ID
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && tek[81].k[0] == 0x71);
	// The authority's catch-up, flagged now, however far ahead: the net's own number (a radio off through many
	// rekeys, or cleared and joined again; found on air at keyset 1 against the net's 12)
	now_before = req_now;
	rekey_msg(&m, 7 + 9, 90, 0x90, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && req_now == now_before + 1 && keys.ks_active == 16);
	CHECK(tek[90].used && tek[90].k[0] == 0x90);
	// Never past 65535, flagged now or not
	rekey_msg(&m, 0x10000u, 91, 0x91, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && keys.ks_active == 16);
}

// ===================== ranks in ROSTER (otar.md 10): the test is net control 2
static void test_ranks(void)
{
	setup(0);
	x25519_ws_t ws;
	uint8_t nc1_pub[32], nc1_priv[32];
	memset(nc1_priv, 0x21, 32);
	x25519_public(nc1_pub, nc1_priv, &ws);
	roster_add(OTHER_NC, 1, nc1_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint8_t xpub[32];
	memset(xpub, 0x31, 32);
	roster_add(4688888u, 0, xpub);
	roster_add(4688889u, 0, xpub);
	otar_start(&keys, 0, 77);
	out_n = 0;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;
	// HELLO went to the best-ranked net control (NC 1), not the first on the roster
	CHECK(out_n >= 1 && outbox[0].dst == OTHER_NC);

	// NC 2 making itself NC 1: refused
	memset(&e, 0, sizeof e);
	e.id = PEER_ID;
	e.rank = 1;
	memcpy(e.pub, peer_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED);
	CHECK(otar_roster_find(PEER_ID, &e) && e.rank == 2);

	// NC 2 adding a new NC 1: refused
	memset(&e, 0, sizeof e);
	e.id = 4699999u;
	e.rank = 1;
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && !otar_roster_find(4699999u, &e));

	// Each rule on its own (the cases above trip two at once). NC 2 changing its own entry, rank kept (a new public
	// key): refused. ("Not above its sender" is never alone: anything it refuses, the other two refuse too)
	memset(&e, 0, sizeof e);
	e.id = PEER_ID;
	e.rank = 2;
	memset(e.pub, 0x77, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && otar_roster_find(PEER_ID, &e) && e.pub[0] == peer_pub[0]);
	// NC 2 giving a member rank 3 (not above its own): refused, only NC 1 gives ranks
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.rank = 3;
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && otar_roster_find(ENGINE_ID, &e) && e.rank == 0);

	// NC 2 adding a member, or changing a member's public key: refused, only the authority (NC 1) does (10)
	memset(&e, 0, sizeof e);
	e.id = 4677777u;
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && !otar_roster_find(4677777u, &e));
	memset(&e, 0, sizeof e);
	e.id = 4688888u;
	memset(e.pub, 0x99, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && otar_roster_find(4688888u, &e) && e.pub[0] == 0x31);

	// NC 2 revoking a member: taken. Un-revoking it again: refused, by anyone (10)
	memset(&e, 0, sizeof e);
	e.id = 4688888u;
	e.flags = OTAR_M_REVOKED;
	memcpy(e.pub, xpub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && r.echo == m.msgnum && otar_roster_find(4688888u, &e) &&
	      (e.flags & OTAR_M_REVOKED));
	e.flags = 0;
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && otar_roster_find(4688888u, &e) && (e.flags & OTAR_M_REVOKED));

	// NC 2's counter: a message with one of its old numbers isn't taken, answered only "old message number" with the
	// last number taken; a fresh one is taken
	uint32_t keep = peer_msgnum;
	peer_msgnum = 10;
	memset(&e, 0, sizeof e);
	e.id = 4688889u;
	e.flags = OTAR_M_REVOKED;
	memcpy(e.pub, xpub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(out_n == before + 1 && last_out(&r) && r.result == OTAR_ACK_MSGNUM && r.keyset == keep && r.echo == 11);
	CHECK(otar_roster_find(4688889u, &e) && !(e.flags & OTAR_M_REVOKED));
	peer_msgnum = keep;
	e.flags = OTAR_M_REVOKED;
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && r.echo == m.msgnum);
}

// ===================== the engine as net control 1, the test a member
static void test_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	out_n = 0;
	run(3000);

	// A member's HELLO from keyset 3: the net's active key back, flagged now (catch-up)
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	memset(&m, 0, sizeof m);
	m.keyset = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 4 && r.kid == 77 && (r.flags & OTAR_RK_NOW));
	// The same HELLO played back a minute later: no second REKEY
	int hn = build(OTAR_HELLO, &m, buf);	// m.msgnum kept: the same message again
	run(60000);
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, hn);
	run(1000);
	CHECK(out_n == before);

	// Rekey by hand: the REKEY to the member, then an ACK with another key's check value doesn't count
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5);
	uint8_t right[3], wrong[3];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, r.tek, 32, right));
	kcv_of(0x99, wrong);
	memset(&m, 0, sizeof m);
	m.keyset = 5;
	m.ckr = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;		// answers that REKEY
	memcpy(m.kcv, wrong, 3);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	uint32_t id;
	uint8_t state, tries;
	// It answered: "refused", not "no answer"
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && id == PEER_ID && state == UI_RK_REFUSED);
	// The retry, then the right check value at once: OK
	int sent = out_n;
	for (int i = 0; i < 400 && out_n == sent; i++)
		run(1000);
	CHECK(out_n > sent && last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5);
	uint32_t first = r.msgnum;
	// An ACK echoing an older REKEY (a recording of the first try's answer): doesn't count (7.2)
	memset(&m, 0, sizeof m);
	m.keyset = 5;
	m.ckr = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = first - 1u;
	memcpy(m.kcv, right, 3);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(300);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && state == UI_RK_SENT);
	memset(&m, 0, sizeof m);
	m.keyset = 5;
	m.ckr = 1;
	m.result = OTAR_ACK_STORED;
	m.echo = first;
	memcpy(m.kcv, right, 3);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && state == UI_RK_OK);
}

// ===================== message numbers: nothing goes until a reservation is in the flash (7.6)
// Run first: the engine's message numbers start from the settings once, as at power-on
static void test_msgnum(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	live.otar_msgnum = 1000;	// a reservation up to 1000 saved before the power went
	saved = live;
	auto_save = false;		// the next one doesn't reach the flash
	out_n = 0;
	run(25000);
	CHECK(out_n == 0);		// no HELLO: the reservation isn't saved
	// A REKEY now: stored, but its ACK would carry message number 0 (a counter block two messages could share). Not
	// sent; the net control's retry gets it once a reservation is saved
	otar_msg_t rq;
	uint8_t rbuf[OTAR_MSG_MAX];
	rekey_msg(&rq, 2, 50, 0x50, 0);
	deliver(PEER_ID, ENGINE_ID, false, rbuf, build(OTAR_REKEY, &rq, rbuf));
	run(1000);
	CHECK(out_n == 0);
	auto_save = true;
	saved = live;
	run(1000);
	otar_msg_t r;
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.msgnum > 1000);
}

// A new or sanitized radio joins on a plain DMR channel or the VFO (found on air 2026-11-29: a radio sanitized over the
// air joined again in a car on the VFO and had nowhere to keep the net's key). It saves an AES channel "NET 0E95"-style on
// the same frequencies, color code and timeslot, on key ID OTAR_CKRS (the net's CKR 1), leaves the channel it joined on
// as it was, goes there (the UI event), and starts key updates on it once it is there
static void test_join_plain_makes_net_channel(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_stop(&keys);
	memset(chans, 0, sizeof chans);
	chans_n = 0;
	uint16_t rpt = chan_add("Repeater", 451650000u, 456650000u, 1, 1, false, 0);
	channel_t was = chans[rpt];
	sys_make = 2;
	sys_makes = 0;
	memset(&view.ch, 0, sizeof view.ch);
	view.vfo = false;
	view.channel_number = rpt;
	view.ch = chans[rpt];
	int ev0 = ev_n;
	ui_svc_net_joined();
	run(1000);
	CHECK(sys_makes == 1 && chans_n == 2 && !otar_on(&keys));
	const channel_t *nc = &chans[2];
	CHECK(nc->kind == CODEPLUG_KIND_DMR_AES && nc->system == 2 && otar_ckr(nc->aes_ref) == 1u &&
	      nc->aes_ref == OTAR_CKRS + 1u && nc->rx_hz == 451650000u && nc->tx_hz == 456650000u &&
	      nc->color_code == 1 && nc->timeslot == 1 && strcmp(nc->name, "NET 8B16") == 0);
	CHECK(memcmp(&chans[rpt], &was, sizeof was) == 0);	// the channel it joined on: as it was
	CHECK(ev_n == ev0 + 1 && ev_last.kind == UI_EV_NET_CHAN_MADE && ev_last.ok && ev_last.index == 2);
	// Said once while the radio goes there; not there 3 s on (the radio drops a channel change while it transmits):
	// asked to tune again, not said again (id 1)
	run(2000);
	CHECK(ev_n == ev0 + 1 && sys_makes == 1);
	run(1500);
	CHECK(ev_n == ev0 + 2 && ev_last.kind == UI_EV_NET_CHAN_MADE && ev_last.id == 1 && ev_last.index == 2);
	// There: key updates start on its key ID, and HELLO asks the net control for the net's key; no more asking
	view.channel_number = 2;
	view.ch = chans[2];
	out_n = 0;
	int ev_there = ev_n;
	run(25000);
	CHECK(ev_n == ev_there);
	CHECK(otar_on(&keys) && keys.kid_active[0] == OTAR_CKRS);
	otar_msg_t r;
	CHECK(out_n >= 1 && outbox[0].dst == PEER_ID && last_out(&r) && r.type == OTAR_HELLO);

	// On the VFO: the same from its settings, the name taken from the net's number
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_stop(&keys);
	memset(chans, 0, sizeof chans);
	chans_n = 0;
	memset(&view.ch, 0, sizeof view.ch);
	view.vfo = true;
	view.channel_number = 0;
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.rx_hz = 451650000u;
	view.ch.tx_hz = 456650000u;
	view.ch.color_code = 3;
	view.ch.timeslot = 2;
	ev0 = ev_n;
	ui_svc_net_joined();
	run(1000);
	char want[9];
	snprintf(want, sizeof want, "NET %04X", (unsigned)NET_ID);
	CHECK(chans_n == 1 && chans[1].kind == CODEPLUG_KIND_DMR_AES && chans[1].rx_hz == 451650000u &&
	      chans[1].color_code == 3 && chans[1].timeslot == 2 && strcmp(chans[1].name, want) == 0);
	CHECK(ev_n == ev0 + 1 && ev_last.kind == UI_EV_NET_CHAN_MADE && ev_last.ok && ev_last.index == 1);
	// Never tuned there (in no zone, or the user went elsewhere): given up after a while, key updates off
	run(35000);
	CHECK(!otar_on(&keys));
	view.vfo = false;
	view.channel_number = 1;
	view.ch = chans[1];
	run(2000);
	// ... but once the radio is on that net channel, key updates start there all the same (the review's 5: in no
	// zone then, or the user in a menu, they used to stay off for good)
	CHECK(otar_on(&keys) && keys.kid_active[0] == OTAR_CKRS);
	// Joined again on the VFO: the net channel saved before is gone to again, not saved twice (the review's 6)
	otar_stop(&keys);
	view.vfo = true;
	view.channel_number = 0;
	view.ch = chans[1];
	view.ch.kind = CODEPLUG_KIND_NONE;
	ev0 = ev_n;
	ui_svc_net_joined();
	run(1000);
	CHECK(chans_n == 1 && ev_n == ev0 + 1 && ev_last.kind == UI_EV_NET_CHAN_MADE && ev_last.ok && ev_last.index == 1);

	// No system number free: nothing saved, said once, the radio stays unmanaged
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_stop(&keys);
	memset(chans, 0, sizeof chans);
	chans_n = 0;
	rpt = chan_add("Repeater", 451650000u, 456650000u, 1, 1, false, 0);
	view.vfo = false;
	view.channel_number = rpt;
	view.ch = chans[rpt];
	sys_make = CODEPLUG_SYSTEM_NONE;
	ev0 = ev_n;
	ui_svc_net_joined();
	run(35000);
	CHECK(chans_n == 1 && ev_n == ev0 + 1 && ev_last.kind == UI_EV_NET_CHAN_MADE && !ev_last.ok && !otar_on(&keys));
	// "No room", then a channel freed and joined again at once: saved now, not skipped as the last join's (the
	// review's 1: the state left from that join made this one give up without a word)
	ev0 = ev_n;
	ui_svc_net_joined();
	run(2000);
	CHECK(chans_n == 1 && ev_n == ev0 + 1 && !ev_last.ok);	// still no system: said again
	sys_make = 2;
	ev0 = ev_n;
	ui_svc_net_joined();
	run(1000);
	CHECK(chans_n == 2 && ev_n == ev0 + 1 && ev_last.ok && ev_last.index == 2);
	sys_make = 2;
	memset(&view.ch, 0, sizeof view.ch);
	view.channel_number = 0;
	memset(chans, 0, sizeof chans);
	chans_n = 0;
}

// A radio whose keys were all cleared joins on its AES channel: it manages the channel's keys though it holds none,
// and says HELLO, so the net control sends it the active key (found on air: it stayed unmanaged and never caught up)
static void test_join_without_key(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_stop(&keys);
	memset(tek, 0, sizeof tek);
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.aes_ref = 78;
	CHECK(live.otar_wipe == 0);
	ui_svc_net_joined();
	// Remote wipe on in a net (otar.md 7.5), whatever the radio had
	CHECK(live.otar_wipe == 1 && saved.otar_wipe == 1);
	out_n = 0;
	run(25000);
	CHECK(otar_on(&keys));
	otar_msg_t r;
	CHECK(out_n >= 1 && outbox[0].dst == PEER_ID && last_out(&r) && r.type == OTAR_HELLO);

	// A radio that manages keys already (left the net and joins again) keeps its keysets: not back to keyset 1
	keys.ks_active = 12;
	keys.kid_active[0] = 89;
	ui_svc_net_joined();
	run(1000);
	CHECK(otar_on(&keys) && keys.ks_active == 12 && keys.kid_active[0] == 89);
	memset(&view.ch, 0, sizeof view.ch);
}

// The engine's message i to the test's radio, opened
static bool out_open(int i, otar_msg_t *m)
{
	if (i < 0 || i >= out_n)
		return false;
	otar_addr_t a = { ENGINE_ID, outbox[i].dst };
	return outbox[i].dst == PEER_ID && otar_open(outbox[i].m, outbox[i].len, &a, ukek, kmac, m);
}

// ===================== ZEROIZE answered (otar.md 7.5): the engine a member, the test its net control
static void test_zeroize_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	// Remote wipe off: REFUSED, under the pair's keys, echoing the ZEROIZE; nothing wiped. (Off in a net only as a
	// build before 2026-11-29 left it, until the next start: otar.md 40)
	pol_flags(OTAR_POL_NO_ZEROIZE);	// in a net its policy decides (otar.md 58.2)
	wipes = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && r.echo == m.msgnum);
	CHECK(wipes == 0 && (live.otar_net.flags & OTAR_NET_IN));

	// Remote wipe on: the WIPED ACK is built and handed over first; while the transport still sends it nothing else is
	// answered (an INVENTORY waiting) and nothing is wiped yet
	pol_flags(0);
	saved = live;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	send_state = OTAR_SEND_SENDING;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	uint32_t zz_num = m.msgnum;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &m, buf));
	run(5000);
	CHECK(out_n == 1 && out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_WIPED && r.echo == zz_num &&
	      r.ckr == 0);
	CHECK(wipes == 0);
	// The send done: the same WIPED again a moment on (a radio that has wiped can't answer the net control's tries:
	// one lost ACK left "no answer", found in the field through a repeater), then the wipe after it went (and the
	// INVENTORY still unanswered: the net is gone)
	send_state = OTAR_SEND_SENT;
	run(2000);
	CHECK(wipes == 0 && out_n == 1);
	run(1500);
	CHECK(out_n == 2 && outbox[1].len == outbox[0].len && memcmp(outbox[1].m, outbox[0].m, outbox[0].len) == 0 &&
	      outbox[1].dst == PEER_ID);
	run(1000);
	CHECK(wipes == 1 && wipe_out_n == 2 && out_n == 2);

	// A transport that never finishes: the wipe goes all the same, a minute on
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	live.otar_wipe = 1;
	saved = live;
	wipes = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	send_state = OTAR_SEND_SENDING;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(30000);
	CHECK(wipes == 0 && out_n == 1);
	run(31000);
	CHECK(wipes == 1);
	send_state = OTAR_SEND_SENT;
}

// ===================== ZEROIZE retried until answered (otar.md 7.5): the engine net control 1, the test a member
static void inv_answer(uint32_t id, const uint8_t km[32], uint32_t echo, uint8_t result, uint32_t keyset,
		       const uint8_t kcv[3]);
static void test_zeroize_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// Its keys asked first: the answer shown until it says it has wiped them (found on air 2026-11-30: "Zeroized"
	// over "Its key: keyset 3 OK")
	ui_inv_view_t q;
	out_n = 0;
	CHECK(ui_svc_net_inventory(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_INVENTORY);
	inv_answer(PEER_ID, kmac, r.msgnum, OTAR_ACK_HELD, 3, NULL);
	run(1000);
	ui_svc_net_inventory_view(PEER_ID, &q);
	CHECK(q.state == UI_INV_GOT && q.n == 1 && q.keyset[0] == 3);
	run(30000);
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_BUSY);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ZEROIZE && r.target == PEER_ID);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_SENDING);
	// An ACK echoing something else doesn't answer it; the right one does: wiped, and no more tries
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum - 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_SENDING);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
	ui_svc_net_inventory_view(PEER_ID, &q);
	CHECK(q.state == UI_INV_NONE && q.n == 0);
	run(90000);
	CHECK(out_n == 1);

	// No answer: 3 tries, 20 s apart, then shown as no answer
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(90000);
	int zz = 0;
	for (int i = 0; i < out_n; i++)
		zz += out_open(i, &r) && r.type == OTAR_ZEROIZE;
	CHECK(zz == 3 && out_n == 3);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);
	// ... then the WIPED to the first try comes late (a radio that has wiped can't answer the later tries): wiped.
	// A REFUSED that late, or a WIPED to no try, changes nothing
	otar_msg_t first;
	CHECK(out_open(0, &first) && first.type == OTAR_ZEROIZE);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_REFUSED;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = first.msgnum - 7u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
	// ... but not once LATE_MS has passed since the last try's wait: the ID is no longer listened for
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(90000);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER && out_open(0, &first));
	run(310000);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);

	// Refused (its Remote wipe off): shown as refused
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ZEROIZE);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_REFUSED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_REFUSED);
}

// ===================== WIPE, the whole radio (otar.md 7.10): the engine a member, then net control 1
static void test_wipe_radio(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// Remote wipe off (as an older build left it, otar.md 40): REFUSED, nothing wiped
	pol_flags(OTAR_POL_NO_ZEROIZE);
	wipes = wipe_alls = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WIPE, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && r.echo == m.msgnum);
	CHECK(wipes == 0 && wipe_alls == 0);
	// On: WIPED first, then the whole radio (keys and codeplug), not Clear all keys
	pol_flags(0);
	saved = live;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WIPE, &m, buf));
	run(5000);
	CHECK(out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_WIPED && r.echo == m.msgnum);
	CHECK(wipe_alls == 1 && wipes == 0 && wipe_out_n == 2);	// the WIPED twice, then the wipe

	// The net control: WIPE sent, not ZEROIZE, and shown as the whole radio's
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, true) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_WIPE && r.target == PEER_ID);
	CHECK(ui_svc_net_wipe_whole(PEER_ID) && !ui_svc_net_wipe_whole(OTHER_NC));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
}

// ===================== KILL (otar.md 65.3): the engine a member, then net control 1
static void test_kill(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// Remote zeroize off: REFUSED, nothing wiped, not killed
	pol_flags(OTAR_POL_NO_ZEROIZE);
	wipes = wipe_alls = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_KILL, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && r.echo == m.msgnum);
	CHECK(wipes == 0 && wipe_alls == 0 && !(live.otar_sil & SETTINGS_OSIL_KILLED) && !ui_svc_net_stunned());
	// On: KILLED first, then the whole radio's wipe; the mark saved with the wipe's, dark from the KILLED on
	pol_flags(0);
	saved = live;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_KILL, &m, buf));
	run(5000);
	CHECK(out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_KILLED && r.echo == m.msgnum);
	CHECK(wipe_alls == 1 && wipes == 0);
	CHECK((live.otar_sil & SETTINGS_OSIL_KILLED) && (saved.otar_sil & SETTINGS_OSIL_KILLED) && ui_svc_net_stunned());
	live.otar_sil = 0;
	saved = live;

	// A net control not above: refused
	setup(2);
	roster_add(PEER_ID, 3, peer_pub);
	run(1000);
	wipes = wipe_alls = 0;
	memset(&m, 0, sizeof m);
	m.rank = 3;
	m.target = ENGINE_ID;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_KILL, &m, buf));
	run(5000);
	CHECK(wipe_alls == 0 && !(live.otar_sil & SETTINGS_OSIL_KILLED));

	// The net control: KILL sent, shown as a kill; KILLED is its "Killed"
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_kill(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_KILL && r.target == PEER_ID);
	CHECK(ui_svc_net_wipe_kill(PEER_ID) && ui_svc_net_wipe_whole(PEER_ID));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_KILLED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
	// A sanitize's WIPED doesn't end a kill, nor a kill's KILLED a sanitize
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, true) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_WIPE && !ui_svc_net_wipe_kill(PEER_ID));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_KILLED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) != UI_ZZ_WIPED);
	run(65000);
}

// ===================== SILENCE answered (otar.md 7.11): the engine a member, the test its net control
static int silence_msg(uint8_t on, uint8_t *buf, otar_msg_t *m)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	m->on = on;
	return build(OTAR_SILENCE, m, buf);
}

// A member that leaves while its SILENT copy is still to go (the review's 4): the copy and the silence after it go with
// the net, not into the next net
static void test_silence_left_pending(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(25000);
	radio_silence_flag = false;
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	out_n = 0;
	send_state = OTAR_SEND_SENT;
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(1, buf, &m));
	run(1000);
	CHECK(out_n == 1 && !radio_silence_flag);	// the first SILENT gone, the copy waits
	live.otar_net.flags = 0;	// left
	saved = live;
	run(500);
	live.otar_net.flags = OTAR_NET_IN;	// in a net again
	saved = live;
	ui_svc_net_joined();
	int before = out_n;
	run(6000);
	CHECK(!radio_silence_flag);
	int silents = 0;
	for (int i = before; i < out_n; i++) {
		otar_msg_t r;
		silents += out_open(i, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_SILENT;
	}
	CHECK(silents == 0);
}

static void test_silence_remote_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(25000);
	radio_silence_flag = false;
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	ui_net_view_t nv;
	// On: SILENT answered first, then silence, marked as the net control's
	out_n = 0;
	sil_sets = 0;
	send_state = OTAR_SEND_SENDING;
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(1, buf, &m));
	run(2000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_SILENT && r.echo == m.msgnum);
	CHECK(!radio_silence_flag && sil_sets == 0);	// not before the ACK has gone
	send_state = OTAR_SEND_SENT;
	// ... and the same SILENT again a moment on (once silent it answers no try: one lost ACK left "no answer", found
	// through a repeater), then silence
	run(1000);
	CHECK(!radio_silence_flag && out_n == 1);
	run(2000);
	CHECK(out_n == 2 && outbox[1].len == outbox[0].len && memcmp(outbox[1].m, outbox[0].m, outbox[0].len) == 0);
	run(1000);
	CHECK(radio_silence_flag && sil_sets == 1 && (live.otar_sil & SETTINGS_OSIL_BY_NC));
	ui_svc_net_view(&nv);
	CHECK(nv.silenced_by_nc && nv.remote_silence);
	// Silent: another SILENCE on gets no answer
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(1, buf, &m));
	run(1000);
	CHECK(out_n == 2);
	// Off: the net control's silence ends, then SPEAKING
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(0, buf, &m));
	run(1000);
	CHECK(!radio_silence_flag && !(live.otar_sil & SETTINGS_OSIL_BY_NC));
	CHECK(out_n == 3 && last_out(&r) && r.result == OTAR_ACK_SPEAKING && r.echo == m.msgnum);
	// The user's own silence: a SILENCE off never ends it, and nothing is answered under it
	radio_silence_flag = true;
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(0, buf, &m));
	run(1000);
	CHECK(radio_silence_flag && out_n == 3);
	// A silence the net control turned on that the user ended: not the net control's any more
	radio_silence_flag = false;
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(1, buf, &m));
	run(5000);
	CHECK(radio_silence_flag && (live.otar_sil & SETTINGS_OSIL_BY_NC));
	radio_silence_flag = false;	// the user turns it off
	run(500);
	CHECK(!(live.otar_sil & SETTINGS_OSIL_BY_NC));
	radio_silence_flag = true;	// ... and on again: theirs, which a SILENCE off leaves
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(0, buf, &m));
	run(1000);
	CHECK(radio_silence_flag);
	radio_silence_flag = false;
	// The user's switch counts for nothing in a net (otar.md 40.1): its policy decides (58.2). Remote silence off by the
	// net's policy: REFUSED, nothing changes
	ui_svc_net_set_remote_silence(false);
	live.otar_sil |= SETTINGS_OSIL_OFF;
	ui_svc_net_view(&nv);
	CHECK(nv.remote_silence);
	pol_flags(OTAR_POL_NO_SILENCE);
	ui_svc_net_view(&nv);
	CHECK(!nv.remote_silence);
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, silence_msg(1, buf, &m));
	run(1000);
	CHECK(out_n == before + 1 && last_out(&r) && r.result == OTAR_ACK_REFUSED && !radio_silence_flag);
	pol_flags(0);
	ui_svc_net_set_remote_silence(true);
	// A join sets it on again
	live.otar_sil |= SETTINGS_OSIL_OFF;
	ui_svc_net_joined();
	ui_svc_net_view(&nv);
	CHECK(nv.remote_silence);
}

// ===================== SILENCE retried until answered (otar.md 7.11): the engine net control 1, the test a member
static void test_silence_remote_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	bool asked;
	out_n = 0;
	CHECK(ui_svc_net_silence(v_now(), ENGINE_ID, true) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, true) == UI_NET_OK);
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, false) == UI_NET_BUSY);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_SILENCE && r.on == 1);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_SENDING && asked);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_SILENT;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_ON);
	// Off, answered
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, false) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_SILENCE && r.on == 0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_SPEAKING;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_OFF && !asked);
	// No answer (a radio already silent says nothing): 3 tries, then no answer
	out_n = 0;
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, true) == UI_NET_OK);
	run(90000);
	int n = 0;
	for (int i = 0; i < out_n; i++)
		n += out_open(i, &r) && r.type == OTAR_SILENCE;
	CHECK(n == 3 && ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_NO_ANSWER && asked);
	// ... then the SILENT to the first try comes late (a radio that went silent answers no later try): on
	otar_msg_t first;
	CHECK(out_open(0, &first) && first.type == OTAR_SILENCE);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_SILENT;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_ON && asked);
	// Off for a radio whose on went unanswered (the UI sends off then): taken as asked
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, false) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_SILENCE && r.on == 0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_SPEAKING;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_OFF && !asked);
	// Refused
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, true) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_SILENCE);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_REFUSED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_REFUSED);
}

// ===================== a silent revoke (otar.md 7.12): the engine a member taking the throwaway key, then net control 1
static void test_silent_revoke_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// A REKEY flagged now and drop: stored, changed over to, and the key it held (77) erased at once
	req_drop_prev = 0;
	out_n = 0;
	rekey_msg(&m, 5, 200, 0x3C, OTAR_RK_NOW | OTAR_RK_DROP);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 5 && otar_kid(&keys, OTAR_ACTIVE, 1, &r.kid) && r.kid == 200);
	CHECK(req_drop_prev == 1 && !tek[77].used && !(keys.flags & OTAR_F_PREV));
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.keyset == 5);
	// Without drop (a missed changeover's catch-up): the overlap stays
	tek[200].used = true;
	rekey_msg(&m, 6, 201, 0x3D, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 6 && req_drop_prev == 1 && (keys.flags & OTAR_F_PREV) && tek[200].used);
}

static int count_to(uint32_t id, uint8_t type)
{
	int n = 0;
	otar_msg_t r;
	for (int i = 0; i < out_n; i++)
		n += outbox[i].dst == id && out_open(i, &r) && r.type == type;
	return n;
}

static void test_silent_revoke_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 9;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), ENGINE_ID) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_OK);
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_BUSY);
	CHECK(ui_svc_net_revoke(v_now(), PEER_ID) == UI_NET_BUSY);	// nothing else reaches it meanwhile
	run(1000);
	// The throwaway key: to the member alone, flagged now and drop, above the net's number, not the net's key ID,
	// and never stored on this radio
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_REKEY && (r.flags & (OTAR_RK_NOW | OTAR_RK_DROP)) ==
	      (OTAR_RK_NOW | OTAR_RK_DROP) && r.keyset == 10 && r.kid != 77 && r.kid != 0);
	CHECK(!tek[r.kid].used && keys.ks_active == 9);
	CHECK(ui_svc_net_silent_revoke_state(PEER_ID) == UI_SR_SENDING);
	CHECK(otar_roster_find(PEER_ID, &e) && !(e.flags & OTAR_M_REVOKED));
	// Its ACK: done, and revoked here without a ROSTER to it
	uint8_t kcv_tek[3];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, r.tek, 32, kcv_tek));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.keyset = r.keyset;
	m.ckr = 1;
	m.echo = r.msgnum;
	memcpy(m.kcv, kcv_tek, 3);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(ui_svc_net_silent_revoke_state(PEER_ID) == UI_SR_DONE);
	CHECK(otar_roster_find(PEER_ID, &e) && (e.flags & OTAR_M_REVOKED));
	run(60000);
	CHECK(count_to(PEER_ID, OTAR_ROSTER) == 0);
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_NO_MEMBER);	// revoked already

	// No answer (the radio is off or lost): 3 tries, then revoked all the same
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_OK);
	run(90000);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 3 && ui_svc_net_silent_revoke_state(PEER_ID) == UI_SR_NO_ANSWER);
	run(2000);
	CHECK(otar_roster_find(PEER_ID, &e) && (e.flags & OTAR_M_REVOKED) && count_to(PEER_ID, OTAR_ROSTER) == 0);

	// The pool empty (a key fill just took it): the throwaway key waits, and the receiver's noise is asked for, as for a
	// rekey's key. Found on the bench: it waited for good, still "sending"
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	pool_bits = 0;
	noise_wants = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_OK);
	run(5000);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 0 && noise_wants > 0 && ui_svc_net_silent_revoke_state(PEER_ID) == UI_SR_SENDING);
	pool_bits = ENTROPY_FULL;
	run(1000);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 1);
	run(90000);
	noise_wants = 0;
	run(1000);
	CHECK(noise_wants == 0);	// done: no more noise asked for

	// A radio joined again: what it answered before isn't shown (found on the bench: "Radio wipe: wiped" stayed)
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	bool asked;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, true) == UI_NET_OK && ui_svc_net_silence(v_now(), PEER_ID, true) == UI_NET_OK);
	run(150000);	// one after the other: neither is sent while the other's answer is awaited (three tries each)
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER && ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_NO_ANSWER);
	ui_svc_net_member_added(OTHER_NC);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);	// another radio's join: kept
	ui_svc_net_member_added(PEER_ID);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NONE && ui_svc_net_silence_state(PEER_ID, &asked) == UI_SIL_NONE &&
	      !ui_svc_net_wipe_whole(PEER_ID));
	// One still sending is left to finish
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	ui_svc_net_member_added(PEER_ID);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_SENDING);
	run(90000);
}

// ===================== a radio silently revoked joins again (otar.md 7.12): net control 1's reset, the engine a member
static void test_rejoin_reset_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	// On a silent revoke's throwaway: keyset 17, key 201, above the net's 15
	otar_start(&keys, 0, 201);
	tek[201].used = true;
	keys.ks_active = 17;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// Not joined lately: the net's keyset flagged reset is older, refused
	out_n = 0;
	rekey_msg(&m, 15, 77, 0x11, OTAR_RK_NOW | OTAR_RK_RESET);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 17 && tek[201].used && last_out(&r) && r.result == OTAR_ACK_OLD);
	// Joined by key fill just now: taken; the keysets start again from the net's 15 and the throwaway is erased
	ui_svc_net_joined();
	rekey_msg(&m, 15, 77, 0x11, OTAR_RK_NOW | OTAR_RK_RESET);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 15 && otar_kid(&keys, OTAR_ACTIVE, 1, &r.kid) && r.kid == 77 && !tek[201].used && tek[77].used);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.keyset == 15);
	// Then a normal rekey above it is taken as ever
	rekey_msg(&m, 16, 78, 0x12, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_next == 16 && last_out(&r) && r.result == OTAR_ACK_STORED);
	// Past the window after the join: a reset is refused again
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 201);
	tek[201].used = true;
	keys.ks_active = 17;
	ui_svc_net_joined();
	run(25000);
	run(600000);
	rekey_msg(&m, 15, 77, 0x11, OTAR_RK_NOW | OTAR_RK_RESET);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 17 && last_out(&r) && r.result == OTAR_ACK_OLD);
	// From a net control that isn't the authority: refused however soon after the join
	setup(0);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 201);
	tek[201].used = true;
	keys.ks_active = 17;
	ui_svc_net_joined();
	run(25000);
	rekey_msg(&m, 15, 77, 0x11, OTAR_RK_NOW | OTAR_RK_RESET);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 17 && tek[201].used);
}

// ... and net control 1 sending it: a HELLO naming a keyset this net never had gets the active key flagged reset; one
// naming the net's next keyset doesn't
static void test_rejoin_reset_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 15;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 17;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & (OTAR_RK_NOW | OTAR_RK_RESET)) == (OTAR_RK_NOW | OTAR_RK_RESET) &&
	      r.keyset == 15 && r.kid == 77);
	// Behind (keyset 12): the catch-up as before, not flagged reset
	run(130000);
	memset(&m, 0, sizeof m);
	m.keyset = 12;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & OTAR_RK_NOW) && !(r.flags & OTAR_RK_RESET) && r.keyset == 15);
	// Just added by key fill, naming the net's own number (a throwaway under it): the active key flagged reset all the
	// same, for the reset window; another radio naming that number is up to date
	run(130000);
	ui_svc_net_member_added(PEER_ID);
	memset(&m, 0, sizeof m);
	m.keyset = 15;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & OTAR_RK_RESET) && r.keyset == 15 && r.kid == 77);
	run(130000);
	ui_svc_net_member_added(OTHER_NC);
	memset(&m, 0, sizeof m);
	m.keyset = 15;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	// Past the window after the add: up to date again
	ui_svc_net_member_added(PEER_ID);
	run(610000);
	memset(&m, 0, sizeof m);
	m.keyset = 15;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	// The net's next keyset (16) held already: up to date, no reset
	CHECK(otar_set_next(&keys, 1, 78, 0, false));
	keys.ks_next = 16;
	tek[78].used = true;
	run(130000);
	memset(&m, 0, sizeof m);
	m.keyset = 16;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
}

// A further member k of the engine's net: its ID, public key and pair MAC key with the engine
static void other_member(int k, uint32_t *id, uint8_t pub[32], uint8_t km[32])
{
	x25519_ws_t ws;
	uint8_t priv[32], uk[32];
	for (int i = 0; i < 32; i++)
		priv[i] = (uint8_t)(i * 5 + 11 + k * 17);
	x25519_public(pub, priv, &ws);
	*id = 4690000u + (uint32_t)k;
	CHECK(otar_pair_keys(priv, eng_pub, NET_ID, *id, ENGINE_ID, uk, km, &ws));
}

static int hello_from(uint32_t id, const uint8_t km[32], uint32_t keyset, uint32_t msgnum, uint8_t *out)
{
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = msgnum;
	m.keyset = keyset;
	m.flags = OTAR_HELLO_CLOCK;	// its clock is GPS's or the net's: no TIME with the answer (otar.md 47)
	otar_addr_t a = { id, ENGINE_ID };
	return otar_hello_build(out, &a, km, &m);
}

static int sent_to(uint32_t id)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += outbox[i].dst == id;
	return k;
}

// ===================== HELLO always answered (otar.md 9): the engine net control 1, the test members
static void test_hello_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t ids[10];
	uint8_t pubs[10][32], kms[10][32];
	for (int k = 0; k < 10; k++) {
		other_member(k, &ids[k], pubs[k], kms[k]);
		roster_add(ids[k], 0, pubs[k]);
	}
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	// Up to date: an ACK, CURRENT, echoing the HELLO, with the net control's active keyset, under the pair's keys
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && r.echo == m.msgnum &&
	      r.keyset == 4 && r.ckr == 0);
	// Its HELLO played back within 2 minutes: nothing
	uint8_t old[OTAR_MSG_MAX];
	int on = build(OTAR_HELLO, &m, old);	// m.msgnum kept: the same message again
	run(30000);
	deliver(PEER_ID, ENGINE_ID, false, old, on);
	run(1000);
	CHECK(out_n == 1);
	// A newer HELLO from it within 2 minutes (its answer was lost; it restarted): answered at once
	run(3000);	// past HELLO_GAP_MS since the played-back one
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && r.echo == m.msgnum);
	// ... and the older one played back after it: still nothing
	deliver(PEER_ID, ENGINE_ID, false, old, on);
	run(3000);
	CHECK(out_n == 2);
	out_n = 1;
	// Behind, 2 minutes on: the catch-up REKEY is the answer
	run(120000);
	memset(&m, 0, sizeof m);
	m.keyset = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_REKEY && r.keyset == 4 && (r.flags & OTAR_RK_NOW));

	// Two members' recorded HELLOs played back in turn, 3 s apart, for a minute: each answered once
	run(130000);
	out_n = 0;
	int n0 = hello_from(ids[0], kms[0], 3, 500, buf);
	uint8_t buf1[OTAR_MSG_MAX];
	int n1 = hello_from(ids[1], kms[1], 3, 500, buf1);
	for (int i = 0; i < 20; i++) {
		if (i & 1)
			deliver(ids[1], ENGINE_ID, false, buf1, n1);
		else
			deliver(ids[0], ENGINE_ID, false, buf, n0);
		run(3000);
	}
	CHECK(sent_to(ids[0]) == 1 && sent_to(ids[1]) == 1);

	// Ten members asking at once: no more than 8 answers in 2 minutes, whoever asks
	run(130000);
	out_n = 0;
	for (int k = 0; k < 10; k++) {
		deliver(ids[k], ENGINE_ID, false, buf, hello_from(ids[k], kms[k], 4, 600, buf));
		run(3000);
	}
	CHECK(out_n == 8 && sent_to(ids[8]) == 0 && sent_to(ids[9]) == 0);
	// ... and the last two once that time is past
	run(120000);
	for (int k = 8; k < 10; k++) {
		deliver(ids[k], ENGINE_ID, false, buf, hello_from(ids[k], kms[k], 4, 601, buf));
		run(3000);
	}
	CHECK(out_n == 10 && sent_to(ids[8]) == 1 && sent_to(ids[9]) == 1);
}

// ===================== HELLO said again until answered (otar.md 9): the engine a member, the test its net control
static void test_hello_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	out_n = 0;
	uint32_t t0 = now_ms;
	// No answer: HELLO 20 s after start, then 1, 5 and 15 minutes on, then every 15 minutes, each after this radio's
	// own wait (its slot among the roster's two)
	uint32_t j = jit(2);
	run(3082000u + 6u * j);		// to just past the 6th
	otar_msg_t r;
	CHECK(out_n == 6);
	static const uint32_t want_s[] = { 20, 80, 380, 1280, 2180, 3080 };
	for (int i = 0; i < 6 && i < out_n; i++) {
		uint32_t s = (outbox[i].at - t0 - (uint32_t)(i + 1) * j) / 1000u;
		CHECK(s >= want_s[i] && s <= want_s[i] + 1u);
		CHECK(out_open(i, &r) && r.type == OTAR_HELLO && r.keyset == 4);
	}
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_ASKING);

	// An ACK echoing an older HELLO doesn't answer it; one echoing the last does: up to date, asked no more
	CHECK(out_open(out_n - 1, &r));
	uint32_t last = r.msgnum;
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = last - 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_ASKING);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = last;
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_CURRENT);
	int before = out_n;
	run(3600000u);
	CHECK(out_n == before);

	// Request keys: a HELLO at once (not twice within 10 s); the net control's catch-up REKEY answers it
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	run(500);
	CHECK(out_n == before + 1 && out_open(out_n - 1, &r) && r.type == OTAR_HELLO);
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_BUSY);
	rekey_msg(&m, 5, 78, 0x58, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_GOT && keys.ks_active == 5);
	before = out_n;
	run(3600000u);
	CHECK(out_n == before);
}

// ===================== a member whose key store was emptied (found on the bench, 2026-11-29): another firmware ran, and
// the radio came back in its net with key updates off and no key. Ask for the key went nowhere and said nothing
static void test_key_lost(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_stop(&keys);
	memset(tek, 0, sizeof tek);
	memset(&view.ch, 0, sizeof view.ch);
	run(25000);
	out_n = 0;
	// Off an AES channel: said so, nothing started
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_NOT_AES && !otar_on(&keys));
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.aes_ref = 78;
	// On the net's AES channel: key updates start on its key reference, and the HELLO names no keyset
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK && otar_on(&keys) && keys.ks_active == 1);
	run(500);
	otar_msg_t r;
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 0);
	// The net control's catch-up, the net's active key flagged now: stored, taken, asked no more
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	rekey_msg(&m, 51, 127, 0x27, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(otar_on(&keys) && keys.ks_active == 51 && keys.kid_active[0] == 127 && tek[127].used && tek[127].k[0] == 0x27);
	CHECK(nv.hello == UI_HELLO_GOT && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	// Key updates on, the key's record gone (a codeplug restored): its HELLO names keyset 51, the net control says
	// "up to date" with its key's check value, which this radio can't match: it asks again naming none, and takes
	// the catch-up under the same number
	tek[127].used = false;
	run(15000);
	out_n = 0;
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	run(500);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 51);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 51;
	kcv_of(0x27, m.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(3000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 0);
	rekey_msg(&m, 51, 127, 0x27, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 51 && keys.kid_active[0] == 127 && tek[127].used);
	// No net control on the roster (the codeplug erased since the join), or no key pair: only a join helps, and it
	// says so (on a plain channel: on the net's AES channel key updates start by themselves, test_join_plain_...)
	channel_t was_ch = view.ch;
	view.ch.kind = CODEPLUG_KIND_NONE;
	otar_stop(&keys);
	run(15000);
	kv_n = 0;
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_REJOIN && !otar_on(&keys));
	roster_add(PEER_ID, 1, peer_pub);
	memset(live.otar_net.priv, 0, sizeof live.otar_net.priv);
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_REJOIN);
	view.ch = was_ch;
	memset(&view.ch, 0, sizeof view.ch);
}

// ===================== Leave and removed take the net's keys with them (otar.md 39)
static void test_leave_forgets(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	keys.ks_active = 9;
	run(1000);
	int f = req_forget;
	ui_svc_net_leave(v_now());
	run(1000);
	CHECK(req_forget == f + 1 && !otar_on(&keys));
	// Removed by its net control: the same, with its ACK
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	keys.ks_active = 9;
	run(1000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	otar_member_t e;
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.flags = OTAR_M_REVOKED;
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(2000);
	CHECK(req_forget == f + 2 && !otar_on(&keys) && (live.otar_net.flags & OTAR_NET_REMOVED));
}

// ===================== Sanitize the net (otar.md 40): the authority wipes every member in turn, then itself
static void test_sanitize_net(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	uint8_t other_pub[32];
	memset(other_pub, 0x44, sizeof other_pub);
	// Not a backup net control's: net control 2 under net control 1 is refused
	setup(2);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	run(3000);
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_NOT_FIRST);
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(!nv.senior);
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	roster_add(4677777u, 0, other_pub);	// a member that never answers (off, or its key pair gone)
	run(3000);
	ui_svc_net_view(&nv);
	CHECK(nv.senior);
	out_n = 0;
	int w0 = wipes, wa0 = wipe_alls;
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_OK);
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_BUSY && ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_BUSY);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ZEROIZE && r.target == PEER_ID);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	// The next member, its tries, no answer: this radio waits, keys kept, and says who
	ui_wn_view_t w;
	run(90000);
	ui_svc_net_wipe_net_view(&w);
	CHECK(!w.on && w.tried && w.total == 2 && w.wiped == 1 && w.failed == 1 && w.no_ans[0] == 4677777u);
	CHECK(wipes == w0 && live.otar_net.flags & OTAR_NET_IN);
	CHECK(ui_svc_net_wipe_net_self() == UI_NET_OK && wipes == w0 + 1);
	// Everything, every member answering: the whole-radio WIPE to each, then this radio's own whole wipe by itself
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_wipe_net_self() == UI_NET_BUSY);	// not before every member was asked
	CHECK(ui_svc_net_wipe_net(v_now(), true) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_WIPE && r.target == PEER_ID && wipe_alls == wa0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(wipe_alls == wa0 + 1 && !(live.otar_net.flags & OTAR_NET_IN));	// (its wipe ends the net, and the view)

	// A member's WIPED that comes after its tries (the radio wiped, its answer lost: it can't answer again, the review's
	// 3): counted as wiped, and soon after the run this radio's own wipe follows
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	w0 = wipes;
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_OK);
	run(1000);
	otar_msg_t first;
	CHECK(out_open(0, &first) && first.type == OTAR_ZEROIZE);
	run(70000);
	ui_svc_net_wipe_net_view(&w);
	CHECK(!w.on && w.tried && w.failed == 1 && w.no_ans[0] == PEER_ID && wipes == w0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_REFUSED;	// not a late REFUSED
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	ui_svc_net_wipe_net_view(&w);
	CHECK(w.failed == 1 && wipes == w0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	ui_svc_net_wipe_net_view(&w);
	CHECK(wipes == w0 + 1);	// this radio's own wipe (it ends the net, and with it the view)

	// ... and long after the run: counted, but this radio (in use meanwhile) is not wiped by it
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	w0 = wipes;
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_OK);
	run(1000);
	CHECK(out_open(0, &first) && first.type == OTAR_ZEROIZE);
	run(150000);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = first.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	ui_svc_net_wipe_net_view(&w);
	CHECK(w.failed == 0 && w.wiped == 1 && wipes == w0);
}

// ===================== In a net the net decides (otar.md 40): the permissions stay on, a member's turned off by an older
// build is on again at the start, and the net control's radio silence is its to end
static void test_net_decides(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	// As an older build left it: all three off
	live.otar_net.flags = 0;
	run(500);
	live.otar_wipe = 0;
	live.otar_loc_off = 1;
	live.otar_sil = SETTINGS_OSIL_OFF;
	live.otar_net.flags = OTAR_NET_IN;
	run(500);
	CHECK(live.otar_wipe == 1 && live.otar_loc_off == 0 && !(live.otar_sil & SETTINGS_OSIL_OFF) && saved.otar_wipe == 1);
	ui_svc_net_set_remote_wipe(false);
	ui_svc_net_set_share_location(false);
	ui_svc_net_set_remote_silence(false);
	CHECK(ui_svc_net_decides() && live.otar_wipe == 1 && live.otar_loc_off == 0 && !(live.otar_sil & SETTINGS_OSIL_OFF));
	live.otar_sil |= SETTINGS_OSIL_BY_NC;
	CHECK(ui_svc_net_silence_held());
	live.otar_sil &= (uint8_t)~SETTINGS_OSIL_BY_NC;
	CHECK(!ui_svc_net_silence_held());
	// Removed, or out of the net: the user's again
	live.otar_net.flags |= OTAR_NET_REMOVED;
	ui_svc_net_set_remote_wipe(false);
	CHECK(!ui_svc_net_decides() && live.otar_wipe == 0);
	live.otar_net.flags &= (uint8_t)~OTAR_NET_REMOVED;
}

// The engine's "old message number" ACKs to the test's radio so far
static int msgnum_acks(void)
{
	int k = 0;
	otar_msg_t q;
	for (int i = 0; i < out_n; i++)
		k += out_open(i, &q) && q.type == OTAR_ACK && q.result == OTAR_ACK_MSGNUM;
	return k;
}

// ===================== an old message number answered, rate-limited (otar.md 7.6): the engine a member
static void test_oos_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &m, buf));
	run(1000);
	uint32_t last = m.msgnum;
	// A bad MAC: nothing, whatever its number
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.msgnum = 5;
	int n = build(OTAR_INVENTORY, &m, buf);
	buf[n - 1] ^= 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(1000);
	CHECK(out_n == 0);
	// An old number with its MAC right: one answer, MSGNUM, the last number taken, under the pair's keys
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.msgnum = 5;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_MSGNUM && r.keyset == last &&
	      r.echo == 5);
	// More within 5 minutes, of any type: nothing; after them, one again
	for (int i = 0; i < 4; i++) {
		memset(&m, 0, sizeof m);
		m.rank = 1;
		m.msgnum = 6u + (uint32_t)i;
		m.target = ENGINE_ID;
		deliver(PEER_ID, ENGINE_ID, false, buf, build(i & 1 ? OTAR_ZEROIZE : OTAR_INVENTORY, &m, buf));
		run(60000);
	}
	CHECK(msgnum_acks() == 1);
	run(60000);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.msgnum = 20;
	m.time_s = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_TIME, &m, buf));
	run(1000);
	CHECK(msgnum_acks() == 2 && last_out(&r) && r.result == OTAR_ACK_MSGNUM && r.keyset == last && r.echo == 20);
}

// ===================== a member's "old message number" (otar.md 7.6): the engine net control 1
static void test_oos_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_REKEY);
	uint32_t sent = r.msgnum;
	// Echoing a number it didn't send: ignored
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_MSGNUM;
	m.keyset = sent + 1000u;
	m.echo = sent - 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(out_n == 1);
	// The member took up to sent + 1000 from this radio (its settings went back): its numbers skip past, and the
	// REKEY goes again at once
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_MSGNUM;
	m.keyset = sent + 1000u;
	m.echo = sent;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_REKEY && r.msgnum > sent + 1000u);
	CHECK(!ui_svc_net_out_of_sync(PEER_ID));
	// Far beyond a skip: out of sync, rejoin; not tried again
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_MSGNUM;
	m.keyset = r.msgnum + 10000000u;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	uint32_t id;
	uint8_t state, tries;
	CHECK(ui_svc_net_out_of_sync(PEER_ID) && ui_svc_net_rekey_member(0, &id, &state, &tries) && state == UI_RK_SYNC);
	run(300000);
	CHECK(out_n == 2);
}

// The engine's POSITIONs to the test's radio so far
static int positions(void)
{
	int k = 0;
	otar_msg_t q;
	for (int i = 0; i < out_n; i++)
		k += out_open(i, &q) && q.type == OTAR_POSITION;
	return k;
}

static int locate_msg(otar_msg_t *m, uint8_t *buf)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	return build(OTAR_LOCATE, m, buf);
}

// ===================== LOCATE answered (otar.md 7.7): the engine a member, the test its net control
static void test_locate_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t other;
	uint8_t other_pub[32], other_km[32];
	other_member(3, &other, other_pub, other_km);
	roster_add(other, 0, other_pub);
	live.otar_loc_off = 0;
	saved = live;
	run(1000);
	uint8_t buf[OTAR_MSG_MAX], buf2[OTAR_MSG_MAX];
	otar_msg_t m, r;
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_NOT_NC);	// a member asks no one

	// A fix 40 s old, south of the equator, east: POSITION under the pair's keys, echoing the LOCATE
	fake_fix = true;
	fake_lat = -338688500;
	fake_lon = 1512093000;
	fake_alt = 58;
	fake_ms = now_ms - 40000u;
	out_n = 0;
	int n1 = locate_msg(&m, buf);
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_POSITION && r.echo == m.msgnum && r.result == OTAR_POS_OK &&
	      r.lat == -338688500 && r.lon == 1512093000 && r.alt_m == 58 && r.age_s >= 40 && r.age_s <= 41);
	CHECK(outbox[0].dst == PEER_ID && !outbox[0].group);
	// The same LOCATE played back at once, and 11 s on: never a second POSITION (at most "old message number")
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(out_n == 1);
	run(10000);
	deliver(PEER_ID, ENGINE_ID, false, buf, n1);
	run(1000);
	CHECK(positions() == 1);
	// A fresh one within 10 s of an answer: not answered; past the 10 s: answered (altitude unknown, a fix of now)
	run(10000);
	fake_alt = POSITION_ALT_NONE;
	fake_ms = now_ms;
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(1000);
	CHECK(positions() == 2 && last_out(&r) && r.echo == m.msgnum && r.alt_m == OTAR_ALT_NONE && r.age_s <= 1);
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(2000);
	CHECK(out_n == before);

	// Share location off: refused, and no position in it
	pol_flags(OTAR_POL_NO_LOCATE);	// in a net its policy decides (otar.md 58.2)
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(!nv.share_location);
	run(10000);
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION && r.echo == m.msgnum && r.result == OTAR_POS_REFUSED &&
	      r.lat == 0 && r.lon == 0);
	// On again, no fix: "no fix"
	pol_flags(0);
	ui_svc_net_set_share_location(true);
	CHECK(live.otar_loc_off == 0 && saved.otar_loc_off == 0);
	ui_svc_net_view(&nv);
	CHECK(nv.share_location);
	fake_fix = false;
	run(11000);
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POSITION && r.echo == m.msgnum && r.result == OTAR_POS_NO_FIX && r.lat == 0);
	fake_fix = true;

	// Radio silence: nothing at all
	run(11000);
	before = out_n;
#if CONFIG_RADIO_SILENCE
	radio_silence_flag = true;
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(2000);
	CHECK(out_n == before);
	radio_silence_flag = false;
#endif

	// Not from a net control: a member of the roster saying it is one, a radio off the roster, a bad MAC
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.rank = 1;
	m.msgnum = 900;
	otar_addr_t oa = { other, ENGINE_ID };
	deliver(other, ENGINE_ID, false, buf2, otar_locate_build(buf2, &oa, other_km, &m));
	run(2000);
	CHECK(out_n == before);
	otar_addr_t xa = { 4699999u, ENGINE_ID };
	deliver(4699999u, ENGINE_ID, false, buf2, otar_locate_build(buf2, &xa, other_km, &m));
	run(2000);
	CHECK(out_n == before);
	int n = locate_msg(&m, buf);
	buf[n - 1] ^= 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(2000);
	CHECK(out_n == before);
	// ... and the net control's next one is answered as ever
	deliver(PEER_ID, ENGINE_ID, false, buf, locate_msg(&m, buf));
	run(1000);
	CHECK(out_n == before + 1 && last_out(&r) && r.type == OTAR_POSITION && r.result == OTAR_POS_OK);

	// A join sets Share location on again
	live.otar_loc_off = 1;
	ui_svc_net_joined();
	CHECK(live.otar_loc_off == 0 && saved.otar_loc_off == 0);
	fake_fix = false;
}

// A POSITION from the test's radio, answering LOCATE number echo
static int position_msg(uint32_t echo, uint8_t result, int32_t lat, int32_t lon, uint16_t age, uint8_t *buf)
{
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.echo = echo;
	m.result = result;
	m.lat = lat;
	m.lon = lon;
	m.alt_m = 12;
	m.age_s = age;
	return build(OTAR_POSITION, &m, buf);
}

// ===================== LOCATE asked until answered (otar.md 7.7): the engine net control 1, the test a member
static void test_locate_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint32_t other;
	uint8_t other_pub[32], other_km[32];
	other_member(4, &other, other_pub, other_km);
	roster_add(other, 0, other_pub);
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	ui_loc_view_t lv;
	fake_fix = false;

	// A POSITION nobody asked for: nothing shown
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(1, OTAR_POS_OK, 1, 1, 0, buf));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_NONE);

	out_n = 0;
	CHECK(ui_svc_net_locate(v_now(), ENGINE_ID) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_locate(v_now(), 4699999u) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	CHECK(ui_svc_net_locate(v_now(), other) == UI_NET_BUSY);	// one at a time
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_LOCATE && r.rank == 1);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_ASKING);
	uint32_t asked = r.msgnum;
	// Echoing another number, or from a radio it didn't ask: not the answer
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(asked - 1u, OTAR_POS_OK, 1, 1, 0, buf));
	run(500);
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 77;
	m.echo = asked;
	m.lat = 5;
	otar_addr_t oa = { other, ENGINE_ID };
	deliver(other, ENGINE_ID, false, buf, otar_position_build(buf, &oa, other_km, &m));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_ASKING);
	ui_svc_net_locate_view(other, &lv);
	CHECK(lv.state == UI_LOC_NONE);
	// The answer: shown with its age, which goes on counting; no range without this radio's own position
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(asked, OTAR_POS_OK, -338688500, -1512093000, 40, buf));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_GOT && lv.lat == -338688500 && lv.lon == -1512093000 && lv.alt_m == 12 &&
	      lv.age_s >= 40 && lv.age_s <= 41 && !lv.range);
	run(60000);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.age_s >= 100 && lv.age_s <= 101 && out_n == 1);	// and no more tries
#if CONFIG_POSITION
	// With this radio's own position: the distance and bearing from it
	fake_fix = true;
	fake_lat = -338688500 + 85000;	// 850 m north of the member
	fake_lon = -1512093000;
	fake_alt = 0;
	fake_ms = now_ms;
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.range && lv.dist_m == 850 && lv.bearing == 180);
	fake_fix = false;
#endif
	// Another POSITION echoing the same LOCATE (a replay): changes nothing
	run(1000);
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(asked, OTAR_POS_REFUSED, 0, 0, 0, buf));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_GOT);

	// No answer: 3 tries, 20 s apart, then shown as no answer (a radio from before drops type 10 unread)
	out_n = 0;
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	run(90000);
	int tries = 0;
	for (int i = 0; i < out_n; i++)
		tries += out_open(i, &r) && r.type == OTAR_LOCATE;
	CHECK(tries == 3 && out_n == 3);
	CHECK(out_n == 3 && outbox[1].at - outbox[0].at >= 20000u && outbox[2].at - outbox[1].at >= 20000u);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_NO_ANSWER);

	// Refused, and no fix, as the member says; a second try's answer counts (each echoes its own try)
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_LOCATE);
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(r.msgnum, OTAR_POS_REFUSED, 0, 0, 0, buf));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_REFUSED);
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	run(21000);
	CHECK(out_n == 6 && last_out(&r) && r.type == OTAR_LOCATE);
	deliver(PEER_ID, ENGINE_ID, false, buf, position_msg(r.msgnum, OTAR_POS_NO_FIX, 0, 0, 0, buf));
	run(500);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_NO_FIX && lv.age_s == 0);
	// ... with its age, so an old "no fix" isn't taken for a new one (found on the bench, 2026-11-27)
	run(60000);
	ui_svc_net_locate_view(PEER_ID, &lv);
	CHECK(lv.state == UI_LOC_NO_FIX && lv.age_s >= 60 && lv.age_s <= 61);

	// During a rekey run (one by the clocks stays open until its changeover): asked at once all the same, not held
	// back until the run ends (found on the bench: "asking" for as long as the run)
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(1000);
	CHECK(ui_svc_net_rekey(v_now(), 60) == UI_NET_OK);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	run(25000);
	int asked_in_run = 0;
	for (int i = 0; i < out_n; i++)
		asked_in_run += out_open(i, &r) && r.type == OTAR_LOCATE;
	ui_rekey_view_t rv;
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && asked_in_run >= 1);
}

// ===================== the net's channel (otar.md 7.8)
static void dmr_channel(const char *name, uint32_t hz, uint8_t cc, uint8_t ts)
{
	memset(&view.ch, 0, sizeof view.ch);
	snprintf(view.ch.name, sizeof view.ch.name, "%s", name);
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.rx_hz = hz;
	view.ch.tx_hz = hz;
	view.ch.color_code = cc;
	view.ch.timeslot = ts;
}

static void chan_msg(otar_msg_t *m, uint32_t hz, uint8_t cc_ts, const char *name)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	m->chan.rx_hz = hz;
	m->chan.tx_hz = hz;
	m->chan.cc_ts = cc_ts;
	memcpy(m->chan.name, name, strlen(name));
}

// The engine's ACK to `to` echoing `echo`, opened under km; its result, or -1 for none
static int ack_of(uint32_t to, const uint8_t km[32], uint32_t echo)
{
	for (int i = 0; i < out_n; i++) {
		otar_msg_t r;
		otar_addr_t a = { ENGINE_ID, to };
		if (outbox[i].dst == to && otar_open(outbox[i].m, outbox[i].len, &a, NULL, km, &r) && r.type == OTAR_ACK &&
		    r.echo == echo)
			return r.result;
	}
	return -1;
}

// The engine a member: it takes the net's channel from net control 1, not from a backup one; joining sets the one it
// joined on
static void test_netchan_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t nc2;
	uint8_t nc2_pub[32], nc2_km[32];
	other_member(0, &nc2, nc2_pub, nc2_km);
	roster_add(nc2, 2, nc2_pub);
	dmr_channel("SNT TAC A", 451650000u, 1, 2);
	run(1000);
	out_n = 0;

	// Joined on SNT TAC A: that is the net's channel until net control 1 says another
	ui_svc_net_joined();
	run(500);
	CHECK(live.otar_chan.rx_hz == 451650000u && live.otar_chan.cc_ts == (1u | OTAR_CHAN_TS2) &&
	      memcmp(live.otar_chan.name, "SNT TAC A", 9) == 0);
	CHECK(ui_svc_net_on_chan(v_now()));

	// Net control 1's NETCHAN: stored, ACKed STORED echoing it
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	int len = build(OTAR_NETCHAN, &m, buf);
	CHECK(len == (int)OTAR_NETCHAN_LEN);
	deliver(PEER_ID, ENGINE_ID, false, buf, len);
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_STORED);
	CHECK(live.otar_chan.rx_hz == 464500000u && live.otar_chan.cc_ts == 1u &&
	      memcmp(live.otar_chan.name, "AES TEST", 9) == 0);
	// Tuned to SNT TAC A it is away from it; on 464.5 with color code 1 on timeslot 1 it is on it, whatever the name
	CHECK(!ui_svc_net_on_chan(v_now()));
	dmr_channel("ANOTHER NAME", 464500000u, 1, 1);
	CHECK(ui_svc_net_on_chan(v_now()));
	dmr_channel("AES TEST", 464500000u, 2, 1);	// another color code
	CHECK(!ui_svc_net_on_chan(v_now()));
	view.ch.color_code = 1;
	view.ch.mode = RADIO_MODE_FM;
	CHECK(!ui_svc_net_on_chan(v_now()));
	view.ch.mode = RADIO_MODE_DMR;

	// A backup net control's: refused, nothing stored
	otar_msg_t b;
	chan_msg(&b, 446000000u, 3u, "ELSEWHERE");
	b.rank = 2;
	b.net_id = NET_ID;
	b.msgnum = 900;
	otar_addr_t a2 = { nc2, ENGINE_ID };
	len = otar_netchan_build(buf, &a2, nc2_km, &b);
	deliver(nc2, ENGINE_ID, false, buf, len);
	run(1000);
	CHECK(ack_of(nc2, nc2_km, 900) == OTAR_ACK_REFUSED);
	CHECK(live.otar_chan.rx_hz == 464500000u);

	// Played back: not taken again (an old message number); a control character in the name: dropped unanswered
	int before = out_n;
	chan_msg(&m, 446000000u, 1u, "OLD");
	m.msgnum = peer_msgnum - 1u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	CHECK(live.otar_chan.rx_hz == 464500000u);
	chan_msg(&m, 446000000u, 1u, "BAD\x01");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	CHECK(live.otar_chan.rx_hz == 464500000u && ack_of(PEER_ID, kmac, m.msgnum) == -1);
	(void)before;

	// Leave: the net's channel goes with the net
	ui_svc_net_leave(v_now());
	CHECK(live.otar_chan.rx_hz == 0);
}

// The engine net control 1: Net channel sends the channel on view to every member, an ACK counts it; a HELLO answered
// is followed by the channel; off DMR, or as a backup net control, it isn't set
static void test_netchan_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	dmr_channel("AES TEST", 464500000u, 1, 1);
	run(3000);
	out_n = 0;

	view.ch.mode = RADIO_MODE_FM;
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_NOT_DMR);
	view.ch.mode = RADIO_MODE_DMR;
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_OK);
	CHECK(live.otar_chan.rx_hz == 464500000u && memcmp(live.otar_chan.name, "AES TEST", 9) == 0);
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_BUSY);	// one run at a time
	run(1000);
	otar_msg_t r;
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_NETCHAN && r.chan.rx_hz == 464500000u && r.chan.cc_ts == 1u &&
	      memcmp(r.chan.name, "AES TEST", 9) == 0);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(rv.on && rv.chan_only && rv.sent == 0);
	// The member's ACK: counted, the run done (one member)
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.done && rv.sent == 1 && rv.failed == 0 && out_n == 1);

	// No answer: tried 3 times, then counted
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_OK);
	run(70000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.failed == 1 && out_n == 4);

	// Send the roster: the net's channel goes after the member's entries
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_NETCHAN && r.chan.rx_hz == 464500000u);

	// A member's HELLO, up to date: CURRENT, then the net's channel
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(out_n == 2 && out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	CHECK(out_open(1, &r) && r.type == OTAR_NETCHAN && r.chan.rx_hz == 464500000u);

	// A backup net control doesn't set it: members take it from net control 1 only
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	run(1000);
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_NOT_FIRST);
}

// ===================== Move the net (otar.md 7.13)
#define RPT_RX	451650000u
#define RPT_TX	456650000u
static void move_msg(otar_msg_t *m, uint32_t rx, uint32_t tx, uint8_t cc_ts, const char *name)
{
	chan_msg(m, rx, cc_ts, name);
	m->chan.tx_hz = tx;
}

// The engine a member: net control 1's MOVE is stored and ACKed MOVING, and once the ACK is out the UI is told to go to
// the AES channel on the net's keys there. Never a clear channel or one under other keys: NO_CHANNEL, and it stays. A
// backup net control's is refused; one going nowhere is dropped
static void test_move_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	uint32_t nc2;
	uint8_t nc2_pub[32], nc2_km[32];
	other_member(0, &nc2, nc2_pub, nc2_km);
	roster_add(nc2, 2, nc2_pub);
	otar_start(&keys, 0, 77);
	chans_n = 0;
	uint16_t here = chan_add("SIMPLEX", 446000000u, 446000000u, 1, 1, true, 0);
	chan_add("RPT CLEAR", RPT_RX, RPT_TX, 1, 2, false, 0);
	chan_add("RPT OTHER KEYS", RPT_RX, RPT_TX, 1, 2, true, 5);
	uint16_t rpt = chan_add("RPT AES", RPT_RX, RPT_TX, 1, 2, true, 0);
	dmr_channel("SIMPLEX", 446000000u, 1, 1);
	view.channel_number = here;
	run(1000);
	out_n = 0;
	ev_n = 0;

	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	int len = build(OTAR_MOVE, &m, buf);
	CHECK(len == (int)OTAR_MOVE_LEN);
	deliver(PEER_ID, ENGINE_ID, false, buf, len);
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING);
	CHECK(live.otar_chan.rx_hz == RPT_RX && live.otar_chan.tx_hz == RPT_TX && live.otar_chan.cc_ts == (1u | OTAR_CHAN_TS2));
	CHECK(ev_n == 1 && ev_last.kind == UI_EV_NET_MOVED && ev_last.ok && ev_last.index == rpt &&
	      memcmp(ev_last.name, "RPT", 4) == 0);

	// Already there: the channel on view, first
	view.channel_number = rpt;
	dmr_channel("RPT AES", RPT_RX, 1, 2);
	view.ch.tx_hz = RPT_TX;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING && ev_n == 2 && ev_last.index == rpt);

	// The AES channel there on another timeslot, or another color code: not the net's channel. The radio makes one
	// (found on the bench 2026-12-10: a member without the channel stayed behind): a copy of its first AES channel on
	// the net's key with the net channel's name, frequencies, color code and timeslot, at the end of the zone in use,
	// and goes there. Once made, a second MOVE finds it: no second copy
	view.channel_number = here;
	dmr_channel("SIMPLEX", 446000000u, 1, 1);
	zone_on = true;
	memset(&zone0, 0, sizeof zone0);
	zone0.count = 1;
	zone0.channels[0] = here;
	chans[rpt].timeslot = 1;
	uint16_t before_n = chans_n;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	uint16_t made = (uint16_t)(before_n + 1u);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING && ev_last.ok && ev_last.index == made);
	CHECK(chans_n == made && chans[made].kind == CODEPLUG_KIND_DMR_AES && chans[made].system == chans[here].system &&
	      chans[made].aes_ref == chans[here].aes_ref && chans[made].rx_hz == RPT_RX && chans[made].tx_hz == RPT_TX &&
	      chans[made].color_code == 1 && chans[made].timeslot == 2 && strcmp(chans[made].name, "RPT") == 0);
	CHECK(zone0.count == 2 && zone0.channels[1] == made);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING && ev_last.index == made && chans_n == made &&
	      zone0.count == 2);
	chans[made].rx_hz = 0;	// gone again
	chans_n = before_n;
	// The zone full: the channel is made all the same, in no zone (the UI then says "in no zone")
	chans[rpt].timeslot = 2;
	chans[rpt].color_code = 2;
	zone0.count = 4;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING && ev_last.ok && ev_last.index == made &&
	      chans[made].color_code == 1 && zone0.count == 4);
	chans[made].rx_hz = 0;
	chans_n = before_n;
	// The housekeeping task busy: the channel is made by its storage job (move_job, off the UI task's stack), and the
	// UI says nothing until the job has run
	zone0.count = 1;
	job_hold = true;
	int ev_held = ev_n;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_MOVING && ev_n == ev_held && chans_n == before_n);
	job_release();
	run(1000);
	CHECK(ev_n == ev_held + 1 && ev_last.kind == UI_EV_NET_MOVED && ev_last.ok && ev_last.index == made &&
	      chans_n == made && zone0.count == 2 && zone0.channels[1] == made);
	chans[made].rx_hz = 0;
	chans_n = before_n;
	zone_on = false;
	chans[rpt].color_code = 1;
	int ev_before = ev_n;

	// Timeslot 1 there: only clear or other keys' channels (none of them on timeslot 1 either): NO_CHANNEL, stays
	chans[rpt].timeslot = 1;
	chans[2].timeslot = 1;
	chans[3].timeslot = 1;
	chans[rpt].kind = CODEPLUG_KIND_NONE;	// the AES one made clear
	chans[here].kind = CODEPLUG_KIND_NONE;	// ... and the one on view: no AES channel on the net's key to copy either
	move_msg(&m, RPT_RX, RPT_TX, 1u, "RPT TS1");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_NO_CHANNEL);
	CHECK(live.otar_chan.cc_ts == 1u);	// it knows where the net is all the same
	CHECK(ev_n == ev_before + 1 && !ev_last.ok && ev_last.index == 0 && memcmp(ev_last.name, "RPT TS1", 8) == 0);

	// An AES channel there on the net's system but another key reference (key ID 1: CKR 2, which the net never
	// rekeys): no key there, NO_CHANNEL (found on air 2026-11-29: a repeater channel on key ID 1 showed NO KEY)
	{
		uint16_t other_ckr = chan_add("RPT KEY 1", RPT_RX + 25000u, RPT_TX + 25000u, 1, 2, true, 0);
		chans[other_ckr].aes_ref = 2;	// key ID 1
		int evs = ev_n;
		otar_chan_t saved_chan = live.otar_chan;
		move_msg(&m, RPT_RX + 25000u, RPT_TX + 25000u, 1u | OTAR_CHAN_TS2, "RPT K1");
		deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
		run(1000);
		CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_NO_CHANNEL && ev_n == evs + 1 && !ev_last.ok);
		chans[other_ckr].rx_hz = 0;	// gone again
		chans[here].kind = CODEPLUG_KIND_DMR_AES;
		live.otar_chan = saved_chan;	// the checks below count from before this one
		ev_before++;
	}

	// A backup net control's MOVE: refused, nothing stored, the UI not told
	otar_msg_t b;
	move_msg(&b, 446000000u, 446000000u, 1u, "ELSEWHERE");
	b.rank = 2;
	b.net_id = NET_ID;
	b.msgnum = 900;
	otar_addr_t a2 = { nc2, ENGINE_ID };
	len = otar_move_build(buf, &a2, nc2_km, &b);
	deliver(nc2, ENGINE_ID, false, buf, len);
	run(1000);
	CHECK(ack_of(nc2, nc2_km, 900) == OTAR_ACK_REFUSED);
	CHECK(live.otar_chan.rx_hz == RPT_RX && ev_n == ev_before + 1);

	// A MOVE to no channel: dropped unanswered
	move_msg(&m, 0, 0, 0, "");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == -1 && live.otar_chan.rx_hz == RPT_RX && ev_n == ev_before + 1);

	// Not managing keys: no channel is on the net's keys
	otar_stop(&keys);
	chans[rpt].kind = CODEPLUG_KIND_DMR_AES;
	chans[rpt].timeslot = 2;
	move_msg(&m, RPT_RX, RPT_TX, 1u | OTAR_CHAN_TS2, "RPT");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_NO_CHANNEL && ev_n == ev_before + 2 && !ev_last.ok);
	chans_n = 0;
}

// The engine net control 1: Move the net takes only an AES channel on the net's keys, sends MOVE to every member here,
// counts MOVING and NO_CHANNEL, and goes there itself once every member is done
static void test_move_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	chans_n = 0;
	uint16_t here = chan_add("SIMPLEX", 446000000u, 446000000u, 1, 1, true, 0);
	uint16_t clear = chan_add("RPT CLEAR", RPT_RX, RPT_TX, 1, 2, false, 0);
	uint16_t other = chan_add("RPT OTHER KEYS", RPT_RX, RPT_TX, 1, 2, true, 5);
	uint16_t rpt = chan_add("RPT AES", RPT_RX, RPT_TX, 1, 2, true, 0);
	dmr_channel("SIMPLEX", 446000000u, 1, 1);
	view.channel_number = here;
	run(3000);
	out_n = 0;
	ev_n = 0;

	CHECK(ui_svc_net_move_net(v_now(), clear) == UI_NET_NOT_AES);
	CHECK(ui_svc_net_move_net(v_now(), other) == UI_NET_NOT_AES);
	CHECK(ui_svc_net_move_net(v_now(), 99) == UI_NET_NOT_AES);
	chans[rpt].aes_ref = 2;		// key ID 1: CKR 2, not the net's key
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_NOT_AES);
	chans[rpt].aes_ref = 1;
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_OK);
	CHECK(live.otar_chan.rx_hz == RPT_RX && live.otar_chan.tx_hz == RPT_TX &&
	      live.otar_chan.cc_ts == (1u | OTAR_CHAN_TS2) && memcmp(live.otar_chan.name, "RPT AES", 8) == 0);
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_BUSY);	// one run at a time
	run(1000);
	otar_msg_t r;
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_MOVE && r.chan.rx_hz == RPT_RX && r.chan.tx_hz == RPT_TX);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(rv.on && rv.chan_only && rv.move && rv.sent == 0);
	CHECK(ev_n == 0);	// this radio stays until every member is done

	// The member's MOVING: counted, the run done, then this radio goes there
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_MOVING;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.done && rv.move && rv.sent == 1 && rv.no_chan == 0 && rv.failed == 0);
	CHECK(ev_n == 1 && ev_last.kind == UI_EV_NET_MOVED && ev_last.ok && ev_last.index == rpt);

	// After the move, a member's HELLO is answered with the net's channel as NETCHAN, not MOVE: a MOVE again sent the
	// member there again, with its banner (found on the bench)
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(out_n == 2 && out_open(1, &r) && r.type == OTAR_NETCHAN && r.chan.rx_hz == RPT_RX);

	// NO_CHANNEL: counted apart; no answer: tried 3 times, then counted; this radio goes all the same
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_MOVE);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_NO_CHANNEL;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.no_chan == 1 && rv.sent == 0 && ev_n == 2);
	out_n = 0;
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_OK);
	run(70000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.failed == 1 && out_n == 3 && ev_n == 3 && ev_last.ok);

	// The plain Net channel run still sends NETCHAN, not MOVE
	out_n = 0;
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_NETCHAN);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.move);
	run(70000);
	CHECK(ev_n == 3);	// nobody moves

	// Not managing keys, or a backup net control: refused
	otar_stop(&keys);
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_NOT_MANAGED);
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	run(1000);
	CHECK(ui_svc_net_move_net(v_now(), rpt) == UI_NET_NOT_FIRST);
	chans_n = 0;
}

// ===================== the planned change (otar.md 7.9): the engine a member, the test its net control
static void withdraw_msg(otar_msg_t *m, uint32_t keyset, uint8_t kid)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	m->keyset = keyset;
	m->kid = kid;
}

static void test_planned_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// The next keyset 5 by the clocks
	uint32_t at = v_now()->otar.now_min + 60u;
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_CLOCK);
	m.changeover = at;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_next == 5 && keys.changeover == at);

	// Move the change: the same keyset again with another changeover. HELD, and the changeover moved; by hand too
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_CLOCK);
	m.changeover = at + 300u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && keys.changeover == at + 300u && (keys.flags & OTAR_F_OWN_CLOCK));
	rekey_msg(&m, 5, 78, 0x55, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && keys.changeover == 0 && !(keys.flags & OTAR_F_OWN_CLOCK));
	// ... and another key under that number, from the authority: it replaces the one held, with its changeover (10)
	rekey_msg(&m, 5, 78, 0x66, OTAR_RK_CLOCK);
	m.changeover = at;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.changeover == at && keys.ks_next == 5 && tek[78].k[0] == 0x66);
	rekey_msg(&m, 5, 78, 0x66, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && keys.changeover == 0);

	// WITHDRAW naming another key ID under keyset 5: refused, kept
	withdraw_msg(&m, 5, 99);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && keys.ks_next == 5);
	// The right one: dropped, its key erased, ACK DROPPED for keyset 5 (CKR 1: a keyset's answer) echoing it
	withdraw_msg(&m, 5, 78);
	int wn = build(OTAR_WITHDRAW, &m, buf);
	uint8_t replay[OTAR_MSG_MAX];
	memcpy(replay, buf, (size_t)wn);
	deliver(PEER_ID, ENGINE_ID, false, buf, wn);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_DROPPED && r.keyset == 5 && r.ckr == 1 &&
	      r.echo == m.msgnum);
	CHECK(!(keys.flags & OTAR_F_NEXT) && !tek[78].used && keys.ks_active == 4 && keys.kid_active[0] == 77);
	// Played back: not answered as DROPPED again
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, replay, wn);
	run(1000);
	CHECK(out_n == before || (last_out(&r) && r.result == OTAR_ACK_MSGNUM));
	// Not held (any more): DROPPED all the same; the active keyset: OLD (too late)
	withdraw_msg(&m, 5, 78);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_DROPPED);
	withdraw_msg(&m, 4, 77);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 4 && tek[77].used);
	// From a member (rank 0 in the roster): not answered
	roster_add(PEER_ID, 0, peer_pub);
	before = out_n;
	withdraw_msg(&m, 5, 78);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(1000);
	CHECK(out_n == before);
}

// The engine net control 1, the test a member
static uint32_t cut_of(void)
{
	return (uint32_t)live.otar_cut[0] << 8 | live.otar_cut[1];
}

static void ack_rekey(uint32_t keyset, const otar_msg_t *sent, uint8_t result, uint8_t *buf)
{
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.keyset = keyset;
	m.ckr = 1;
	m.result = result;
	m.echo = sent->msgnum;
	(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, sent->tek, 32, m.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
}

static void test_planned_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	out_n = 0;	// the test's outbox holds 16 messages: the ones the member's test left don't count here
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	ui_rekey_view_t rv;
	// Nothing planned: nothing to move or cancel
	CHECK(ui_svc_net_move(v_now(), 60) == UI_NET_NO_NEXT && ui_svc_net_cancel_change(v_now()) == UI_NET_NO_NEXT);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5 && r.changeover == 0);
	uint8_t kid = r.kid;
	ack_rekey(5, &r, OTAR_ACK_STORED, buf);
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && !rv.cancel && rv.done == 1);

	// Move the change to an hour from now: this radio's next moved, the member sent the REKEY again with it
	uint32_t want = v_now()->otar.now_min + 60u;
	CHECK(ui_svc_net_move(v_now(), 60) == UI_NET_OK);
	CHECK(keys.changeover == want && (keys.flags & OTAR_F_OWN_CLOCK));
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.done == 0 && rv.changeover == want);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5 && r.kid == kid && r.changeover == want &&
	      (r.flags & OTAR_RK_CLOCK));
	ack_rekey(5, &r, OTAR_ACK_HELD, buf);
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.done == 1);

	// Cancel the change: this radio's next and its key gone, the withdrawn keyset kept, WITHDRAW to the member
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	CHECK(!(keys.flags & OTAR_F_NEXT) && !tek[kid].used && keys.ks_active == 4 && cut_of() == 5 && live.otar_cut_kid == kid);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_NO_NEXT);	// once
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.cancel && rv.done == 0);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_WITHDRAW && r.keyset == 5 && r.kid == kid);
	// An ACK HELD (a late answer to the REKEY) doesn't count; DROPPED does, and the run ends
	otar_msg_t a;
	memset(&a, 0, sizeof a);
	a.keyset = 5;
	a.ckr = 1;
	a.result = OTAR_ACK_DROPPED;
	a.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &a, buf));
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);

	// The member, off during the cancel run, says HELLO still holding keyset 5 next: WITHDRAW it
	otar_msg_t h;
	memset(&h, 0, sizeof h);
	h.keyset = 4;
	h.next_keyset = 5;
	h.flags = 1;
	run(3000);
	out_n = 0;
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(2000);
	CHECK(out_n > before && last_out(&r) && r.type == OTAR_WITHDRAW && r.keyset == 5 && r.kid == kid);
	// Holding another next keyset: an ACK CURRENT, no WITHDRAW
	memset(&h, 0, sizeof h);
	h.keyset = 4;
	h.next_keyset = 6;
	h.flags = 1;
	run(130000);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);

	// The next rekey numbers its keyset past the withdrawn one: 6, this radio's next keyset too
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 6 && keys.ks_next == 6);
	// Cancelled with the member not answering: a new Rekey now replaces the cancel run at once
	ack_rekey(6, &r, OTAR_ACK_STORED, buf);
	run(500);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK && cut_of() == 6);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_WITHDRAW && r.keyset == 6);
	run(ACK_WAIT_TEST_MS);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 7 && keys.ks_next == 7);
	// Leaving the net forgets the withdrawn keyset
	ui_svc_net_leave(v_now());
	CHECK(cut_of() == 0 && live.otar_cut_kid == 0);
}

// ===================== radio silence (radio-silence.md 3): a reply is dropped, only what the user starts goes
#if CONFIG_RADIO_SILENCE
static void test_silence_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	radio_silence_flag = true;
	out_n = 0;
	// The automatic HELLO at start waits
	run(25000);
	CHECK(out_n == 0);
	// A REKEY is taken (the radio keeps up with the net) but not ACKed; a ZEROIZE wipes without its ACK
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	rekey_msg(&m, 5, 78, 0x55, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(out_n == 0 && keys.ks_next == 5 && keys.kid_next[0] == 78);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &m, buf));
	run(1000);
	CHECK(out_n == 0);
	// The user's Request keys goes
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	// Silence ends: the radio answers again
	radio_silence_flag = false;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &m, buf));
	run(1000);
	CHECK(out_n > 1 && last_out(&r) && r.type == OTAR_ACK);
	// Remote wipe under silence: the keys go, no ACK
	radio_silence_flag = true;
	live.otar_wipe = 1;
	saved = live;
	wipes = 0;
	int before = out_n;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(2000);
	CHECK(wipes == 1 && out_n == before);
	radio_silence_flag = false;
}

static void test_silence_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	radio_silence_flag = true;
	out_n = 0;
	// A member's HELLO (behind, up to date): no answer of any kind
	memset(&m, 0, sizeof m);
	m.keyset = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	run(3000);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(out_n == 0);
	// The user's Rekey now goes, and so do its retries
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5);
	run(90000);
	CHECK(out_n >= 2 && last_out(&r) && r.type == OTAR_REKEY);
	radio_silence_flag = false;
	// Silence ends: a HELLO is answered again
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	run(130000);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(out_n >= 1);
}
// A scheduled rekey is the user's own: under radio silence it goes, and so does its CHANGEOVER at the changeover
static void test_silence_sched(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	radio_silence_flag = true;
	uint32_t due = v_now()->otar.now_min;
	live.otar_sched = 1;
	live.otar_sched_at[0] = (uint8_t)(due >> 16);
	live.otar_sched_at[1] = (uint8_t)(due >> 8);
	live.otar_sched_at[2] = (uint8_t)due;
	saved = live;
	out_n = 0;
	run(15000);
	int rekeys = 0;
	for (int i = 0; i < out_n; i++)
		rekeys += out_open(i, &r) && r.type == OTAR_REKEY && r.keyset == 5;
	CHECK(rekeys >= 1);
	// The member ACKs; the clocks change the net over: CHANGEOVER to the talkgroup all the same
	CHECK(last_out(&r) && r.type == OTAR_REKEY);
	ack_rekey(5, &r, OTAR_ACK_STORED, buf);
	run(500);
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	(void)otar_change_over(&keys);
	out_n = 0;
	run(10000);
	int co = 0;
	for (int i = 0; i < out_n; i++)
		co += outbox[i].group && outbox[i].m[2] == OTAR_CHANGEOVER;
	CHECK(co >= 1);
	view.dmr.target_id = 0;
	radio_silence_flag = false;
	live.otar_sched = 0;
	memset(live.otar_sched_at, 0, sizeof live.otar_sched_at);
	saved = live;
}

// A schedule in hours: the rekey when due, its changeover a quarter of the way to the next (15 min of an hour), the next
// due an hour on
static void test_sched_hourly(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	otar_msg_t r;
	uint32_t due = v_now()->otar.now_min;
	live.otar_sched = OTAR_SCHED_HOURS | 1u;
	live.otar_sched_at[0] = (uint8_t)(due >> 16);
	live.otar_sched_at[1] = (uint8_t)(due >> 8);
	live.otar_sched_at[2] = (uint8_t)due;
	saved = live;
	out_n = 0;
	run(15000);
	int rekeys = 0;
	uint32_t co = 0;
	for (int i = 0; i < out_n; i++)
		if (out_open(i, &r) && r.type == OTAR_REKEY && r.keyset == 5) {
			rekeys++;
			co = r.changeover;
		}
	CHECK(rekeys >= 1);
	uint32_t now = v_now()->otar.now_min;
	CHECK(co >= now + 14u && co <= now + 15u);
	uint32_t next = ((uint32_t)live.otar_sched_at[0] << 16) | ((uint32_t)live.otar_sched_at[1] << 8) |
			live.otar_sched_at[2];
	CHECK(next >= now + 59u && next <= now + 60u);
	live.otar_sched = 0;
	memset(live.otar_sched_at, 0, sizeof live.otar_sched_at);
	saved = live;
}
#endif

// ===================== the second review (2026-11-27): cancel and move, made safe
static int count_type(uint8_t type)
{
	int k = 0;
	otar_msg_t r;
	for (int i = 0; i < out_n; i++)
		k += out_open(i, &r) && r.type == type;
	return k;
}

static void drop_release(void)
{
	uint32_t v = drop_held;
	drop_held = 0xFFFFu;
	drop_mode = 0;
	if (v != 0xFFFFu)
		radio_req_otar(RADIO_OTAR_DROP_NEXT, v);
}

// After a take over (35's open point): a member that missed the old authority's removal answers the new one's REKEY
// "ROSTER". The take over's entry goes to the net, the key again after it; asked once more, it is refused
static void roster_revoke(uint32_t id);
static void test_takeover_roster(void)
{
	uint8_t buf[OTAR_MSG_MAX], pub[32], km[32];
	uint32_t nc1;
	otar_msg_t r;
	otar_member_t e;
	setup(2);
	other_member(5, &nc1, pub, km);
	roster_add(nc1, 1, pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	roster_revoke(nc1);	// taken over: this radio is the authority now
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	drop_mode = 0;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 60) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 5);
	ack_rekey(5, &r, OTAR_ACK_ROSTER, buf);
	run(5000);
	// The take over's entry: the old authority, revoked
	bool told = false;
	for (int i = 0; i < out_n; i++) {
		otar_msg_t q, a;
		if (out_open(i, &q) && q.type == OTAR_ROSTER && otar_member_unpack(q.rec, OTAR_ROSTER_REC, &e)) {
			told |= e.id == nc1 && (e.flags & OTAR_M_REVOKED);
			memset(&a, 0, sizeof a);	// the member stores it (its user is asked about the take over)
			a.result = OTAR_ACK_ASKED;
			a.echo = q.msgnum;
			deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &a, buf));
			run(500);
		}
	}
	CHECK(told);
	// ... then the key again
	int seen = out_n;
	run(25000);
	bool again = false;
	for (int i = seen; i < out_n; i++)
		again |= out_open(i, &r) && r.type == OTAR_REKEY && r.keyset == 5;
	CHECK(again);
	// Asked again: refused, no second roster
	ack_rekey(5, &r, OTAR_ACK_ROSTER, buf);
	seen = out_n;
	run(5000);
	int ros = 0;
	for (int i = seen; i < out_n; i++) {
		otar_msg_t q;
		ros += out_open(i, &q) && q.type == OTAR_ROSTER;
	}
	CHECK(ros == 0);
	uint32_t id;
	uint8_t state, t;
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &t) && id == PEER_ID && state == UI_RK_REFUSED);
}

static void nc_with_next(uint16_t mins, otar_msg_t *sent, uint8_t *buf)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	drop_mode = 0;
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), mins) == UI_NET_OK);
	run(3000);
	CHECK(last_out(sent) && sent->type == OTAR_REKEY && sent->keyset == 5);
	ack_rekey(5, sent, OTAR_ACK_STORED, buf);
	run(500);
}

static void test_review2_nc(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r, a;
	ui_rekey_view_t rv;

	// A cancel run stays open past the withdrawn changeover, so a member on air that missed it is still told before
	// its clock would change it over; its tries back off (1, 2, 5, 15 minutes)
	nc_with_next(60, &r, buf);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	out_n = 0;
	for (int i = 0; i < 30; i++)
		run(60000);	// 30 minutes, the member silent
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.cancel);
	int tries = count_type(OTAR_WITHDRAW);
	CHECK(tries >= 3 && tries <= 7);
	for (int i = 0; i < 40; i++)
		run(60000);	// past the changeover (60 min) and its 5 min spare
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);

	// Not within 2 minutes of the changeover by the clocks
	nc_with_next(5, &r, buf);
	run(4u * 60000u);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_TOO_LATE);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && !rv.cancel);

	// This radio's own drop lost: asked again until made
	nc_with_next(60, &r, buf);
	drop_mode = 1;
	drop_asks = 0;
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	CHECK(keys.flags & OTAR_F_NEXT);	// the first request lost
	run(5000);
	CHECK(drop_asks >= 2 && !(keys.flags & OTAR_F_NEXT));

	// Too late on this radio (it changed over before its drop was made): the cancel becomes the key sent flagged now,
	// the withdrawn number forgotten
	nc_with_next(60, &r, buf);
	drop_mode = 3;
	uint8_t kid = r.kid;
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	(void)otar_change_over(&keys);	// its clock, first
	out_n = 0;
	run(5000);
	CHECK(last_out(&a) && a.type == OTAR_REKEY && a.keyset == 5 && a.kid == kid && (a.flags & OTAR_RK_NOW));
	CHECK(live.otar_cut[0] == 0 && live.otar_cut[1] == 0);
	CHECK(count_type(OTAR_WITHDRAW) == 0);
	drop_mode = 0;
	ack_rekey(5, &a, OTAR_ACK_HELD, buf);
	run(1000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);

	// A scheduled rekey doesn't replace a cancel run; Rekey now does, once its run exists
	nc_with_next(60, &r, buf);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	uint32_t due = v_now()->otar.now_min;
	live.otar_sched = 1;
	live.otar_sched_at[0] = (uint8_t)(due >> 16);
	live.otar_sched_at[1] = (uint8_t)(due >> 8);
	live.otar_sched_at[2] = (uint8_t)due;
	saved = live;
	run(15000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.cancel);
	live.otar_sched = 0;
	memset(live.otar_sched_at, 0, sizeof live.otar_sched_at);
	saved = live;

	// A failed send is its own job's: a LOCATE that fails while a REKEY's ACK is awaited leaves the REKEY waiting
	nc_with_next(0, &r, buf);
	CHECK(ui_svc_net_move(v_now(), 60) == UI_NET_OK);
	run(3000);	// the REKEY again, its ACK awaited
	CHECK(last_out(&r) && r.type == OTAR_REKEY);
	CHECK(ui_svc_net_locate(v_now(), PEER_ID) == UI_NET_OK);
	send_state = OTAR_SEND_FAILED;
	run(1500);
	send_state = OTAR_SEND_SENT;
	uint32_t id;
	uint8_t state, t2;
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &t2) && state == UI_RK_SENT);

	// After a move, an ACK of the REKEY sent before it never counts, even while another request makes ACKs wanted
	nc_with_next(0, &r, buf);
	uint32_t old = r.msgnum;
	CHECK(ui_svc_net_inventory(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(ui_svc_net_move(v_now(), 60) == UI_NET_OK);
	memset(&a, 0, sizeof a);
	a.keyset = 5;
	a.ckr = 1;
	a.result = OTAR_ACK_STORED;
	a.echo = old;
	(void)kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, r.tek, 32, a.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &a, buf));
	run(300);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &t2) && state != UI_RK_OK);

	// Only net control 1 cancels: a backup net control is refused
	nc_with_next(60, &r, buf);
	uint32_t nc1;
	uint8_t nc1_pub[32], nc1_km[32];
	other_member(5, &nc1, nc1_pub, nc1_km);
	roster_add(nc1, 1, nc1_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_NOT_FIRST);
}

// The member's side: DROPPED only once the drop is made; OLD when its clock got there first; WITHDRAW from net control
// 1 only; an INVENTORY's answers apart from a REKEY's ACK; a changeover past 24 bits refused
static void test_review2_member(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	drop_mode = 0;
	run(25000);
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_CLOCK);
	m.changeover = v_now()->otar.now_min + 60u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(keys.ks_next == 5);

	// Held: no answer yet; made: DROPPED
	drop_mode = 2;
	out_n = 0;
	withdraw_msg(&m, 5, 78);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(1000);
	CHECK(out_n == 0);
	drop_release();
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.result == OTAR_ACK_DROPPED && r.echo == m.msgnum);

	// The clock first: the drop comes too late, the answer is OLD
	rekey_msg(&m, 6, 79, 0x66, OTAR_RK_CLOCK);
	m.changeover = v_now()->otar.now_min + 60u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(keys.ks_next == 6);
	drop_mode = 2;
	out_n = 0;
	withdraw_msg(&m, 6, 79);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WITHDRAW, &m, buf));
	run(500);
	(void)otar_change_over(&keys);
	drop_release();
	run(3000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 6);

	// A changeover past the radio's 24 bits: refused
	rekey_msg(&m, 7, 80, 0x77, OTAR_RK_CLOCK);
	m.changeover = 0x1000000u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && !(keys.flags & OTAR_F_NEXT));

	// INVENTORY, then a REKEY before its second answer: each ACK echoes its own message, the REKEY's its own keyset
	rekey_msg(&m, 7, 80, 0x77, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(keys.ks_next == 7);
	out_n = 0;
	otar_msg_t inv;
	memset(&inv, 0, sizeof inv);
	inv.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_INVENTORY, &inv, buf));
	rekey_msg(&m, 8, 81, 0x88, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(3000);
	uint8_t k8[3];
	kcv_of(0x88, k8);
	bool rk_ok = true, inv_ok = true;
	int rk_n = 0, inv_n = 0;
	for (int i = 0; i < out_n; i++) {
		if (!out_open(i, &r) || r.type != OTAR_ACK)
			continue;
		if (r.echo == m.msgnum) {
			rk_n++;
			rk_ok &= r.keyset == 8 && memcmp(r.kcv, k8, 3) == 0;
		} else if (r.echo == inv.msgnum) {
			inv_n++;
			inv_ok &= r.keyset == 6 || r.keyset == 7;
		}
	}
	CHECK(rk_n == 1 && rk_ok && inv_n >= 1 && inv_ok);

	// WITHDRAW from a backup net control (not net control 1): not answered, nothing dropped
	uint32_t nc2;
	uint8_t nc2_pub[32], nc2_km[32];
	other_member(6, &nc2, nc2_pub, nc2_km);
	roster_add(nc2, 2, nc2_pub);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.rank = 2;
	m.msgnum = 500;
	m.keyset = 8;
	m.kid = 81;
	otar_addr_t a2 = { nc2, ENGINE_ID };
	int wn = otar_withdraw_build(buf, &a2, nc2_km, &m);
	deliver(nc2, ENGINE_ID, false, buf, wn);
	run(2000);
	CHECK(out_n == 0 && keys.ks_next == 8);
}

#if CONFIG_RADIO_SILENCE
// Request keys under radio silence: a few HELLOs only, as no answer comes under it
static void test_review2_silence(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	radio_silence_flag = true;
	run(25000);
	out_n = 0;
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	for (int i = 0; i < 120; i++)
		run(60000);	// two hours
	CHECK(count_type(OTAR_HELLO) == 3);
	radio_silence_flag = false;
}
#endif

// ===================== asking for keys on voice it can't decrypt (otar.md 30): the engine a member
// A call heard under key ID kid that the radio couldn't play (the call stack's count, through the radio view)
static void key_missed(uint8_t kid)
{
	view.dmr.key_missed++;
	view.dmr.key_missed_alg = DMR_AES_ALG_AES256;
	view.dmr.key_missed_kid = kid;
}

// The net control's ACK of the engine's last HELLO: up to date
static void hello_up_to_date(void)
{
	otar_msg_t r, m;
	uint8_t buf[OTAR_MSG_MAX];
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
}

// Its net control's answer to the HELLO just sent: held for approval (otar.md 46)
static void hello_held(void)
{
	otar_msg_t r, m;
	uint8_t buf[OTAR_MSG_MAX];
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_APPROVAL;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
}

static void test_auto_request(void)
{
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	view.ch.mode = RADIO_MODE_DMR;	// on the channel whose keys it manages (system 0)
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	run(25000);		// the HELLO at start, answered
	hello_up_to_date();
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_CURRENT);
	out_n = 0;

	// The net's voice under key 90, which it doesn't hold: one HELLO, shown as asking (after this radio's own wait,
	// its slot among the roster's two: not in the instant every other member asks too)
	uint32_t j = jit(2);
	key_missed(90);
	run(1000 + j);
	CHECK(count_type(OTAR_HELLO) == 1 && out_n == 1);
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_ASKING);
	// ... unanswered: the HELLO's own retries, a minute on, and no more for further calls meanwhile
	key_missed(90);
	run(61000 + j);
	CHECK(count_type(OTAR_HELLO) == 2);
	hello_up_to_date();
	// Again within 3 minutes of the first: none
	key_missed(90);
	run(1000 + j);
	CHECK(count_type(OTAR_HELLO) == 2);
	// Past them: none yet: the gap doubles with each ask no key came of (6 minutes after the first)
	run(120000);
	key_missed(90);
	run(1000 + j);
	CHECK(count_type(OTAR_HELLO) == 2);
	run(180000);
	key_missed(90);
	run(1000 + j);
	CHECK(count_type(OTAR_HELLO) == 3);
	// ... left unanswered: its retry a minute on; past 3 minutes a further call while it is still pending asks nothing
	run(61000 + j);
	CHECK(count_type(OTAR_HELLO) == 4);
	run(121000);
	key_missed(90);
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	hello_up_to_date();
	run(181000);
	// Under a key it holds (a call it couldn't play for another reason): none
	key_missed(77);
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	// Another algorithm: none
	view.dmr.key_missed++;
	view.dmr.key_missed_alg = 0x21;
	view.dmr.key_missed_kid = 90;
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	// On another channel (not the managed system's): none
	view.ch.system = 3;
	key_missed(90);
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	view.ch.system = 0;
#if CONFIG_RADIO_SILENCE
	// Under radio silence: none, nor once it ends (the call was heard under it)
	radio_silence_flag = true;
	key_missed(90);
	run(1000);
	radio_silence_flag = false;
	run(60000);
	CHECK(count_type(OTAR_HELLO) == 4);
#endif
	// Not managing keys: none
	otar_stop(&keys);
	key_missed(90);
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	// ... nor later: managing keys again, nothing goes until such a call is heard again, which asks
	otar_start(&keys, 0, 77);
	keys.ks_active = 4;
	run(1000);
	CHECK(count_type(OTAR_HELLO) == 4);
	run(600000);	// past the 12 minutes after the second ask
	key_missed(90);
	run(1000 + j);
	CHECK(count_type(OTAR_HELLO) == 5);

	// A net control: none
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	keys.ks_active = 4;
	run(3000);
	out_n = 0;
	key_missed(90);
	run(30000);
	CHECK(out_n == 0);
	memset(&view.ch, 0, sizeof view.ch);
}

// ===================== Check all members (otar.md 30): the engine net control 1, the test its members
// The engine's message i to member id, opened under that pair's MAC key
static bool open_to(int i, uint32_t id, const uint8_t km[32], otar_msg_t *r)
{
	otar_addr_t a = { ENGINE_ID, id };
	return i >= 0 && i < out_n && outbox[i].dst == id && otar_open(outbox[i].m, outbox[i].len, &a, NULL, km, r);
}

// Member id's ACK of an INVENTORY (echo) for one keyset
static void inv_answer(uint32_t id, const uint8_t km[32], uint32_t echo, uint8_t result, uint32_t keyset,
		       const uint8_t kcv[3])
{
	otar_msg_t m;
	uint8_t buf[OTAR_MSG_MAX];
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	m.ckr = 1;
	m.result = result;
	m.keyset = keyset;
	m.echo = echo;
	if (kcv != NULL)
		memcpy(m.kcv, kcv, 3);
	otar_addr_t a = { id, ENGINE_ID };
	deliver(id, ENGINE_ID, false, buf, otar_ack_build(buf, &a, km, &m));
}

static int rc_asking(void)
{
	int k = 0;
	ui_rc_member_t m;
	for (uint16_t i = 0; ui_svc_net_rollcall_member(i, &m); i++)
		k += m.state == UI_RC_ASKING;
	return k;
}

static bool rc_of(uint32_t id, ui_rc_member_t *out)
{
	for (uint16_t i = 0; ui_svc_net_rollcall_member(i, out); i++)
		if (out->id == id)
			return true;
	return false;
}

static void test_rollcall(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	uint32_t ids[4];
	uint8_t pubs[4][32], kms[4][32];
	ids[0] = PEER_ID;
	memcpy(pubs[0], peer_pub, 32);
	memcpy(kms[0], kmac, 32);
	roster_add(PEER_ID, 0, peer_pub);
	for (int k = 1; k < 4; k++) {
		other_member(k, &ids[k], pubs[k], kms[k]);
		roster_add(ids[k], 0, pubs[k]);
	}
	otar_member_t rv;	// the fourth revoked: never asked
	CHECK(otar_roster_find(ids[3], &rv));
	rv.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&rv));
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	CHECK(otar_set_next(&keys, 1, 78, 0, false));	// a next keyset, 5, here
	keys.ks_next = 5;
	tek[78].used = true;
	memset(tek[78].k, 0x78, 32);
	uint8_t kcv4[3], kcv5[3], kcv_x[3];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[77].k, 32, kcv4));
	kcv_of(0x78, kcv5);
	kcv_of(0x31, kcv_x);
	run(3000);
	out_n = 0;

	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_BUSY);		// running: not started again
	CHECK(ui_svc_net_inventory(v_now(), PEER_ID) == UI_NET_BUSY);	// one INVENTORY at a time
	ui_rc_view_t cv;
	ui_svc_net_rollcall_view(&cv);
	CHECK(cv.on && !cv.done && cv.members == 3 && cv.ok == 0);
	// One in flight: the first member asked, unanswered for 15 s, and no one else
	run(15000);
	int inv = 0;
	otar_msg_t r;
	for (int i = 0; i < out_n; i++)
		for (int k = 0; k < 4; k++)
			inv += open_to(i, ids[k], kms[k], &r) && r.type == OTAR_INVENTORY;
	CHECK(inv == 1 && rc_asking() == 1);

	// The first on the roster doesn't answer at all (asked 3 times); the second answers its active keyset, 3 (behind);
	// the third its active and next keysets, both this radio's (OK, next 5)
	int asked[4] = { 0 }, order[16], on = 0, seen = 0, most = 0;
	for (int step = 0; step < 600 && cv.on; step++) {
		for (; seen < out_n; seen++) {
			for (int k = 0; k < 4; k++) {
				if (!open_to(seen, ids[k], kms[k], &r) || r.type != OTAR_INVENTORY)
					continue;
				asked[k]++;
				if (on < 16)
					order[on++] = k;
				if (k == 2) {
					inv_answer(ids[2], kms[2], r.msgnum, OTAR_ACK_HELD, 4, kcv4);
					inv_answer(ids[2], kms[2], r.msgnum, OTAR_ACK_HELD, 5, kcv5);
				} else if (k == 1) {
					inv_answer(ids[1], kms[1], r.msgnum, OTAR_ACK_HELD, 3, kcv_x);
				}
			}
		}
		run(500);
		int a = rc_asking();
		most = a > most ? a : most;
		ui_svc_net_rollcall_view(&cv);
	}
	CHECK(!cv.on && cv.done && cv.members == 3 && cv.ok == 1);
	CHECK(asked[0] == 3 && asked[1] == 1 && asked[2] == 1 && asked[3] == 0 && most == 1);
	// Each member asked once before one is asked again (the first, unanswered, not again at once)
	CHECK(on >= 3 && order[0] != order[1] && order[1] != order[2] && order[0] != order[2]);
	ui_rc_member_t mr;
	CHECK(rc_of(ids[2], &mr) && mr.state == UI_RC_OK && mr.keyset == 4 && mr.next == 5);
	CHECK(rc_of(ids[1], &mr) && mr.state == UI_RC_BEHIND && mr.keyset == 3);
	CHECK(rc_of(ids[0], &mr) && mr.state == UI_RC_NO_ANSWER);
	CHECK(!rc_of(ids[3], &mr));
	// Done: the answers stay; Ask its keys goes again
	run(60000);
	ui_svc_net_rollcall_view(&cv);
	CHECK(cv.done && cv.ok == 1);
	CHECK(ui_svc_net_inventory(v_now(), PEER_ID) == UI_NET_OK);
	run(21000);

	// Started again once done: every member waiting, then asked again. The first holds its active keyset alone (OK, no
	// next); the second keyset 4 under another key; the third manages no keys
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	ui_svc_net_rollcall_view(&cv);
	CHECK(cv.on && cv.ok == 0);
	CHECK(rc_of(ids[0], &mr) && (mr.state == UI_RC_WAIT || mr.state == UI_RC_ASKING));
	memset(asked, 0, sizeof asked);
	seen = out_n;
	for (int step = 0; step < 600 && cv.on; step++) {
		for (; seen < out_n; seen++) {
			for (int k = 0; k < 4; k++) {
				if (!open_to(seen, ids[k], kms[k], &r) || r.type != OTAR_INVENTORY)
					continue;
				asked[k]++;
				if (k == 0)
					inv_answer(ids[0], kms[0], r.msgnum, OTAR_ACK_HELD, 4, kcv4);
				else if (k == 1)
					inv_answer(ids[1], kms[1], r.msgnum, OTAR_ACK_HELD, 4, kcv_x);
				else if (k == 2)
					inv_answer(ids[2], kms[2], r.msgnum, OTAR_ACK_NOT_MANAGED, 0, NULL);
			}
		}
		run(500);
		ui_svc_net_rollcall_view(&cv);
	}
	CHECK(!cv.on && cv.ok == 1 && asked[0] == 1 && asked[1] == 1 && asked[2] == 1);
	CHECK(rc_of(ids[0], &mr) && mr.state == UI_RC_OK && mr.keyset == 4 && mr.next == 0);
	CHECK(rc_of(ids[1], &mr) && mr.state == UI_RC_OTHER && mr.keyset == 4);
	CHECK(rc_of(ids[2], &mr) && mr.state == UI_RC_NO_KEYS);

#if CONFIG_RADIO_SILENCE
	// Under radio silence: the user started it, so it goes
	radio_silence_flag = true;
	out_n = 0;
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	run(1000);
	inv = 0;
	for (int i = 0; i < out_n; i++)
		for (int k = 0; k < 4; k++)
			inv += open_to(i, ids[k], kms[k], &r) && r.type == OTAR_INVENTORY;
	CHECK(inv == 1);
	radio_silence_flag = false;
#endif

	// Alongside a rekey run: one awaited answer at a time. The run's REKEYs wait while the check's INVENTORY is
	// awaited, and go between two of them (until 2026-11-29 they went into its answer)
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	for (int k = 1; k < 3; k++)
		roster_add(ids[k], 0, pubs[k]);
	otar_start(&keys, 0, 77);
	keys.ks_active = 4;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	run(1000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	int rekeys = 0;
	inv = 0;
	for (int i = 0; i < out_n; i++)
		for (int k = 0; k < 3; k++) {
			rekeys += outbox[i].dst == ids[k] && outbox[i].m[2] == OTAR_REKEY;	// its type, in the clear
			inv += open_to(i, ids[k], kms[k], &r) && r.type == OTAR_INVENTORY;
		}
	CHECK(rekeys == 0 && inv == 1);
	run(60000);
	for (int i = 0; i < out_n; i++)
		for (int k = 0; k < 3; k++)
			rekeys += outbox[i].dst == ids[k] && outbox[i].m[2] == OTAR_REKEY;
	CHECK(rekeys >= 1);
	// Leaving the net forgets it
	ui_svc_net_leave(v_now());
	run(1000);
	ui_svc_net_rollcall_view(&cv);
	CHECK(!cv.on && !cv.done && cv.members == 0);
}

// ===================== after the review of 2026-11-28 (otar.md 31): a second member, and a restart
// Net control 1 with two members, the test's radio (first in a run) and member b, on keyset 4
static void nc_two(uint32_t *b, uint8_t b_km[32])
{
	uint8_t b_pub[32];
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, b, b_pub, b_km);
	roster_add(*b, 0, b_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	drop_mode = 0;
	run(3000);
	out_n = 0;
}

// The messages of one type sent to radio id (by the header: a REKEY to member b can't be opened without its UKEK),
// and the last one's message number
static int raw_to(uint32_t id, uint8_t type)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += !outbox[i].group && outbox[i].dst == id && outbox[i].m[2] == type;
	return k;
}

static uint32_t raw_num(uint32_t id, uint8_t type)
{
	for (int i = out_n - 1; i >= 0; i--)
		if (!outbox[i].group && outbox[i].dst == id && outbox[i].m[2] == type)
			return (uint32_t)outbox[i].m[5] << 24 | (uint32_t)outbox[i].m[6] << 16 | (uint32_t)outbox[i].m[7] << 8 |
			       outbox[i].m[8];
	return 0;
}

// The last REKEY (or WITHDRAW) to the test's radio, opened
static bool last_of(uint8_t type, otar_msg_t *r)
{
	for (int i = out_n - 1; i >= 0; i--)
		if (out_open(i, r) && r->type == type)
			return true;
	return false;
}

static void roster_revoke(uint32_t id)
{
	otar_member_t m;
	CHECK(otar_roster_find(id, &m));
	m.flags |= OTAR_M_REVOKED;
	CHECK(otar_roster_put(&m));
}

// A run by hand on keyset 5: the test's radio has the key, member b was sent it once and didn't answer. The key's
// check value into kcv
static void run_half_done(uint32_t b, uint16_t mins, otar_msg_t *r, uint8_t kcv[3], uint8_t *buf)
{
	CHECK(ui_svc_net_rekey(v_now(), mins) == UI_NET_OK);
	run(5000);
	CHECK(last_of(OTAR_REKEY, r) && r->keyset == 5);
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, r->tek, 32, kcv));
	CHECK(raw_to(b, OTAR_REKEY) == 0);	// one member at a time
	ack_rekey(5, r, OTAR_ACK_STORED, buf);
	run(3000);
	CHECK(raw_to(b, OTAR_REKEY) == 1);
}

// The times (seconds from the run's first) of the REKEYs to member b over the next secs seconds, at most n of them;
// how many. A tick of 1 s, the outbox emptied as it goes
static int rekey_times_to(uint32_t b, uint32_t t0, uint32_t secs, uint32_t *at, int n)
{
	int k = 0;
	out_n = 0;
	for (uint32_t s = 0; s < secs; s++) {
		run(1000);
		for (int i = 0; i < out_n; i++)
			if (!outbox[i].group && outbox[i].dst == b && outbox[i].m[2] == OTAR_REKEY && k < n)
				at[k++] = (outbox[i].at - t0) / 1000u;
		out_n = 0;
	}
	return k;
}

// A member that never answers (out of reach of the net's channel: the bench's soak of 2026-12-05) is tried again a
// minute on, then after 2, 4 and every 8 minutes: 4 REKEYs in an hourly rekey's 15 minutes to its changeover, not 12.
// Its ACK not coming (20 s each) and its REKEY not delivered (the transport fails it at once) back off alike
static void test_rekey_backoff(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	uint32_t b, at[8];
	uint8_t state, tries;
	otar_msg_t r;
	ui_rekey_view_t rv;

	// No ACK: each try waits 20 s for it, then the gap
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	uint32_t t0 = now_ms;	// b's first REKEY went within the last 3 s
	CHECK(rekey_times_to(b, t0, 897u, at, 8) == 3);	// 15 minutes from it: 3 more (was 11)
	// ~80 s (20 + 60), then 140 (20 + 120) and 260 (20 + 240) after each other
	CHECK(at[0] >= 75u && at[0] <= 82u);
	CHECK(at[1] - at[0] >= 138u && at[1] - at[0] <= 142u);
	CHECK(at[2] - at[1] >= 258u && at[2] - at[1] <= 262u);
	// Then every 8 minutes and 20 s, for as long as the run is open (the next two within 700 s)
	uint32_t more[4];
	int k = rekey_times_to(b, t0, 700u, more, 4);
	CHECK(k == 2 && more[1] - more[0] >= 498u && more[1] - more[0] <= 502u && more[0] - at[2] >= 498u &&
	      more[0] - at[2] <= 502u);
	uint32_t id;
	CHECK(ui_svc_net_rekey_member(1, &id, &state, &tries) && id == b && tries == 6u);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.done == 1);

	// Not delivered (the air queue's AIRQ_FAILED): the gap from the failure, no ACK wait
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);	// b's first REKEY handed over and delivered; no ACK
	t0 = now_ms;	// b's first REKEY went within the last 3 s
	send_state = OTAR_SEND_FAILED;
	CHECK(rekey_times_to(b, t0, 600u, at, 8) == 3);
	// 60 s after its ACK wait (20 s), then 120 and 240 after each failed send
	CHECK(at[0] >= 75u && at[0] <= 82u);
	CHECK(at[1] - at[0] >= 119u && at[1] - at[0] <= 121u);
	CHECK(at[2] - at[1] >= 239u && at[2] - at[1] <= 241u);
	k = rekey_times_to(b, t0, 1000u, more, 4);
	CHECK(k == 2 && more[0] - at[2] >= 479u && more[0] - at[2] <= 481u && more[1] - more[0] >= 479u &&
	      more[1] - more[0] <= 481u);
	send_state = OTAR_SEND_SENT;

	// A member lost to one collision still gets its retry a minute on
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	t0 = now_ms;
	CHECK(rekey_times_to(b, t0, 85u, at, 8) == 1 && at[0] >= 75u && at[0] <= 82u);
}

// A revoked radio never gets a REKEY (7.5): revoked while a run is open, by this radio or by another net control
static void test_revoke_in_run(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	uint32_t b, id;
	uint8_t state, tries;
	otar_msg_t r, m;
	otar_member_t e;
	ui_rekey_view_t rv;

	// Revoke during an open run: taken (it was "A rekey is running" until the changeover), the radio out of the run at
	// once, its entry to the net and to the radio itself while the run is still open
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	CHECK(ui_svc_net_revoke(v_now(), b) == UI_NET_OK);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1 && rv.done == 1);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && id == PEER_ID && !ui_svc_net_rekey_member(1, &id, &state, &tries));
	out_n = 0;
	for (int i = 0; i < 4; i++)
		run(60000);	// past the wait for its ACK and the retry a minute later
	CHECK(raw_to(b, OTAR_REKEY) == 0);
	CHECK(otar_roster_find(b, &e) && (e.flags & OTAR_M_REVOKED));
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) >= 1 && raw_to(b, OTAR_ROSTER) >= 1);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1 && rv.done == 1);
	// Its HELLO: dropped, no REKEY and no "up to date"
	out_n = 0;
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 4, 900, buf));
	run(3000);
	CHECK(sent_to(b) == 0);

	// Revoked by another net control during the run (its ROSTER stored here): no retry goes to it
	nc_two(&b, b_km);
	run_half_done(b, 0, &r, kcv, buf);
	roster_revoke(b);
	out_n = 0;
	for (int i = 0; i < 3; i++)
		run(60000);
	CHECK(raw_to(b, OTAR_REKEY) == 0);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1 && rv.done == 1);

	// ... nor at its HELLO, which got the run's REKEY at once
	nc_two(&b, b_km);
	run_half_done(b, 0, &r, kcv, buf);
	roster_revoke(b);
	out_n = 0;
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 4, 901, buf));
	run(3000);
	CHECK(sent_to(b) == 0);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.members == 1);

	// Outside a run too: a revoked radio's HELLO isn't answered "up to date"
	nc_two(&b, b_km);
	roster_revoke(b);
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 4, 902, buf));
	run(3000);
	CHECK(sent_to(b) == 0);

	// A cancel run: no WITHDRAW to a radio revoked meanwhile (it is told nothing more), and the run ends on the others
	nc_two(&b, b_km);
	run_half_done(b, 0, &r, kcv, buf);
	inv_answer(b, b_km, raw_num(b, OTAR_REKEY), OTAR_ACK_STORED, 5, kcv);
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.members == 2 && rv.done == 2);
	roster_revoke(b);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	out_n = 0;
	run(30000);	// the WITHDRAW to the test's radio, its ACK waited for; then member b's turn
	CHECK(last_of(OTAR_WITHDRAW, &r) && raw_to(b, OTAR_WITHDRAW) == 0);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.cancel && rv.members == 1);
	out_n = 0;
	run(60000);	// the retry
	CHECK(last_of(OTAR_WITHDRAW, &r) && raw_to(b, OTAR_WITHDRAW) == 0);
	memset(&m, 0, sizeof m);
	m.keyset = 5;
	m.ckr = 1;
	m.result = OTAR_ACK_DROPPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);

	// The member before the one whose ACK is awaited revoked: the ACK still counts for the right member
	nc_two(&b, b_km);
	run_half_done(b, 0, &r, kcv, buf);
	CHECK(ui_svc_net_revoke(v_now(), PEER_ID) == UI_NET_OK);
	inv_answer(b, b_km, raw_num(b, OTAR_REKEY), OTAR_ACK_STORED, 5, kcv);
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.members == 1 && rv.done == 1);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && id == b && state == UI_RK_OK);

	// Silent revoke during a run: taken too, the radio out of the run, its throwaway key numbered above the run's
	nc_two(&b, b_km);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_of(OTAR_REKEY, &r) && r.keyset == 5);
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_OK);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1);
	out_n = 0;
	run(2000);
	CHECK(last_of(OTAR_REKEY, &r) && (r.flags & (OTAR_RK_NOW | OTAR_RK_DROP)) == (OTAR_RK_NOW | OTAR_RK_DROP) &&
	      r.keyset == 6);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.keyset = r.keyset;
	m.ckr = 1;
	m.echo = r.msgnum;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, r.tek, 32, m.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(30000);
	CHECK(ui_svc_net_silent_revoke_state(PEER_ID) == UI_SR_DONE);
	CHECK(otar_roster_find(PEER_ID, &e) && (e.flags & OTAR_M_REVOKED));
	// The run goes on to the other member, which is told of the revoke meanwhile; the radio itself is told nothing
	CHECK(raw_to(b, OTAR_REKEY) >= 1 && raw_to(b, OTAR_ROSTER) >= 1);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1 && raw_to(PEER_ID, OTAR_ROSTER) == 0);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1);
}

// Two revokes in a row with members out of reach: the second isn't refused for the minutes the first's roster run
// takes (found on the bench). It is stored at once (and out of any run), then told to the net by a run of its own
// after the first, the radio itself told too
static void test_revoke_queued(void)
{
	uint32_t b, c;
	uint8_t b_pub[32], b_km[32], c_pub[32], c_km[32];
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, b_pub, b_km);
	roster_add(b, 0, b_pub);
	other_member(2, &c, c_pub, c_km);
	roster_add(c, 0, c_pub);
	run(3000);
	out_n = 0;
	otar_member_t e;
	CHECK(ui_svc_net_revoke(v_now(), PEER_ID) == UI_NET_OK);
	CHECK(ui_svc_net_revoke(v_now(), b) == UI_NET_BUSY);	// the first's roster write still going (a moment)
	run(500);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(rv.on);
	CHECK(ui_svc_net_revoke(v_now(), b) == UI_NET_OK);	// during the first's run: taken
	run(500);
	CHECK(otar_roster_find(b, &e) && (e.flags & OTAR_M_REVOKED));	// stored at once
	CHECK(ui_svc_net_revoke(v_now(), b) == UI_NET_NO_MEMBER);
	// The first run (nobody answers: 3 tries 20 s apart for each): never to b, which isn't told until its own run
	run(60000);
	CHECK(raw_to(b, OTAR_ROSTER) == 0 && raw_to(c, OTAR_ROSTER) >= 1);
	run(600000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.done);
	CHECK(raw_to(b, OTAR_ROSTER) == 1);	// b's own run: Removed from the net (7.5), one try (it doesn't answer)
	int to_c = raw_to(c, OTAR_ROSTER);
	CHECK(to_c >= 2);			// both revokes told to c
	run(600000);
	CHECK(raw_to(c, OTAR_ROSTER) == to_c);	// and nothing more queued
}

// A net control restarted with revokes not told yet (found 2026-11-30: they waited in RAM, so a power cut left them
// stored here and never told). Each is marked in the roster, told after the restart, and the mark, which never goes
// over the air, cleared once its run is over
static void restart(void);
static void test_revoke_untold_restart(void)
{
	uint32_t b, c;
	uint8_t b_pub[32], b_km[32], c_pub[32], c_km[32];
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, b_pub, b_km);
	roster_add(b, 0, b_pub);
	other_member(2, &c, c_pub, c_km);
	roster_add(c, 0, c_pub);
	run(3000);
	otar_member_t e;
	CHECK(ui_svc_net_revoke(v_now(), PEER_ID) == UI_NET_OK);
	run(500);
	CHECK(ui_svc_net_revoke(v_now(), b) == UI_NET_OK);
	run(500);
	CHECK(otar_roster_find(b, &e) && e.flags == (OTAR_M_REVOKED | OTAR_M_UNTOLD));
	CHECK(otar_roster_find(PEER_ID, &e) && e.flags == (OTAR_M_REVOKED | OTAR_M_UNTOLD));
	// The power goes during the first run, nobody having answered
	run(10000);
	restart();
	out_n = 0;
	run(1200000);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) == 1 && raw_to(b, OTAR_ROSTER) == 1);	// each told: Removed from the net
	int to_c = raw_to(c, OTAR_ROSTER);
	CHECK(to_c >= 2);			// both revokes told to c
	CHECK(otar_roster_find(b, &e) && e.flags == OTAR_M_REVOKED);	// told: the mark cleared
	CHECK(otar_roster_find(PEER_ID, &e) && e.flags == OTAR_M_REVOKED);
	// The mark never went over the air: the entry the test's radio got says revoked alone
	otar_msg_t r;
	CHECK(last_of(OTAR_ROSTER, &r));
	otar_member_t got;
	CHECK(otar_member_unpack(r.rec, OTAR_ROSTER_REC, &got) && got.id == PEER_ID && got.flags == OTAR_M_REVOKED);
	run(600000);
	CHECK(raw_to(c, OTAR_ROSTER) == to_c);	// and nothing more
}

// The Net screen asks its net view many times a draw: the authority found from one walk and kept until the roster
// changes (found on the bench: a walk per member per ask kept the net control's UI task past the watchdog's 3 s)
static void test_view_walks(void)
{
	uint32_t b, c, d;
	uint8_t pub[32], km[32];
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, pub, km);
	roster_add(b, 0, pub);
	other_member(2, &c, pub, km);
	roster_add(c, 2, pub);
	other_member(3, &d, pub, km);
	roster_add(d, 0, pub);
	run(1000);
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(nv.senior);
	kv_walks = 0;
	for (int i = 0; i < 20; i++)
		ui_svc_net_view(&nv);
	CHECK(nv.senior && kv_walks == 0);
	// A roster change: walked again, once
	otar_member_t e;
	CHECK(otar_roster_find(c, &e));
	e.rank = 1;
	CHECK(otar_roster_put(&e));
	kv_walks = 0;
	ui_svc_net_view(&nv);
	CHECK(kv_walks <= 2);
	ui_svc_net_view(&nv);
	CHECK(kv_walks <= 2);
	// ... and none after a while either: kept at most 2 s, then walked again
	run(2500);
	kv_walks = 0;
	ui_svc_net_view(&nv);
	ui_svc_net_view(&nv);
	CHECK(kv_walks <= 1);
}

// A net just started (found on the bench, 2026-11-29): the net control's first Rekey turns key updates on, on an AES
// channel on the net's key, and runs; a member told "not managed" keeps asking, more slowly, instead of stopping
static void test_new_net_keys(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	// The member: its HELLO answered "not managed", then asked again a minute on
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	otar_start(&keys, 0, 77);
	out_n = 0;
	run(25000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_NOT_MANAGED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(nv.hello == UI_HELLO_ASKING);
	out_n = 0;
	run(70000);
	int hellos = 0;
	for (int i = 0; i < out_n; i++)
		hellos += out_open(i, &r) && r.type == OTAR_HELLO;
	CHECK(hellos >= 1);

	// The net control: key updates off. On a plain channel Rekey still says so; on an AES channel on the net's key it
	// starts them under the channel's key ID, then the run goes to the member
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_stop(&keys);
	memset(&view.ch, 0, sizeof view.ch);
	view.ch.mode = RADIO_MODE_DMR;
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_NOT_MANAGED);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.aes_ref = 2;	// key ID 1: CKR 2, not the net's
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_NOT_MANAGED);
	view.ch.aes_ref = 78;
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(otar_on(&keys) && keys.kid_active[0] == 77);
	ui_rekey_view_t rv;
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) >= 1);
	memset(&view.ch, 0, sizeof view.ch);
}

// The roster to a member just added: not the revoked members' entries, each a message and a minute of tries through a
// repeater (found on air 2026-11-30). A revoked net control's still goes. And the run's result leaves the Net screen
// after an hour, showing its age till then
static void test_join_run_skips_revoked(void)
{
	uint32_t b, c, d;
	uint8_t pub[32], km[32];
	otar_member_t e;
	otar_msg_t r;
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, pub, km);
	roster_add(b, 0, pub);
	other_member(2, &c, pub, km);
	roster_add(c, 2, pub);
	other_member(3, &d, pub, km);
	roster_add(d, 0, pub);
	roster_revoke(b);	// a revoked member
	roster_revoke(c);	// a revoked net control
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_roster_send(PEER_ID) == UI_NET_OK);
	// The member ACKs each ROSTER (one it didn't would end the run for it: test_roster_no_answer)
	bool got_b = false, got_c = false, got_d = false;
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	for (int t = 0, seen = 0; t < 300; t++) {
		run(1000);
		for (; seen < out_n; seen++) {
			if (!out_open(seen, &r) || r.type != OTAR_ROSTER || !otar_member_unpack(r.rec, OTAR_ROSTER_REC, &e))
				continue;
			got_b |= e.id == b;
			got_c |= e.id == c;
			got_d |= e.id == d;
			memset(&m, 0, sizeof m);
			m.result = OTAR_ACK_STORED;
			m.echo = r.msgnum;
			deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
		}
	}
	CHECK(!got_b && got_c && got_d);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.done && rv.age_s < 300);
	run(50u * 60u * 1000u);
	ui_svc_net_roster_view(&rv);
	CHECK(rv.done && rv.age_s >= 50u * 60u);
	run(15u * 60u * 1000u);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.done);
}

// Joining a net (otar.md 6): the roster is that net's alone, not the last net's with one more
static void test_join_roster(void)
{
	uint8_t old_pub[32], old_km[32], new_pub[32], new_km[32];
	uint32_t old_nc, new_nc;
	uint16_t total = 0;
	otar_member_t m, got;
	setup(0);
	other_member(7, &old_nc, old_pub, old_km);
	other_member(8, &new_nc, new_pub, new_km);
	roster_add(old_nc, 1, old_pub);		// the net it was in: its net controls, and itself
	roster_add(OTHER_NC, 2, old_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	memset(&m, 0, sizeof m);
	m.id = PEER_ID;
	m.rank = 1;
	memcpy(m.pub, peer_pub, 32);
	CHECK(otar_roster_join(&m));
	CHECK(otar_roster_window(0, NULL, 0, &total) == 0 && total == 1);
	CHECK(otar_roster_find(PEER_ID, &got) && got.rank == 1 && memcmp(got.pub, peer_pub, 32) == 0);
	CHECK(!otar_roster_find(old_nc, &got) && !otar_roster_find(OTHER_NC, &got));
	// An old entry that can't be removed: the join fails and the new net control isn't stored next to it
	m.id = new_nc;
	memcpy(m.pub, new_pub, 32);
	kv_remove_fail = true;
	CHECK(!otar_roster_join(&m));
	kv_remove_fail = false;
	CHECK(!otar_roster_find(new_nc, &got));
}

static int changeovers(void)
{
	int co = 0;
	for (int i = 0; i < out_n; i++)
		co += outbox[i].group && outbox[i].m[2] == OTAR_CHANGEOVER;
	return co;
}

// A restart: what the engine held in RAM gone (its run, what it waited for); the settings, the key store and the
// roster kept. The engine starts again as it does at power-on, when it finds itself in a net
void ui_svc_net_test_reset(void);	// the engine's RAM as a power cycle leaves it (ui_svc_otar.c)
static void restart(void)
{
	// What wasn't saved is lost, as at a power cut; the engine's RAM is zeroed (until 2026-11-29 this only took the
	// radio out of the net for 200 ms and back, which kept the message numbers' reservation, the schedule's look,
	// what was being sent and all of the Net screen's state)
	// (until 2026-11-29 this kept the unsaved settings: saved = live, against what it says; review L12)
	live = saved;
	keys = saved.otar;	// the radio task's keysets read from the settings at its start (radio_aes_start)
	ui_svc_net_test_reset();
	in_n = 0;
	next_heard_n = 0;		// the radio task's counts start again too
	view.dmr.key_missed = 0;
}

// A full roster (OTAR_ROSTER_MAX entries): each pass over it reads the roster once. Until 2026-12-05 Check all
// members' start and a rekey run's start read it a member (or two) at a time, and the roster run an entry at a time,
// each read a walk of the whole codeplug area: on a radio, flash reads that grow with the square of the roster
static void roster_walks_keys(void)
{
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
}
// A member that answers no ROSTER (off, out of reach): its first entry's tries, then the next member, not the same
// tries for each of its entries. Two members off held the channel for 20 minutes after a revoke (bench, 2026-12-09)
#define ROS_TRIES_T	3	// ROS_TRIES (ui_svc_otar.c)
static void test_roster_no_answer(void)
{
	static const uint32_t off[3] = { PEER_ID, 4670001u, 4670002u };
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	for (int i = 0; i < 3; i++)
		roster_add(off[i], 0, peer_pub);
	roster_walks_keys();
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(4u * ROS_TRIES_T * 21000u);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	int to[3] = { 0, 0, 0 };
	for (int i = 0; i < out_n; i++)
		for (int k = 0; k < 3; k++)
			to[k] += outbox[i].dst == off[k];
	CHECK(!rv.on && rv.done && rv.sent == 0 && rv.failed == 3);
	CHECK(to[0] == ROS_TRIES_T && to[1] == ROS_TRIES_T && to[2] == ROS_TRIES_T && out_n == 3 * ROS_TRIES_T);
}

static void test_roster_walks(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	uint8_t pub[32];
	uint32_t last = 0;
	for (unsigned k = 2; k < OTAR_ROSTER_MAX; k++) {
		for (int i = 0; i < 32; i++)
			pub[i] = (uint8_t)(k * 3u + (unsigned)i);
		last = 4691000u + k;
		roster_add(last, 0, pub);
	}
	uint16_t total = 0;
	CHECK(otar_roster_window(0, NULL, 0, &total) == 0 && total == OTAR_ROSTER_MAX);
	roster_walks_keys();
	run(3000);

	// Check all members: every member but this radio, from one walk
	kv_walks = 0;
	kv_reads = 0;
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	ui_rc_view_t cv;
	ui_svc_net_rollcall_view(&cv);
	CHECK(cv.members == OTAR_ROSTER_MAX - 1u);
	printf("roster walks: roll call start %d walks, %ld reads\n", kv_walks, kv_reads);
	CHECK(kv_walks == 1);

	// A rekey run: the same
	restart();
	roster_walks_keys();
	run(3000);
	kv_walks = 0;
	kv_reads = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	ui_rekey_view_t rv;
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == OTAR_ROSTER_MAX - 1u);
	printf("roster walks: rekey start %d walks, %ld reads\n", kv_walks, kv_reads);
	CHECK(kv_walks <= 4);

	// The roster run for the last entry (Send roster for a member just added): this radio's own place and the
	// entries before the last looked past in a walk each, the first ROSTER out on the first tick
	restart();
	roster_walks_keys();
	run(3000);
	out_n = 0;
	kv_walks = 0;
	kv_reads = 0;
	CHECK(ui_svc_net_roster_send(last) == UI_NET_OK);
	int ticks = 0;
	while (raw_to(PEER_ID, OTAR_ROSTER) == 0 && ticks < 200) {
		run(100);
		ticks++;
	}
	printf("roster walks: first ROSTER after %d ticks, %d walks, %ld reads\n", ticks, kv_walks, kv_reads);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) == 1 && ticks <= 2);
	CHECK(kv_walks <= 12);
}

// Send the time, SAYHELLO and Sanitize the net find their next member in one walk of the roster (one tick, one walk):
// until 2026-12-05 each read the roster an entry at a time, a walk each, so a row of revoked members (skipped) cost a
// walk apiece in one tick. Each tick's walks counted until a message of type to radio id goes; the most in one tick
static int walks_until(uint32_t id, uint8_t type, int ticks)
{
	int most = 0;
	for (int t = 0; t < ticks && raw_to(id, type) == 0; t++) {
		int w0 = kv_walks;
		run(100);
		most = kv_walks - w0 > most ? kv_walks - w0 : most;
	}
	return raw_to(id, type) == 1 ? most : -1;
}
static void revoked_row(unsigned n)
{
	uint8_t pub[32];
	for (unsigned k = 0; k < n; k++) {
		otar_member_t m;
		memset(&m, 0, sizeof m);
		m.id = 4692000u + k;
		m.flags = OTAR_M_REVOKED;
		for (int i = 0; i < 32; i++)
			pub[i] = (uint8_t)(k * 5u + (unsigned)i);
		memcpy(m.pub, pub, 32);
		CHECK(otar_roster_put(&m));
	}
}
static void test_pass_walks(void)
{
	// Send the time: this radio, 40 revoked members, then the member
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	revoked_row(40);
	roster_add(PEER_ID, 0, peer_pub);
	roster_walks_keys();
	radio_sim = false;
	no_clock = clock_rtc = false;
	utc_src = UTC_SRC_GPS;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_send_time(v_now()) == UI_NET_OK);
	int most = walks_until(PEER_ID, OTAR_TIME, 100);
	printf("pass walks: Send the time past 40 revoked, %d walks in a tick at most\n", most);
	CHECK(most >= 1 && most <= 3);	// 44 until 2026-12-05 (the member's pair keys and checks are the rest)
	// ... and the pass ends there: nothing more
	run(10000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 1);

	// Sanitize the net: this radio first, then the member (revoked ones are wiped too: none here)
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_wipe_net(v_now(), false) == UI_NET_OK);
	most = walks_until(PEER_ID, OTAR_ZEROIZE, 100);
	printf("pass walks: Sanitize the net's first, %d walks in a tick at most\n", most);
	CHECK(most >= 1 && most <= 2);	// 3 until 2026-12-05

	// SAYHELLO (43.3): net control 1 restarted without a clock during its run asks round the roster, a member a
	// minute; 40 revoked members after the two it asks
	uint32_t b;
	uint8_t b_km[32], kcv[3], buf[OTAR_MSG_MAX];
	otar_msg_t r;
	nc_two(&b, b_km);
	revoked_row(40);
	run_half_done(b, 60, &r, kcv, buf);
	no_clock = true;
	restart();
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	out_n = 0;
	int asked;
	most = 0;
	for (int t = 0; t < 4 * 600; t++) {	// 4 minutes: round the roster at least once
		int w0 = kv_walks;
		run(100);
		most = kv_walks - w0 > most ? kv_walks - w0 : most;
	}
	asked = sayhellos_to(PEER_ID) + sayhellos_to(b);
	printf("pass walks: SAYHELLO, %d asked, %d walks in a tick at most\n", asked, most);
	CHECK(asked >= 3 && sayhellos_to(PEER_ID) >= 1 && sayhellos_to(b) >= 1 && most <= 4);	// 44 until 2026-12-05
	no_clock = false;
}

// A net control restarted during a rekey run takes the run up again (otar.md 9)
static void test_restart_nc(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3], key[32];
	uint32_t b;
	otar_msg_t r, r2;
	ui_rekey_view_t rv;

	nc_two(&b, b_km);
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	run_half_done(b, 60, &r, kcv, buf);
	uint8_t kid = r.kid;
	uint32_t at = r.changeover;
	memcpy(key, r.tek, 32);
	CHECK(at != 0 && live.otar_run[0] == 1 && live.otar_run[1] == kid);
	restart();
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);
	out_n = 0;
	run(5000);
	// The same key, number and changeover, to every member again, one at a time
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && !rv.cancel && rv.kid == kid && rv.members == 2 && rv.done == 0 && rv.changeover == at);
	CHECK(last_of(OTAR_REKEY, &r2) && r2.keyset == 5 && r2.kid == kid && r2.changeover == at &&
	      (r2.flags & OTAR_RK_CLOCK) && memcmp(r2.tek, key, 32) == 0 && r2.msgnum > r.msgnum);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1 && raw_to(b, OTAR_REKEY) == 0);
	// The member that had it answers "held" and counts; the one never reached gets it now
	ack_rekey(5, &r2, OTAR_ACK_HELD, buf);
	run(3000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1 && raw_to(b, OTAR_REKEY) == 1);
	inv_answer(b, b_km, raw_num(b, OTAR_REKEY), OTAR_ACK_STORED, 5, kcv);
	run(500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.done == 2);
	// The changeover by the clock: CHANGEOVER to the talkgroup, the run over, nothing left for the next restart
	(void)otar_change_over(&keys);
	out_n = 0;
	run(10000);
	ui_svc_net_rekey_view(&rv);
	CHECK(changeovers() >= 1 && !rv.on && live.otar_run[0] == 0);
	restart();
	out_n = 0;
	run(10000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && out_n == 0);

	// Off through the changeover (its clock changed it over at the start): the CHANGEOVER all the same, no run
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	live.otar_net.flags = 0;
	run(200);
	(void)otar_change_over(&keys);
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	out_n = 0;
	run(10000);
	ui_svc_net_rekey_view(&rv);
	CHECK(changeovers() >= 1 && !rv.on && live.otar_run[0] == 0);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 0 && raw_to(b, OTAR_REKEY) == 0);

	// Back on without a clock yet, the changeover by the clock: nothing until it has one (it can't tell whether the
	// changeover has passed, and members that changed over would answer every REKEY "old")
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	restart();
	no_clock = true;
	out_n = 0;
	run(30000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && not_sayhello() == 0 && live.otar_run[0] == 1);
	no_clock = false;
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 2 && raw_to(PEER_ID, OTAR_REKEY) == 1);

	// A cancelled change isn't taken up as a rekey: the cancel run is (7.9)
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	CHECK(live.otar_run[0] == 0);
	restart();
	out_n = 0;
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.cancel && raw_to(PEER_ID, OTAR_REKEY) == 0 && raw_to(PEER_ID, OTAR_WITHDRAW) == 1);

	// A member revoked before the restart isn't in the run taken up
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	roster_revoke(b);
	restart();
	out_n = 0;
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1 && raw_to(b, OTAR_REKEY) == 0);

	// Leaving the net forgets the run
	ui_svc_net_leave(v_now());
	run(1000);
	CHECK(live.otar_run[0] == 0);
	view.dmr.target_id = 0;
}

// On for more than 24.8 days (the millisecond clock past 2^31): a run still sends, and so does one taken up after a
// restart at that uptime. Run last: the clock jumps
static void test_long_uptime(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	uint32_t b;
	otar_msg_t r;
	ui_rekey_view_t rv;
	now_ms = 0x90000000u;
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	restart();
	out_n = 0;
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && raw_to(PEER_ID, OTAR_REKEY) == 1);
	// ... with TIME to the members, as at a rekey by the clocks (7.4)
	CHECK(raw_to(PEER_ID, OTAR_TIME) + raw_to(b, OTAR_TIME) >= 1);
	// A cancel run taken up at that uptime sends too
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	restart();
	out_n = 0;
	run(5000);
	CHECK(raw_to(PEER_ID, OTAR_WITHDRAW) == 1);
}

// ===================== after the review of 2026-11-28, second part (otar.md 32)
// Member k's pair keys with the engine (other_member's key pair again): its REKEYs can be opened
static void member_keys(int k, uint32_t id, uint8_t uk[32], uint8_t km[32])
{
	x25519_ws_t ws;
	uint8_t priv[32];
	for (int i = 0; i < 32; i++)
		priv[i] = (uint8_t)(i * 5 + 11 + k * 17);
	CHECK(otar_pair_keys(priv, eng_pub, NET_ID, id, ENGINE_ID, uk, km, &ws));
}

// The engine's REKEYs to member id since out_n was reset: their keyset numbers and flags, in order
static int rekeys_to(uint32_t id, const uint8_t uk[32], const uint8_t km[32], uint32_t ks[4], uint8_t flags[4])
{
	int k = 0;
	otar_msg_t r;
	otar_addr_t a = { ENGINE_ID, id };
	for (int i = 0; i < out_n && k < 4; i++)
		if (!outbox[i].group && outbox[i].dst == id && outbox[i].m[2] == OTAR_REKEY &&
		    otar_open(outbox[i].m, outbox[i].len, &a, uk, km, &r)) {
			ks[k] = r.keyset;
			flags[k++] = r.flags;
		}
	return k;
}

static uint32_t sched_at_now(void)
{
	return ((uint32_t)live.otar_sched_at[0] << 16) | ((uint32_t)live.otar_sched_at[1] << 8) | live.otar_sched_at[2];
}

static void sched_set(uint8_t days, uint32_t at)
{
	live.otar_sched = days;
	live.otar_sched_at[0] = (uint8_t)(at >> 16);
	live.otar_sched_at[1] = (uint8_t)(at >> 8);
	live.otar_sched_at[2] = (uint8_t)at;
	saved = live;
}

// A wipe, a silence and the catch-up key go during an open rekey run, between its REKEYs (it stays open until the
// changeover, up to a day)
static void test_sends_in_run(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], b_uk[32], kcv[3], fl[4];
	uint32_t b, ks[4];
	otar_msg_t r, m;
	ui_rekey_view_t rv;

	nc_two(&b, b_km);
	member_keys(1, b, b_uk, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	// Between the run's REKEYs: not while member b's ACK is awaited (one transmission, one awaited answer at a time)
	run(1000);
	CHECK(count_type(OTAR_ZEROIZE) == 0);
	run(ACK_WAIT_TEST_MS);
	CHECK(count_type(OTAR_ZEROIZE) == 1 && last_of(OTAR_ZEROIZE, &r));
	// ... and the run sends nothing while the wipe's answer is awaited
	int rekeys = raw_to(b, OTAR_REKEY);
	run(5000);
	CHECK(raw_to(b, OTAR_REKEY) == rekeys);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
	// The run goes on without the wiped radio (it holds no key pair: until 2026-11-28 it stayed in the run, tried
	// again every minute until the changeover)
	uint32_t rid;
	uint8_t rstate, rtries;
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.members == 1);
	CHECK(ui_svc_net_rekey_member(0, &rid, &rstate, &rtries) && rid == b &&
	      !ui_svc_net_rekey_member(1, &rid, &rstate, &rtries));
	CHECK(ui_svc_net_silence(v_now(), PEER_ID, true) == UI_NET_OK);
	run(1000);
	CHECK(count_type(OTAR_SILENCE) == 1 && last_of(OTAR_SILENCE, &r));
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_SILENT;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	bool on = false;
	CHECK(ui_svc_net_silence_state(PEER_ID, &on) == UI_SIL_ON);
	// ... and the run's own sends between: member b, which didn't answer, is tried again a minute on
	out_n = 0;
	run(90000);
	CHECK(raw_to(b, OTAR_REKEY) >= 1);

	// A member behind the active key says HELLO during the run: the active key flagged now first, the run's key after
	// the time an ACK takes (the run's key taken first would make it refuse the active one as old)
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	run(30000);	// its first REKEY went unanswered
	out_n = 0;
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 3, 900, buf));
	run(5000);
	CHECK(rekeys_to(b, b_uk, b_km, ks, fl) == 1 && ks[0] == 4 && (fl[0] & OTAR_RK_NOW));
	run(25000);
	CHECK(rekeys_to(b, b_uk, b_km, ks, fl) == 2 && ks[1] == 5 && !(fl[1] & OTAR_RK_NOW));
	// One that holds the run's key as its next already (the run's REKEY reached it before its HELLO) gets the catch-up
	// too, and no second REKEY of the run: it takes the active key under its next keyset (test_behind_with_next).
	// Until 2026-11-28 it was sent nothing until the changeover
	run(130000);
	out_n = 0;
	otar_msg_t h;
	memset(&h, 0, sizeof h);
	h.keyset = 3;
	h.next_keyset = 5;
	h.flags = OTAR_HELLO_NEXT;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(30000);
	CHECK(count_type(OTAR_REKEY) == 1 && last_of(OTAR_REKEY, &r) && r.keyset == 4 && (r.flags & OTAR_RK_NOW));
}

// Take over (otar.md 10): the net control it would revoke, asked before the question and the same one it revokes; and
// a take over that isn't waiting is not accepted
static void test_take_over_who(void)
{
	uint8_t lost = 0;
	otar_member_t e;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	CHECK(ui_svc_net_take_over_who() == 0);	// net control 1 has nobody above it
	CHECK(ui_svc_net_take_over(v_now(), &lost) == UI_NET_NOT_NC && lost == 0);
	CHECK(ui_svc_net_accept(true) == UI_NET_NO_LOST && ui_svc_net_accept(false) == UI_NET_NO_LOST);

	setup(3);
	roster_add(ENGINE_ID, 3, eng_pub);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(PEER_ID + 1u, 2, peer_pub);
	roster_add(PEER_ID + 2u, 4, peer_pub);
	run(3000);
	CHECK(ui_svc_net_take_over_who() == 1);	// the best-ranked above it, not the nearest, never one below
	CHECK(ui_svc_net_take_over(v_now(), &lost) == UI_NET_OK && lost == 1);
	run(3000);
	CHECK(otar_roster_find(PEER_ID, &e) && (e.flags & OTAR_M_REVOKED));
	CHECK(ui_svc_net_take_over_who() == 2);	// a revoked one is passed over
	roster_revoke(PEER_ID + 1u);
	CHECK(ui_svc_net_take_over_who() == 0);
}

// Leave erases the key pair's older copies too (the settings ring scrubbed), and so does being revoked
static void test_leave_scrub(void)
{
	static const uint8_t zero[32];
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	ui_svc_net_leave(v_now());
	run(1000);
	CHECK(scrubs == 1 && memcmp(live.otar_net.priv, zero, 32) == 0);
	run(5000);
	CHECK(scrubs == 1);
	// A scrub that fails is tried again, three times in all
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	scrub_fail = true;
	ui_svc_net_leave(v_now());
	// ... at once, then 2 s, 10 s and 60 s later (not on three ticks in a row), and no more
	run(1500);
	CHECK(scrubs == 1);
	run(1500);
	CHECK(scrubs == 2);
	run(10000);
	CHECK(scrubs == 3);
	run(59000);
	CHECK(scrubs == 3);
	run(2000);
	CHECK(scrubs == 4);
	run(200000);
	CHECK(scrubs == 4);
	scrub_fail = false;
	// Refused for now (a detour's hold, a codeplug write pending): no try is spent, it is asked again every 2 s
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	scrub_busy = true;
	ui_svc_net_leave(v_now());
	run(21000);
	CHECK(scrubs >= 9 && scrubs <= 12);
	scrub_busy = false;
	scrubs = 0;
	run(3000);
	CHECK(scrubs == 1);
	run(100000);
	CHECK(scrubs == 1);
	// Told it is revoked: the answer still goes under the pair keys, then the key pair is gone and scrubbed
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.flags = OTAR_M_REVOKED;
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	CHECK((live.otar_net.flags & OTAR_NET_REMOVED) && memcmp(live.otar_net.priv, zero, 32) == 0 && scrubs == 1);
}

// A net control's wipe isn't lost: the job slot taken when it starts, the mark saved before the answer, a power cut
// after the answer
static void test_wipe_kept(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	// The job slot holds another write when the wipe starts: the wipe goes once it is free
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	live.otar_wipe = 1;
	saved = live;
	wipes = 0;
	wipe_busy = true;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(5000);
	CHECK(out_n == 2 && last_out(&r) && r.result == OTAR_ACK_WIPED && wipes == 0 && live.otar_wipe_pend == 1);
	wipe_busy = false;
	run(500);
	CHECK(wipes == 1 && live.otar_wipe_pend == 0);

	// The wipe's mark is in the flash before the answer goes out
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	live.otar_wipe = 1;
	saved = live;
	wipes = 0;
	auto_save = false;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(1000);
	CHECK(out_n == 0 && wipes == 0 && live.otar_wipe_pend == 1);	// not saved yet: no answer yet
	saved = live;
	run(500);
	CHECK(out_n == 1 && last_out(&r) && r.result == OTAR_ACK_WIPED);
	run(4000);
	CHECK(wipes == 1 && out_n == 2);
	auto_save = true;
	// Settings that can't be saved: the answer and the wipe all the same, 3 s on
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	live.otar_wipe = 1;
	saved = live;
	wipes = 0;
	auto_save = false;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_WIPE, &m, buf));
	run(2500);
	CHECK(out_n == 0);
	run(2000);
	CHECK(out_n == 1 && wipe_alls >= 1);
	auto_save = true;

	// Switched off after the answer, before the wipe: the mark is found at the start, and the radio wipes then
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	wipes = wipe_alls = 0;
	live.otar_wipe_pend = 1;
	saved = live;
	restart();
	run(500);
	CHECK(wipes == 1 && wipe_alls == 0 && live.otar_wipe_pend == 0);
	// ... the whole radio when that was asked
	setup(0);
	run(1000);
	wipes = wipe_alls = 0;
	live.otar_wipe_pend = 2;
	saved = live;
	restart();
	run(500);
	CHECK(wipes == 0 && wipe_alls == 1);
	// Only at the start. A mark still there when the net opens (the start's wipe ran with a step failed, zeroize.md
	// 4.6) doesn't wipe the keys of that join: until 2026-11-29 the engine looked again whenever the net opened
	setup(0);
	run(1000);
	wipes = wipe_alls = 0;
	live.otar_net.flags = 0;
	run(500);
	live.otar_wipe_pend = 1;
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	run(500);
	CHECK(wipes == 0 && wipe_alls == 0);
	// Any other value of the octet does nothing: no mark (7), a mark whose runs failed are counted (0x11: the start
	// tries those, zeroize_boot), the clean-up alone (3)
	static const uint8_t others[] = { 7, 0x11, 3 };
	for (unsigned i = 0; i < sizeof others; i++) {
		setup(0);
		run(1000);
		wipes = wipe_alls = 0;
		live.otar_wipe_pend = others[i];
		saved = live;
		restart();
		run(500);
		CHECK(wipes == 0 && wipe_alls == 0);
	}
	live.otar_wipe_pend = 0;
	saved = live;
}

// A clock set back (it was ahead when the schedule or a rekey was set): the schedule and the changeover follow
static void test_clock_back(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	uint32_t b;
	otar_msg_t r, r2;
	ui_rekey_view_t rv;
	ui_net_view_t nv;

	// The schedule set with the clock 3 days ahead: once the clock is right, the next rekey is a day away, not four
	nc_two(&b, b_km);
	clock_ahead_min = 3 * 1440;
	CHECK(ui_svc_net_set_schedule(v_now(), 1) == UI_NET_OK);
	run(15000);
	CHECK(sched_at_now() >= v_now()->otar.now_min + 1439u);
	clock_ahead_min = 0;
	run(15000);
	uint32_t now = v_now()->otar.now_min;
	CHECK(sched_at_now() >= now + 1439u && sched_at_now() <= now + 1440u);

	// Due, with a next keyset nobody changed over: held, and said so; once it is gone the rekey starts
	otar_set_next(&keys, 1, 78, 0, false);
	tek[78].used = true;
	sched_set(1, now);
	out_n = 0;
	run(15000);
	ui_svc_net_view(&nv);
	ui_svc_net_rekey_view(&rv);
	CHECK(nv.sched_held && !rv.on && raw_to(PEER_ID, OTAR_REKEY) == 0);
	otar_clear_next(&keys);
	tek[78].used = false;
	run(15000);
	ui_svc_net_view(&nv);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && raw_to(PEER_ID, OTAR_REKEY) == 1);
	run(15000);
	ui_svc_net_view(&nv);
	CHECK(!nv.sched_held);	// due again only a day on: nothing is held
	sched_set(0, 0);

	// A rekey by the clocks, 60 minutes, made with the clock 5 hours ahead: once the clock is right the changeover is
	// timed again, 60 minutes from now, and every member is sent it again
	nc_two(&b, b_km);
	clock_ahead_min = 300;
	run_half_done(b, 60, &r, kcv, buf);
	CHECK(r.changeover >= v_now()->otar.now_min + 59u);
	clock_ahead_min = 0;
	out_n = 0;
	run(5000);
	now = v_now()->otar.now_min;
	CHECK(last_of(OTAR_REKEY, &r2) && r2.kid == r.kid && memcmp(r2.tek, r.tek, 32) == 0 && r2.msgnum > r.msgnum);
	CHECK(r2.changeover >= now + 59u && r2.changeover <= now + 60u && keys.changeover == r2.changeover);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && rv.done == 0 && rv.changeover == r2.changeover);
	// ... once: the new time stands
	ack_rekey(5, &r2, OTAR_ACK_HELD, buf);
	out_n = 0;
	run(30000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 0 && keys.changeover == r2.changeover);
	ui_svc_net_leave(v_now());
	run(1000);
}

// The radio task makes a run's key the next keyset between overs: a long over doesn't end the run, and a run given up
// leaves no next keyset behind
static void test_arm_in_over(void)
{
	uint8_t b_km[32];
	uint32_t b;
	ui_rekey_view_t rv;

	// Transmitting for 45 s when the key is made: the request is held, the run waits and starts after the over
	nc_two(&b, b_km);
	view.state = RS_TX;
	req_hold = true;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(45000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && !(keys.flags & OTAR_F_NEXT) && raw_to(PEER_ID, OTAR_REKEY) == 0);
	view.state = RS_IDLE;
	req_release();
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && (keys.flags & OTAR_F_NEXT) && keys.kid_next[0] == rv.kid && raw_to(PEER_ID, OTAR_REKEY) == 1);
	CHECK(live.otar_run[0] == 1);

	// Not in an over, and the radio task doesn't take the key within 30 s: the run is given up and the key dropped by
	// name, so the request made late leaves no next keyset without a run
	nc_two(&b, b_km);
	req_hold = true;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	ui_svc_net_rekey_view(&rv);
	uint8_t kid = rv.kid;
	CHECK(rv.on && tek[kid].used);
	run(31000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);
	req_release();
	run(1000);
	CHECK(!(keys.flags & OTAR_F_NEXT) && !tek[kid].used && live.otar_run[0] == 0);

	// A scheduled rekey that didn't start doesn't count: the schedule stays due and tries again 10 minutes on
	nc_two(&b, b_km);
	uint32_t due = v_now()->otar.now_min;
	sched_set(1, due);
	req_hold = true;
	run(50000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && sched_at_now() == due);
	req_release();
	run(300000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && sched_at_now() == due);
	run(330000);
	ui_svc_net_rekey_view(&rv);
	uint32_t now = v_now()->otar.now_min;
	CHECK(rv.on && sched_at_now() >= now + 1439u && sched_at_now() <= now + 1440u);
	sched_set(0, 0);
	ui_svc_net_leave(v_now());
	run(1000);
}

// A member that missed the changeover (no clock, the three CHANGEOVER copies lost) hears the net under its next key:
// it asks, after its own wait; and a net control sends the time to a member that says it has no clock
static void test_missed_changeover(void)
{
	uint8_t buf[OTAR_MSG_MAX], pub[32], km[32];
	uint32_t id;
	otar_msg_t m, r;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	// A roster large enough that this radio's wait isn't the first slot
	unsigned n = 2;
	while (jit(n) < 2000u && n < 12u) {
		other_member((int)n, &id, pub, km);
		roster_add(id, 0, pub);
		n++;
	}
	uint32_t j = jit(n);
	CHECK(j >= 2000u);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	out_n = 0;
	// The HELLO at the start waits its slot too
	run(20000 + j - 500);
	CHECK(out_n == 0);
	run(1500);
	CHECK(out_n == 1);
	hello_up_to_date();
	// It holds keyset 5 as its next, by hand (no clock); the net changed over and it missed the CHANGEOVER
	no_clock = true;
	otar_set_next(&keys, 1, 78, 0, false);
	keys.ks_next = 5;
	tek[78].used = true;
	memset(tek[78].k, 0x58, 32);
	run(1000);
	out_n = 0;
	// A call under the next key from a radio that isn't on the roster: nothing
	view.dmr.last.src = 1234567u;
	next_heard_n++;
	run(j + 2000);
	CHECK(out_n == 0);
	// From a member of the net: a HELLO, after this radio's wait, naming its next keyset and saying it has no clock
	view.dmr.last.src = PEER_ID;
	next_heard_n++;
	run(j - 500);
	CHECK(out_n == 0);
	run(1500);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 4 && r.next_keyset == 5 &&
	      (r.flags & OTAR_HELLO_NEXT) && (r.flags & OTAR_HELLO_NO_CLOCK));
	// ... and no check value (the next keyset's number has that place), no clock to go by
	CHECK(r.flags == (OTAR_HELLO_NEXT | OTAR_HELLO_NO_CLOCK | OTAR_HELLO_DSLOT));
	// Its net control's answer, the active key flagged now: it changes over
	rekey_msg(&m, 5, 78, 0x58, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_HELD && keys.ks_active == 5);
	// With a clock that changes it over within 2 minutes: it doesn't ask (a member whose clock is a little ahead)
	no_clock = false;
	run(181000);
	otar_set_next(&keys, 1, 79, v_now()->otar.now_min + 1u, true);
	keys.ks_next = 6;
	tek[79].used = true;
	out_n = 0;
	next_heard_n++;
	run(j + 2000);
	CHECK(out_n == 0);
	// ... further away (its clock is wrong, or the net control changed over by hand): it asks, and says it has a clock
	otar_set_next(&keys, 1, 79, v_now()->otar.now_min + 30u, true);
	next_heard_n++;
	run(j + 2000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && !(r.flags & OTAR_HELLO_NO_CLOCK));
	otar_clear_next(&keys);

	// A net control: a HELLO that says "no clock" gets the time after its answer; one whose clock is GPS or the net's
	// gets none
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_TIME) == 0);
	run(130000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_NO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_TIME) == 1);
	CHECK(last_out(&r) && r.type == OTAR_TIME);
	CHECK(out_open(out_n - 1, &r) && r.type == OTAR_TIME && r.flags == OTAR_TIME_GPS &&
	      r.time_s <= 30u * 86400u + now_ms / 1000u && r.time_s + 10u >= 30u * 86400u + now_ms / 1000u);

	// GPS net time (otar.md 47). A member whose clock was set by hand (or is the board's: its HELLO has no clock flag)
	// gets the time too, marked from GPS
	run(130000);
	out_n = 0;
	peer_hand_clock = true;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_TIME) == 1);
	CHECK(out_open(out_n - 1, &r) && r.type == OTAR_TIME && (r.flags & OTAR_TIME_GPS));
	// A net control whose own clock isn't GPS (set by hand, the board's, the net's) sends no TIME: not after a HELLO,
	// not by Send the time
	static const uint8_t not_gps[] = { UTC_SRC_HAND, UTC_SRC_RTC, UTC_SRC_NET };
	for (unsigned i = 0; i < sizeof not_gps; i++) {
		utc_src = not_gps[i];
		run(130000);
		out_n = 0;
		memset(&m, 0, sizeof m);
		m.keyset = 4;
		m.flags = OTAR_HELLO_NO_CLOCK;
		deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
		run(5000);
		CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_TIME) == 0);
		CHECK(ui_svc_net_send_time(v_now()) == UI_NET_NO_CLOCK);
		run(60000);
		CHECK(count_type(OTAR_TIME) == 0);
	}
	utc_src = UTC_SRC_GPS;
	peer_hand_clock = false;
}

// ===================== The review's lower-priority findings (otar.md 34)
bool ui_svc_net_ram_clean(void);	// the engine's own check for this test (ui_svc_otar.c)
void zeroize_otar_hook(void);		// the emergency wipe's RAM step (zeroize.h)

// A second net control, OTHER_NC, played by the test with the same key pair as its first radio (the pair keys differ:
// the DMR IDs are part of them)
static uint8_t o_uk[32], o_km[32];
static void other_keys(void)
{
	x25519_ws_t ws;
	CHECK(otar_pair_keys(peer_priv, eng_pub, NET_ID, OTHER_NC, ENGINE_ID, o_uk, o_km, &ws));
}
static void other_send(uint8_t type, otar_msg_t *m, uint8_t *buf)
{
	otar_addr_t a = { OTHER_NC, ENGINE_ID };
	m->net_id = NET_ID;
	m->msgnum = ++peer_msgnum;
	int n = type == OTAR_REKEY ? otar_rekey_build(buf, &a, o_uk, o_km, m) : otar_ack_build(buf, &a, o_km, m);
	deliver(OTHER_NC, ENGINE_ID, false, buf, n);
}
// The engine's last message of a type to OTHER_NC, opened
static bool other_last(uint8_t type, otar_msg_t *r)
{
	otar_addr_t a = { ENGINE_ID, OTHER_NC };
	for (int i = out_n - 1; i >= 0; i--)
		if (outbox[i].dst == OTHER_NC && otar_open(outbox[i].m, outbox[i].len, &a, o_uk, o_km, r) && r->type == type)
			return true;
	return false;
}
// A managed system on key kid (all octets fill) as keyset ks, nothing else held
static void keys_on(uint8_t kid, uint8_t fill, uint16_t ks)
{
	for (int i = 0; i < 256; i++)
		tek[i].used = false;
	otar_start(&keys, 0, kid);
	tek[kid].used = true;
	memset(tek[kid].k, fill, 32);
	keys.ks_active = ks;
}
static uint8_t hello_state(void)
{
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	return nv.hello;
}

// A: key IDs are one octet and come round after 255 rekeys. A member back after that holds a stale key under the ID
// the net uses now: the catch-up (flagged now, a higher keyset number) replaces it. A key it refuses doesn't end its
// asking. And a net control never picks an ID a keyset still names
static void test_kid_wrap(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	out_n = 0;
	run(25000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO && hello_state() == UI_HELLO_ASKING);
	// Not flagged now, a new key under the active key's ID: refused as ever (the record would be overwritten before
	// the changeover), and the HELLO is not answered by it: asked again a minute after the first
	rekey_msg(&m, 5, 77, 0x99, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && tek[77].k[0] == 0x10 && !(keys.flags & OTAR_F_NEXT));
	CHECK(hello_state() == UI_HELLO_ASKING);
	out_n = 0;
	run(62000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 4);
	// The net's active key, 255 rekeys on, under the same ID: taken, changed over to, and that answers the HELLO
	rekey_msg(&m, 259, 77, 0x99, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.keyset == 259);
	CHECK(keys.ks_active == 259 && keys.kid_active[0] == 77 && tek[77].k[0] == 0x99 && !(keys.flags & OTAR_F_NEXT));
	CHECK(hello_state() == UI_HELLO_GOT);
	// The same with the ID of the previous keyset, in its overlap
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	keys.flags |= OTAR_F_PREV;
	keys.prev_mask = 0x01;
	keys.kid_prev[0] = 76;
	tek[76].used = true;
	view_prev = true;
	run(1000);
	rekey_msg(&m, 5, 76, 0x98, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && keys.ks_active == 4);
	rekey_msg(&m, 9, 76, 0x98, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 9 && keys.kid_active[0] == 76 &&
	      tek[76].k[0] == 0x98);

	// The net control's next key ID across the wrap: after 255 comes 0, which its previous keyset still names (its
	// record already gone): passed over
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(255, 0x10, 300);
	keys.flags |= OTAR_F_PREV;
	keys.prev_mask = 0x01;
	keys.kid_prev[0] = 0;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && r.keyset == 301 && r.kid == 1);
	view_prev = false;
}

// E: two net controls send a new key under one keyset number. The authority's is the net's: it replaces the one a
// radio holds; any other net control's is refused; a net control with a run of its own gives way to the authority's.
// "Up to date" is said with the key's check value, and a member holding another key under that number asks again
static void test_two_runs(void)
{
	uint8_t buf[OTAR_MSG_MAX], kc[3];
	otar_msg_t m, r;
	ui_rekey_view_t rv;

	// A member; OTHER_NC is net control 1, the test's first radio net control 2
	setup(0);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	other_keys();
	keys_on(77, 0x10, 4);
	run(1000);
	// Net control 2's new key under number 5: taken (any net control may send one)
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_next == 5 && keys.kid_next[0] == 78);
	// ... another key under 5 from a net control that isn't the authority: refused, the one held stays. The answer
	// asks for the roster: maybe this radio missed a take over (35)
	rekey_msg(&m, 5, 79, 0x56, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_ROSTER && keys.kid_next[0] == 78 && tek[78].k[0] == 0x55 && !tek[79].used);
	// The authority's key under 5, with the same key ID (both took the first free one): it replaces the one held
	rekey_msg(&m, 5, 78, 0x66, 0);
	other_send(OTAR_REKEY, &m, buf);
	run(1000);
	kcv_of(0x66, kc);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && memcmp(r.kcv, kc, 3) == 0);
	CHECK(keys.ks_next == 5 && keys.kid_next[0] == 78 && tek[78].k[0] == 0x66);
	// ... and net control 2's retry is refused from now on: it sees "refused" until it holds the authority's key itself
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_ROSTER && tek[78].k[0] == 0x66);
	// The authority's under another key ID: replaced too
	rekey_msg(&m, 5, 80, 0x67, 0);
	other_send(OTAR_REKEY, &m, buf);
	run(1000);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && keys.ks_next == 5 && keys.kid_next[0] == 80);

	// Its HELLO (to the authority) answered "up to date" for keyset 4 with another key's check value: not up to
	// date. It asks again within seconds, naming no keyset
	out_n = 0;
	run(25000);
	CHECK(other_last(OTAR_HELLO, &r) && r.keyset == 4);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 4;
	kcv_of(0x91, m.kcv);
	out_n = 0;
	other_send(OTAR_ACK, &m, buf);
	run(4000);
	CHECK(hello_state() == UI_HELLO_ASKING && out_n == 1 && other_last(OTAR_HELLO, &r) && r.keyset == 0);
	// The net's active key under number 4, flagged now. From net control 2: old, as ever. From the authority: taken
	// as the active keyset under 4, the key held erased, the next keyset kept; and that answers the HELLO
	rekey_msg(&m, 4, 90, 0x91, OTAR_RK_NOW);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.kid_active[0] == 77 && hello_state() == UI_HELLO_ASKING);
	rekey_msg(&m, 4, 90, 0x91, OTAR_RK_NOW);
	other_send(OTAR_REKEY, &m, buf);
	run(2000);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.keyset == 4);
	CHECK(keys.ks_active == 4 && keys.kid_active[0] == 90 && tek[90].used && !tek[77].used);
	CHECK((keys.flags & OTAR_F_NEXT) && keys.ks_next == 5 && keys.kid_next[0] == 80 && tek[80].used);
	CHECK(hello_state() == UI_HELLO_GOT);

	// "Up to date" with this radio's own key's check value, or with none (a net control of an older build): up to date
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	out_n = 0;
	run(25000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 4;
	kcv_of(0x10, m.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(hello_state() == UI_HELLO_CURRENT);

	// The net control says "up to date" with its active key's check value
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	kcv_of(0x10, kc);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && r.keyset == 4 && memcmp(r.kcv, kc, 3) == 0);

	// Net control 2 with a run of its own open under number 5: the authority's REKEY under 5 ends it. Its key is
	// replaced by the authority's, the run isn't taken up after a restart, and it sends its own key to nobody more
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && keys.ks_next == 5 && live.otar_run[0] == 1);
	uint8_t mine = keys.kid_next[0];
	rekey_msg(&m, 5, mine, 0x77, 0);
	other_send(OTAR_REKEY, &m, buf);
	run(2000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && live.otar_run[0] == 0);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.keyset == 5);
	CHECK(keys.ks_next == 5 && keys.kid_next[0] == mine && tek[mine].k[0] == 0x77);
	out_n = 0;
	run(130000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 0 && raw_to(OTHER_NC, OTAR_REKEY) == 0);

	// The authority with a run open doesn't give way: a backup net control's REKEY gets no answer, the run goes on
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 2, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	mine = keys.kid_next[0];
	out_n = 0;
	rekey_msg(&m, 5, 99, 0x44, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && keys.kid_next[0] == mine && count_type(OTAR_ACK) == 0 && !tek[99].used);
}

// F: a member behind the active key that already holds the key of an open run as its next keyset (the run's REKEY
// reached it before its HELLO) takes the authority's active key between the two, and keeps the next
static void test_behind_with_next(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	setup(0);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	other_keys();
	keys_on(70, 0x07, 3);
	(void)otar_set_next(&keys, 1, 78, 123456u, true);
	keys.ks_next = 5;
	tek[78].used = true;
	memset(tek[78].k, 0x55, 32);
	run(1000);
	// From a net control that isn't the authority: old, as before
	rekey_msg(&m, 4, 77, 0x10, OTAR_RK_NOW);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 3 && !tek[77].used);
	// From the authority: the active keyset is the net's 4 at once; the next one, its number and its changeover stay
	rekey_msg(&m, 4, 77, 0x10, OTAR_RK_NOW);
	other_send(OTAR_REKEY, &m, buf);
	run(2000);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.keyset == 4);
	CHECK(keys.ks_active == 4 && keys.kid_active[0] == 77 && tek[77].used && !tek[70].used);
	CHECK((keys.flags & OTAR_F_NEXT) && keys.ks_next == 5 && keys.kid_next[0] == 78 && keys.changeover == 123456u &&
	      (keys.flags & OTAR_F_OWN_CLOCK) && tek[78].used && tek[78].k[0] == 0x55);
	// Not flagged now, a key under a number it is past: old
	rekey_msg(&m, 4, 81, 0x11, 0);
	other_send(OTAR_REKEY, &m, buf);
	run(1000);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_OLD && keys.kid_active[0] == 77);
}

// G: a REKEY flagged now (a catch-up, a silent removal's with drop) changes the radio over at once. A net control
// takes that only from one ranked above it; a member from any net control; a REKEY not flagged from any
static void test_now_rank(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 2, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	out_n = 0;
	rekey_msg(&m, 5, 200, 0x3C, OTAR_RK_NOW | OTAR_RK_DROP);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED);
	CHECK(keys.ks_active == 4 && keys.kid_active[0] == 77 && !tek[200].used && tek[77].used);
	// Not flagged: net control 2's new key is taken as the next keyset (any net control may send one) ...
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 4 && keys.ks_next == 5);
	// ... but that key flagged now doesn't change net control 1 over
	int now_before = req_now;
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_NOW);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && keys.ks_active == 4 && req_now == now_before);
	// Net control 2 takes it from net control 1
	setup(2);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	rekey_msg(&m, 5, 200, 0x3C, OTAR_RK_NOW | OTAR_RK_DROP);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 5 && keys.kid_active[0] == 200);
	// A member takes it from a backup net control (its silent removal, 7.12)
	setup(0);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(1000);
	rekey_msg(&m, 5, 200, 0x3C, OTAR_RK_NOW | OTAR_RK_DROP);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 5 && keys.kid_active[0] == 200 && !tek[77].used);
}

// H: a forged HELLO (a member's ID, no valid MAC) doesn't take the net control's slot for the next HELLO
// I: the windows after a join end for good: not open again when the millisecond clock comes round (49.7 days)
static void test_hello_slot_and_windows(void)
{
	uint8_t buf[OTAR_MSG_MAX], bad[32];
	otar_msg_t m, r;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	out_n = 0;
	memset(bad, 0xEE, sizeof bad);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	m.keyset = 4;
	otar_addr_t a = { PEER_ID, ENGINE_ID };
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_hello_build(buf, &a, bad, &m));
	run(500);
	CHECK(out_n == 0);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	// ... which a genuine one does take: another member's HELLO within 2 s of it waits for that member's next try
	uint32_t c_id;
	uint8_t c_pub[32], c_km[32];
	other_member(2, &c_id, c_pub, c_km);
	roster_add(c_id, 0, c_pub);
	deliver(c_id, ENGINE_ID, false, buf, hello_from(c_id, c_km, 4, 700, buf));
	run(500);
	CHECK(out_n == 1);
	run(2000);
	deliver(c_id, ENGINE_ID, false, buf, hello_from(c_id, c_km, 4, 701, buf));
	run(500);
	CHECK(out_n == 2 && outbox[1].dst == c_id);

	// A member added by key fill: its HELLOs get the active key flagged reset for 10 minutes, and not again when
	// the clock has come round to that time
	run(130000);
	ui_svc_net_member_added(PEER_ID);
	uint32_t t0 = now_ms;
	run(660000);
	now_ms = t0 + 60000u;	// 49.7 days on
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);

	// A member that joined: the authority's reset is taken for 10 minutes, and not again 49.7 days on
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(201, 0x21, 17);
	ui_svc_net_joined();
	t0 = now_ms;
	run(660000);
	now_ms = t0 + 60000u;
	rekey_msg(&m, 15, 77, 0x11, OTAR_RK_NOW | OTAR_RK_RESET);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(keys.ks_active == 17 && keys.kid_active[0] == 201 && last_out(&r) && r.result == OTAR_ACK_OLD);
}

// B: the engine's secrets leave RAM on Leave, when the net is wiped away, when the radio is told it is removed, and
// in the emergency wipe's hook: the pair keys, a TEK waiting to be stored, a run's key, the private key's octets the
// fingerprint is kept by
static void test_ram_wiped(void)
{
	uint8_t buf[OTAR_MSG_MAX], priv2[32], pub2[32], fp2[3], fp1[3];
	otar_msg_t m, r;
	otar_member_t e;
	ui_net_view_t nv;
	ui_rekey_view_t rv;
	x25519_ws_t ws;

	// Leave: at once, before the engine's next tick
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(25000);		// its HELLO: the pair keys with its net control
	ui_svc_net_view(&nv);	// the Net screen: the fingerprint
	memcpy(fp1, nv.fp, 3);
	CHECK(!ui_svc_net_ram_clean());
	ui_svc_net_leave(v_now());
	CHECK(ui_svc_net_ram_clean());
	run(500);
	// ... and a new key pair that starts with the old one's octets shows its own fingerprint
	for (int i = 0; i < 32; i++)
		priv2[i] = (uint8_t)(i * 7 + 1);
	priv2[20] ^= 0x55;
	x25519_public(pub2, priv2, &ws);
	otar_fingerprint(pub2, fp2);
	memcpy(live.otar_net.priv, priv2, 32);
	ui_svc_net_view(&nv);
	CHECK(memcmp(nv.fp, fp2, 3) == 0 && memcmp(fp1, fp2, 3) != 0);

	// The net wiped away (a wipe of the keys clears it in the settings): at the engine's next tick
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(25000);
	CHECK(!ui_svc_net_ram_clean());
	memset(&live.otar_net, 0, sizeof live.otar_net);
	run(200);
	CHECK(ui_svc_net_ram_clean());

	// Told it is removed: the ACK still goes under the pair keys, then they are gone
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(25000);
	ui_svc_net_view(&nv);
	CHECK(!ui_svc_net_ram_clean());
	CHECK(otar_roster_find(ENGINE_ID, &e));
	e.flags |= OTAR_M_REVOKED;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	CHECK((live.otar_net.flags & OTAR_NET_REMOVED) && ui_svc_net_ram_clean());
	// ... a backup net control's own rekey run too, and it isn't taken up after a restart
	setup(2);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(25000);		// its REKEY to net control 1 went unanswered
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && live.otar_run[0] == 1 && !ui_svc_net_ram_clean());
	CHECK(otar_roster_find(ENGINE_ID, &e));
	e.flags |= OTAR_M_REVOKED;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(2000);
	ui_svc_net_rekey_view(&rv);
	CHECK((live.otar_net.flags & OTAR_NET_REMOVED) && !rv.on && live.otar_run[0] == 0 && ui_svc_net_ram_clean());

	// The emergency wipe's hook, a rekey run open: its key zeroed where it lies, the scheduler resumed, and once the
	// engine finds the net gone nothing more is sent
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 60) == UI_NET_OK);
	run(3000);
	CHECK(!ui_svc_net_ram_clean());
	memset(&live.otar_net, 0, sizeof live.otar_net);	// the wipe's settings step comes first
	zeroize_otar_hook();
	CHECK(ui_svc_net_ram_clean() && suspended == 0);
	out_n = 0;
	run(130000);
	CHECK(out_n == 0);

	// A message built for the net and not yet handed to the transport when the net goes (a wipe to a member here)
	// is dropped: it isn't sent when the radio is in a net again
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(100);		// built, not sent yet
	CHECK(out_n == 0);
	otar_net_t was = live.otar_net;
	memset(&live.otar_net, 0, sizeof live.otar_net);
	run(200);
	live.otar_net = was;
	run(1000);
	CHECK(out_n == 0);

	// ... and a member's TEK whose store was still waiting for the housekeeping task: nothing is stored
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(1000);
	job_hold = true;
	rekey_msg(&m, 5, 78, 0x55, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(300);
	CHECK(job_fn != NULL && !ui_svc_net_ram_clean());
	zeroize_otar_hook();
	CHECK(ui_svc_net_ram_clean());
	job_release();
	run(500);
	CHECK(!tek[78].used && !(keys.flags & OTAR_F_NEXT));
}

// C: a removed radio can still be sent a wipe (removed silently, or off when it was removed, it holds its pair keys)
// D: after a take over the best-ranked net control left sets ranks
static void test_wipe_removed_and_ranks(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	roster_revoke(PEER_ID);
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, true) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_WIPE && r.target == PEER_ID);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(500);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED);
	// One that erased its key pair when it was told answers nothing: three tries, then "no answer"
	out_n = 0;
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(90000);
	CHECK(out_n == 3 && ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_NO_ANSWER);

	// Net control 2 under net control 1 doesn't set ranks; once net control 1 is removed (its take over), it does:
	// a member made net control 3, sent to the net. Never its own rank or a better one
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 3) == UI_NET_NOT_FIRST);
	roster_revoke(OTHER_NC);
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 2) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 1) == UI_NET_NO_MEMBER);
	out_n = 0;
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 3) == UI_NET_OK);
	run(3000);
	CHECK(otar_roster_find(PEER_ID, &e) && e.rank == 3);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER && otar_member_unpack(r.rec, OTAR_ROSTER_REC, &e) && e.id == PEER_ID &&
	      e.rank == 3);
	// Net control 1 as before: ranks 2 to 4 and member, never 1
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 1) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 2) == UI_NET_OK);
}

// ===================== otar.md 35
static int away_events;		// UI events of any kind since away_ev_n: none is raised for being off the net's channel
static int away_ev_n;		// (the off-net banner and status mark were dropped 2026-12-12, a25a75ec4)
static int away_seen(void)
{
	away_events += ev_n - away_ev_n;
	away_ev_n = ev_n;
	return away_events;
}

// A member tuned away from its net's channel: nothing shown, its own HELLOs held until it is back, and back
// after 10 s or more it asks for the key at once (with the wait every HELLO sent by itself has)
static void test_away(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	uint32_t c_id, d_id;
	uint8_t c_pub[32], c_km[32], d_pub[32], d_km[32];

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	other_member(2, &c_id, c_pub, c_km);
	other_member(3, &d_id, d_pub, d_km);
	roster_add(c_id, 0, c_pub);
	roster_add(d_id, 0, d_pub);
	uint32_t wait = jit(4);		// this radio's slot among four: not the first, so the wait shows
	CHECK(wait >= 2000u);
	keys_on(77, 0x10, 4);
	dmr_channel("AES TEST", 464500000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	memcpy(live.otar_chan.name, "AES TEST", 8);
	away_ev_n = ev_n;
	away_events = 0;
	out_n = 0;
	run(25000 + wait);	// the HELLO at start, answered
	CHECK(out_n == 1);
	hello_up_to_date();
	CHECK(away_seen() == 0);

	// One click of the knob: the next channel of the zone, the same system and key. Nothing for 3 s (a turn past the
	// channel isn't said), then said once, with the net channel's name; not again however long it stays or where it goes
	out_n = 0;
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	run(2800);
	CHECK(away_seen() == 0);
	run(400);
	CHECK(away_seen() == 0);
	run(120000);
	dmr_channel("FM CALL", 446000000u, 0, 1);
	view.ch.mode = RADIO_MODE_FM;
	run(60000);
	CHECK(away_seen() == 0 && out_n == 0);
	// A call under a key it doesn't hold, heard on the other channel of the system: it would ask by itself (30.1),
	// but not from there, where its net control can't hear it
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	run(1000);
	key_missed(99);
	run(90000);
	CHECK(out_n == 0 && away_seen() == 0);
	// Back on the net's channel: the HELLO, after this radio's wait and not before
	dmr_channel("AES TEST", 464500000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	run(wait - 200);
	CHECK(out_n == 0);
	run(400);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && hello_state() == UI_HELLO_ASKING);
	hello_up_to_date();
	CHECK(hello_state() == UI_HELLO_CURRENT);

	// Away for 5 s: said (it left again), and back it doesn't ask: nothing was missed that the net doesn't send again
	out_n = 0;
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	run(5000);
	CHECK(away_seen() == 0);
	dmr_channel("AES TEST", 464500000u, 1, 1);
	run(70000);
	CHECK(out_n == 0);
	// A turn of the knob past another channel, a second there: not said
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	run(1000);
	dmr_channel("AES TEST", 464500000u, 1, 1);
	run(10000);
	CHECK(away_seen() == 0 && out_n == 0);

	// Away while a HELLO of its own is still asked (no answer yet): the retries wait, they aren't sent from the other
	// channel; back, it goes at once
	run(200000);			// past the 3 minutes between two of its own
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	key_missed(98);
	run(wait + 500);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);	// asked on the net's channel: no answer
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	run(8000);
	dmr_channel("AES TEST", 464500000u, 1, 1);	// back within 10 s: the retry keeps its time (a minute)
	run(20000);
	CHECK(out_n == 1);
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	run(280000);			// its retry at 1 minute falls here
	CHECK(out_n == 1 && away_seen() == 0);
	// ... but not for ever: after 5 minutes off the net's channel it goes from where the radio is (the stored net
	// channel may be the wrong one, and the answer carries the right one)
	run(120000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_HELLO);
	// The user's own Ask for the key goes from where the radio is
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 3 && last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();
	out_n = 0;
	dmr_channel("AES TEST", 464500000u, 1, 1);
	run(wait + 500);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();

	// A net with no channel set (an older net): never away
	memset(&live.otar_chan, 0, sizeof live.otar_chan);
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	out_n = 0;
	run(60000);
	CHECK(away_seen() == 0 && out_n == 0);

	// A move that leaves this radio behind (no channel there) says so itself: "off the net channel" isn't said over it
	chans_n = 0;
	move_msg(&m, 451650000u, 451650000u, 1u, "RPT");
	int ev0 = ev_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_MOVE, &m, buf));
	run(30000);
	CHECK(ev_n == ev0 + 1 && ev_last.kind == UI_EV_NET_MOVED && !ev_last.ok && live.otar_chan.rx_hz == 451650000u);
	away_ev_n = ev_n;

	// A net control off the net's channel isn't told this way (Move net to channel and Net channel are its own)
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	dmr_channel("AES TEST 2", 464600000u, 1, 1);
	run(30000);
	CHECK(away_seen() == 0);
	memset(&view.ch, 0, sizeof view.ch);
}

// Two backup net controls send a new key at once, the authority off the air (10): the better-ranked one's key is the
// net's. Seen from each of the three radios: the lower-ranked net control, the better-ranked one, a member
static void test_backup_runs(void)
{
	uint8_t buf[OTAR_MSG_MAX], c_uk[32], c_km[32], c_pub[32], x_km[32];
	otar_msg_t m, r;
	ui_rekey_view_t rv;
	uint32_t c_id;

	// Net control 3 with a run open under number 5; net control 1 (OTHER_NC) is off the air, the test's first radio
	// is net control 2
	setup(3);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 3, eng_pub);
	other_member(2, &c_id, c_pub, x_km);
	roster_add(c_id, 0, c_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && keys.ks_next == 5 && live.otar_run[0] == 1);
	uint8_t mine = keys.kid_next[0];
	// Net control 2's key under another number, or its key flagged now: not what the run gives way to. Unanswered
	out_n = 0;
	rekey_msg(&m, 6, 120, 0x71, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1500);
	rekey_msg(&m, 5, 120, 0x71, OTAR_RK_NOW);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1500);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && count_type(OTAR_ACK) == 0 && keys.kid_next[0] == mine && !tek[120].used);
	// Net control 2's key under 5: this radio's run ends, its key is replaced, it isn't taken up after a restart and
	// goes to nobody more
	rekey_msg(&m, 5, mine, 0x72, 0);
	m.rank = 2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && live.otar_run[0] == 0);
	CHECK(last_of(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.keyset == 5);
	CHECK(keys.ks_next == 5 && keys.kid_next[0] == mine && tek[mine].k[0] == 0x72);
	out_n = 0;
	run(130000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 0 && raw_to(c_id, OTAR_REKEY) == 0 && raw_to(OTHER_NC, OTAR_REKEY) == 0);

	// Net control 2 with a run open: net control 3's REKEY under the same number gets no answer, the run goes on
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 3, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(5000);
	mine = keys.kid_next[0];
	uint8_t own_key = tek[mine].k[0];
	out_n = 0;
	rekey_msg(&m, 5, mine, 0x73, 0);
	m.rank = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	ui_svc_net_rekey_view(&rv);
	CHECK(rv.on && live.otar_run[0] == 1 && count_type(OTAR_ACK) == 0 && keys.kid_next[0] == mine &&
	      tek[mine].k[0] == own_key);

	// A member: net control 3's key under 5 came first; net control 2's replaces it; net control 3's retry is refused
	setup(0);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 3, peer_pub);
	roster_add(c_id, 2, c_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	member_keys(2, c_id, c_uk, c_km);
	otar_addr_t ca = { c_id, ENGINE_ID }, back = { ENGINE_ID, c_id };
	keys_on(77, 0x10, 4);
	run(1000);
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_next == 5 && tek[78].k[0] == 0x55);
	rekey_msg(&m, 5, 78, 0x66, 0);
	m.rank = 2;
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	out_n = 0;
	deliver(c_id, ENGINE_ID, false, buf, otar_rekey_build(buf, &ca, c_uk, c_km, &m));
	run(1000);
	CHECK(out_n == 1 && outbox[0].dst == c_id && otar_open(outbox[0].m, outbox[0].len, &back, c_uk, c_km, &r) &&
	      r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	CHECK(keys.ks_next == 5 && keys.kid_next[0] == 78 && tek[78].k[0] == 0x66);
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_ROSTER && tek[78].k[0] == 0x66);
	// ... and one of the same rank as the key held came from is refused too
	rekey_msg(&m, 5, 79, 0x67, 0);
	m.rank = 2;
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	out_n = 0;
	deliver(c_id, ENGINE_ID, false, buf, otar_rekey_build(buf, &ca, c_uk, c_km, &m));
	run(1000);
	CHECK(out_n == 1 && otar_open(outbox[0].m, outbox[0].len, &back, c_uk, c_km, &r) && r.result == OTAR_ACK_ROSTER &&
	      keys.kid_next[0] == 78 && !tek[79].used);

	// A member that holds net control 3's key and restarted: who sent it isn't known any more. Net control 2's is
	// refused (only the authority's replaces a key of unknown origin)
	setup(0);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(PEER_ID, 3, peer_pub);
	roster_add(c_id, 2, c_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(1000);
	rekey_msg(&m, 5, 78, 0x55, 0);
	m.rank = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED);
	restart();
	run(1000);
	rekey_msg(&m, 5, 78, 0x66, 0);
	m.rank = 2;
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	out_n = 0;
	deliver(c_id, ENGINE_ID, false, buf, otar_rekey_build(buf, &ca, c_uk, c_km, &m));
	run(1000);
	// The better-ranked backup's key replaces it after the restart too: who sent the next key is kept with it
	CHECK(out_n == 1 && otar_open(outbox[0].m, outbox[0].len, &back, c_uk, c_km, &r) && r.result == OTAR_ACK_STORED &&
	      tek[78].k[0] == 0x66);
	// ... and a worse-ranked one's doesn't, restart or not
	restart();
	run(1000);
	rekey_msg(&m, 5, 78, 0x77, 0);
	m.rank = 3;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_ROSTER && tek[78].k[0] == 0x66);
}

// A net control keeps the MAC keys of the last members it heard: a forged HELLO under a member's ID costs one X25519
// at most per 2 s, whatever the IDs, and the members heard are answered all the same
static void test_hello_keys_kept(void)
{
	uint8_t buf[OTAR_MSG_MAX], bad[32], c_pub[32], c_km[32], d_pub[32], d_km[32];
	otar_msg_t m, r;
	uint32_t c_id, d_id;
	x25519_ws_t ws;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(2, &c_id, c_pub, c_km);
	other_member(3, &d_id, d_pub, d_km);
	roster_add(c_id, 0, c_pub);
	roster_add(d_id, 0, d_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_ram_clean());
	// The first member's HELLO: its keys worked out, answered
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(500);
	CHECK(out_n == 1 && last_out(&r) && r.result == OTAR_ACK_CURRENT);
	CHECK(!ui_svc_net_ram_clean());		// its MAC key is kept
	run(2500);
	// A forged HELLO under another member's ID: one X25519, no answer ...
	memset(bad, 0xEE, sizeof bad);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 900;
	m.keyset = 4;
	otar_addr_t ca = { c_id, ENGINE_ID };
	deliver(c_id, ENGINE_ID, false, buf, otar_hello_build(buf, &ca, bad, &m));
	run(300);
	CHECK(out_n == 1);
	// ... and a genuine HELLO under a third member's ID within 2 s of it is worked on all the same: one forged HELLO
	// doesn't take the 2 s (until 2026-11-29 it did, and one every 2 s kept every member not kept here out)
	deliver(d_id, ENGINE_ID, false, buf, hello_from(d_id, d_km, 4, 800, buf));
	run(300);
	CHECK(out_n == 2 && outbox[1].dst == d_id);
	// Two forged ones within 2 s do: a member not kept here waits for the next 2 s (it says HELLO again) ...
	{
		uint32_t e_id, x_id;
		uint8_t e_pub[32], e_km[32], x_pub[32], x_km[32];
		other_member(20, &e_id, e_pub, e_km);
		roster_add(e_id, 0, e_pub);
		run(2500);
		for (int k = 0; k < 2; k++) {
			other_member(21 + k, &x_id, x_pub, x_km);
			roster_add(x_id, 0, x_pub);
			memset(&m, 0, sizeof m);
			m.net_id = NET_ID;
			m.msgnum = 900;
			m.keyset = 4;
			otar_addr_t xa = { x_id, ENGINE_ID };
			deliver(x_id, ENGINE_ID, false, buf, otar_hello_build(buf, &xa, bad, &m));
			run(300);
		}
		deliver(e_id, ENGINE_ID, false, buf, hello_from(e_id, e_km, 4, 810, buf));
		run(300);
		CHECK(out_n == 2);
	}
	// ... while the member heard before is answered within those 2 s: its key is kept, nothing to work out
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(500);
	CHECK(out_n == 3 && outbox[2].dst == PEER_ID);
	// Forged HELLOs under one ID after another don't push the members heard out: after four of them, each 2 s
	// after the last, the first member is still answered within 2 s of a forged one
	for (int k = 0; k < 4; k++) {
		uint32_t f_id;
		uint8_t f_pub[32], f_km[32];
		other_member(10 + k, &f_id, f_pub, f_km);
		roster_add(f_id, 0, f_pub);
		run(2500);
		memset(&m, 0, sizeof m);
		m.net_id = NET_ID;
		m.msgnum = 900;
		m.keyset = 4;
		otar_addr_t fa = { f_id, ENGINE_ID };
		deliver(f_id, ENGINE_ID, false, buf, otar_hello_build(buf, &fa, bad, &m));
		run(300);
	}
	CHECK(out_n == 3);
	deliver(c_id, ENGINE_ID, false, buf, otar_hello_build(buf, &ca, bad, &m));	// a forged one that takes the 2 s
	run(300);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(500);
	CHECK(out_n == 4 && outbox[3].dst == PEER_ID);
	// ... and so is the third member, heard before the forged ones
	run(2500);
	deliver(c_id, ENGINE_ID, false, buf, otar_hello_build(buf, &ca, bad, &m));
	run(300);
	deliver(d_id, ENGINE_ID, false, buf, hello_from(d_id, d_km, 4, 802, buf));
	run(500);
	CHECK(out_n == 5 && outbox[4].dst == d_id);

	// The first member joins again with a new key pair: its old MAC key isn't used for it, the HELLO under the new
	// one is answered
	uint8_t priv2[32], pub2[32], uk2[32], km2[32];
	for (int i = 0; i < 32; i++)
		priv2[i] = (uint8_t)(i * 3 + 90);
	x25519_public(pub2, priv2, &ws);
	roster_add(PEER_ID, 0, pub2);
	CHECK(otar_pair_keys(priv2, eng_pub, NET_ID, PEER_ID, ENGINE_ID, uk2, km2, &ws));
	run(2500);
	otar_addr_t pa = { PEER_ID, ENGINE_ID }, pb = { ENGINE_ID, PEER_ID };
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	m.keyset = 4;
	m.flags = OTAR_HELLO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_hello_build(buf, &pa, km2, &m));
	run(500);
	CHECK(out_n == 6 && outbox[5].dst == PEER_ID && otar_open(outbox[5].m, outbox[5].len, &pb, NULL, km2, &r) &&
	      r.type == OTAR_ACK && r.echo == m.msgnum);

	// Leave: the kept keys go with the rest
	ui_svc_net_leave(v_now());
	CHECK(ui_svc_net_ram_clean());
	run(500);
}

static void forged_hello(uint32_t id)
{
	uint8_t buf[OTAR_MSG_MAX], bad[32];
	otar_msg_t m;
	memset(bad, 0xEE, sizeof bad);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 900;
	m.keyset = 4;
	otar_addr_t a = { id, ENGINE_ID };
	deliver(id, ENGINE_ID, false, buf, otar_hello_build(buf, &a, bad, &m));
	run(300);
}

// Who pays for a forged HELLO (otar.md 38): two forged HELLOs in every 2 s, for as long as the forger likes, and a
// member not kept is still answered: one never heard once the forger's IDs repeat, one whose last message checked
// at once. Only the member whose own ID is forged waits
static void test_hello_forger(void)
{
	uint8_t buf[OTAR_MSG_MAX], pub[32], km[8][32], fk[32];
	uint32_t id[8], f_id[16];

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	for (int k = 0; k < 8; k++) {
		other_member(2 + k, &id[k], pub, km[k]);
		roster_add(id[k], 0, pub);
	}
	for (int k = 0; k < 16; k++) {
		other_member(12 + k, &f_id[k], pub, fk);
		roster_add(f_id[k], 0, pub);
	}
	keys_on(77, 0x10, 4);
	run(3000);
	out_n = 0;
	// The forger fills the kept keys' places with four IDs, then sends under two more in turn: each pushes the
	// other out, so both cost an X25519 in every 2 s. A member never heard says HELLO after the two, every time.
	// It waits while the forger's IDs are new, and is answered once they repeat: by the fourth 2 s here. Until
	// 2026-11-29 it was never answered
	int at = 0;
	for (int w = 1; w <= 10 && at == 0; w++) {
		run(2500);
		forged_hello(f_id[w <= 2 ? 2 * w - 2 : 4]);
		forged_hello(f_id[w <= 2 ? 2 * w - 1 : 5]);
		deliver(id[0], ENGINE_ID, false, buf, hello_from(id[0], km[0], 4, 800u + (uint32_t)w, buf));
		run(300);
		if (sent_to(id[0]) != 0)
			at = w;
	}
	CHECK(at != 0 && at <= 4);

	// Members whose last message checked: five say HELLO and are answered; four keys are kept, so two of the six
	// heard so far are not kept any more
	run(130000);
	out_n = 0;
	for (int k = 1; k <= 5; k++) {
		deliver(id[k], ENGINE_ID, false, buf, hello_from(id[k], km[k], 4, 810, buf));
		run(2500);
	}
	CHECK(out_n == 5);
	// Two forged HELLOs under IDs new to this radio take the two of these 2 s: a member never heard waits, one whose
	// last message checked is answered all the same
	forged_hello(f_id[6]);
	forged_hello(f_id[7]);
	deliver(id[6], ENGINE_ID, false, buf, hello_from(id[6], km[6], 4, 811, buf));
	run(300);
	CHECK(sent_to(id[6]) == 0);
	deliver(id[1], ENGINE_ID, false, buf, hello_from(id[1], km[1], 4, 811, buf));
	run(300);
	CHECK(sent_to(id[1]) == 2);
	// A forged HELLO under such a member's ID has that one more too, once ...
	run(2500);
	forged_hello(f_id[8]);
	forged_hello(f_id[9]);
	forged_hello(id[0]);
	deliver(id[2], ENGINE_ID, false, buf, hello_from(id[2], km[2], 4, 812, buf));
	run(300);
	CHECK(sent_to(id[2]) == 1);
	// ... and not again: that ID is charged now, and the next member whose last message checked is answered while
	// the forger goes on under it
	run(2500);
	forged_hello(f_id[10]);
	forged_hello(f_id[11]);
	forged_hello(id[0]);
	deliver(id[2], ENGINE_ID, false, buf, hello_from(id[2], km[2], 4, 813, buf));
	run(300);
	CHECK(sent_to(id[2]) == 2);
	// The member whose ID was forged waits while the forger sends ...
	run(2500);
	forged_hello(f_id[12]);
	forged_hello(f_id[13]);
	deliver(id[0], ENGINE_ID, false, buf, hello_from(id[0], km[0], 4, 820, buf));
	run(300);
	CHECK(sent_to(id[0]) == 0);
	// ... and is answered in the first 2 s the forger leaves it; its last message checked again
	run(2500);
	deliver(id[0], ENGINE_ID, false, buf, hello_from(id[0], km[0], 4, 821, buf));
	run(300);
	CHECK(sent_to(id[0]) == 1);
}

// A run taken up after a restart isn't given up while it can't be done yet, and a cancel run doesn't wait for a clock
static void test_resume_kept(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	otar_msg_t r;
	ui_rekey_view_t rv;
	ui_net_view_t nv;
	uint32_t b;

	// Off through the changeover, back on a channel with no talkgroup (a private contact): the CHANGEOVER can't go
	// from there. The mark stays, the Net screen says so, and it goes once the radio is on a talkgroup channel
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	live.otar_net.flags = 0;
	run(200);
	(void)otar_change_over(&keys);
	view.dmr.target_id = 9;
	view.dmr.target_private = true;
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	out_n = 0;
	run(10000);
	ui_svc_net_view(&nv);
	CHECK(changeovers() == 0 && live.otar_run[0] == 1 && nv.run_wait == 1);
	view.dmr.target_private = false;
	run(5000);
	ui_svc_net_view(&nv);
	ui_svc_net_rekey_view(&rv);
	CHECK(changeovers() >= 1 && !rv.on && live.otar_run[0] == 0 && nv.run_wait == 0);

	// The run's key gone from the key store at the restart: nothing to send; said, and the mark cleared
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	live.otar_net.flags = 0;
	run(200);
	tek[keys.kid_next[0]].used = false;
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	out_n = 0;
	run(10000);
	ui_svc_net_view(&nv);
	CHECK(nv.run_wait == 2 && live.otar_run[0] == 0 && raw_to(b, OTAR_REKEY) == 0);
	tek[keys.kid_next[0]].used = true;

	// Cancel new key, then a power cut before this radio's own drop was made, and back on with no clock: the next
	// keyset is still held, with a key switch by the clock. The cancel run is taken up all the same (WITHDRAW goes)
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	otar_keys_t held = keys;
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK);
	run(300);
	CHECK(live.otar_run[0] == 0 && cut_of() == 5);
	live.otar_net.flags = 0;
	run(200);
	keys = held;
	no_clock = true;
	live.otar_net.flags = OTAR_NET_IN;
	saved = live;
	out_n = 0;
	run(10000);
	CHECK(raw_to(PEER_ID, OTAR_WITHDRAW) + raw_to(b, OTAR_WITHDRAW) >= 1);
	no_clock = false;
	view.dmr.target_id = 0;
}

// A backup net control asks the authority for the key as a member does; and the net control that made a key, back
// on without a clock, changes over when it hears a member under that key
static void test_nc_asks(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	otar_msg_t m, r;
	ui_rekey_view_t rv;
	uint32_t b;

	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_keys();
	keys_on(77, 0x10, 4);
	out_n = 0;
	run(25000 + jit(3));
	CHECK(other_last(OTAR_HELLO, &r) && r.keyset == 4 && raw_to(PEER_ID, OTAR_HELLO) == 0);
	// "Up to date" with another key's check value under its number: it asks again naming no keyset, and takes the
	// authority's active key flagged now (it ranks above this radio)
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 4;
	kcv_of(0x91, m.kcv);
	out_n = 0;
	other_send(OTAR_ACK, &m, buf);
	run(4000);
	CHECK(other_last(OTAR_HELLO, &r) && r.keyset == 0);
	rekey_msg(&m, 4, 90, 0x91, OTAR_RK_NOW);
	other_send(OTAR_REKEY, &m, buf);
	run(2000);
	CHECK(other_last(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && keys.kid_active[0] == 90);
	out_n = 0;
	run(400000);
	CHECK(raw_to(OTHER_NC, OTAR_HELLO) == 0);	// answered: asked no more

	// The authority has nobody to ask
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 2, peer_pub);
	keys_on(77, 0x10, 4);
	out_n = 0;
	run(120000);
	CHECK(out_n == 0);

	// Net control 1 restarted during its run, no clock, the key switch by the clock: the run waits. A member heard
	// under the run's key: the net changed over. This radio changes over and sends the CHANGEOVER
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	uint8_t next = keys.kid_next[0];
	no_clock = true;
	restart();
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	out_n = 0;
	run(8000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on && not_sayhello() == 0 && keys.kid_active[0] == 77);
	CHECK(sayhellos_to(PEER_ID) >= 1);	// it asks the member for the HELLO that would prove the switch (43.3)
	// A call "under the run's key" with a member's DMR ID as its source is a voice header anybody can send, with no
	// key: nothing (until 2026-11-29 this one count changed the net control over and sent the CHANGEOVER)
	view.dmr.last.src = PEER_ID;
	next_heard_n++;
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1 && not_sayhello() == 0);
	// A HELLO naming the run's keyset as the active one, under a wrong MAC key: nothing
	uint8_t bad[32];
	otar_msg_t h;
	otar_addr_t pa = { PEER_ID, ENGINE_ID };
	memset(bad, 0xEE, sizeof bad);
	memset(&h, 0, sizeof h);
	h.net_id = NET_ID;
	h.msgnum = ++peer_msgnum;
	h.keyset = 5;
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_hello_build(buf, &pa, bad, &h));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1);
	// The member's own HELLO, its MAC checked, naming keyset 5 as its active one, and no more (a build from before
	// 2026-11-29; or a radio joined again that holds another key under that number, a silent removal's throwaway):
	// a number is no proof (otar.md 38)
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1);
	// ... with the check value of another key under that number: nothing
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	kcv_of(0x99, h.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1);
	// ... with the check value of the key this radio made, from a member whose clock was set by hand (it may run
	// an hour fast, and one member would move the net): nothing
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[next].k, 32, h.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1);
	// ... a clock to go by, but a next keyset named where the check value would be: nothing
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.next_keyset = 6;
	h.flags = OTAR_HELLO_NEXT | OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && changeovers() == 0 && live.otar_run[0] == 1);
	// That key's check value and a clock from GPS or the net's time: the net changed over. This radio changes over
	// and sends the CHANGEOVER
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[next].k, 32, h.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == next && changeovers() >= 1 && live.otar_run[0] == 0);
	no_clock = false;

	// With a clock the owner changes over by it, at the time set: a member's HELLO naming the run's keyset and
	// its key (its clock runs ahead) changes nothing
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[keys.kid_next[0]].k, 32, h.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	ui_svc_net_rekey_view(&rv);
	CHECK(keys.kid_active[0] == 77 && (keys.flags & OTAR_F_NEXT) && rv.on);
	// A key switch by hand is the owner's to make: neither the voice header nor a member's HELLO naming the run's
	// keyset makes it (the run stays open, the members not reached yet still get the key)
	nc_two(&b, b_km);
	run_half_done(b, 0, &r, kcv, buf);
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	view.dmr.last.src = PEER_ID;
	next_heard_n++;
	run(3000);
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[keys.kid_next[0]].k, 32, h.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	ui_svc_net_rekey_view(&rv);
	CHECK(keys.kid_active[0] == 77 && (keys.flags & OTAR_F_NEXT) && rv.on && changeovers() == 0);
	// ... nor on a restarted net control with no clock, when the switch is by hand
	no_clock = true;
	restart();
	run(8000);
	next_heard_n++;
	memset(&h, 0, sizeof h);
	h.keyset = 5;
	h.flags = OTAR_HELLO_KCV | OTAR_HELLO_CLOCK;
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, DMR_AES_ALG_AES256, tek[keys.kid_next[0]].k, 32, h.kcv));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &h, buf));
	run(8000);
	CHECK(keys.kid_active[0] == 77 && (keys.flags & OTAR_F_NEXT) && changeovers() == 0);
	no_clock = false;
	view.dmr.target_id = 0;
	memset(&view.ch, 0, sizeof view.ch);
}

// One transmission, one awaited answer (otar.md 36): what follows a HELLO waits for a wipe's answer; the run waits for
// a LOCATE's; and two members that say HELLO within 20 s each get their own catch-up, time (twice) and net channel
static void test_one_at_a_time(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv[3];
	uint32_t b;
	otar_msg_t r, m;

	// A wipe sent to the test's radio, its answer awaited; member b, behind, says HELLO: its catch-up waits
	nc_two(&b, b_km);
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK);
	run(1000);
	CHECK(count_type(OTAR_ZEROIZE) == 1 && last_of(OTAR_ZEROIZE, &r));
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 3, 900, buf));
	run(5000);
	CHECK(raw_to(b, OTAR_REKEY) == 0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_WIPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(ui_svc_net_wipe_state(PEER_ID) == UI_ZZ_WIPED && raw_to(b, OTAR_REKEY) == 1);

	// A silence and a wipe asked together: the wipe goes once the silence's answer is in, not into it
	restart();
	nc_two(&b, b_km);
	CHECK(ui_svc_net_wipe(v_now(), PEER_ID, false) == UI_NET_OK && ui_svc_net_silence(v_now(), b, true) == UI_NET_OK);
	run(5000);
	CHECK(raw_to(b, OTAR_SILENCE) == 1 && count_type(OTAR_ZEROIZE) == 0);
	otar_addr_t sa = { b, ENGINE_ID };
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 920;
	m.result = OTAR_ACK_SILENT;
	m.echo = raw_num(b, OTAR_SILENCE);
	deliver(b, ENGINE_ID, false, buf, otar_ack_build(buf, &sa, b_km, &m));
	run(1000);
	CHECK(count_type(OTAR_ZEROIZE) == 1);
	// Where a member is, asked; a rekey started meanwhile: no REKEY into the answer. Once the wait is over (no answer
	// here, three tries of 20 s) or between two tries, the run goes on
	restart();
	nc_two(&b, b_km);
	CHECK(ui_svc_net_locate(v_now(), b) == UI_NET_OK);
	run(1000);
	CHECK(raw_to(b, OTAR_LOCATE) == 1);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(15000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 0 && raw_to(b, OTAR_REKEY) == 0);
	run(10000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) + raw_to(b, OTAR_REKEY) == 1);
	(void)kcv;

	// Two members behind and without a clock say HELLO 3 s apart: each gets the active key, the time twice and the
	// net's channel (the second one's used to take the first one's place)
	restart();
	nc_two(&b, b_km);
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 3;
	m.flags = OTAR_HELLO_NO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = 910;
	m.keyset = 3;
	m.flags = OTAR_HELLO_NO_CLOCK;
	otar_addr_t ba = { b, ENGINE_ID };
	deliver(b, ENGINE_ID, false, buf, otar_hello_build(buf, &ba, b_km, &m));
	run(3000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1 && raw_to(b, OTAR_REKEY) == 1 && raw_to(PEER_ID, OTAR_TIME) == 0);
	run(70000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 2 && raw_to(b, OTAR_TIME) == 2);
	CHECK(raw_to(PEER_ID, OTAR_NETCHAN) == 1 && raw_to(b, OTAR_NETCHAN) == 1);
	run(60000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 2 && raw_to(b, OTAR_TIME) == 2 && out_n == 8);
	memset(&live.otar_chan, 0, sizeof live.otar_chan);
}

// A forged voice header (the next key's ID, a member's DMR ID as the source) makes a member say HELLO and nothing
// else, and not without end: the gap between two HELLOs it sends by itself doubles with each one no key came of, from
// 3 minutes up to an hour. Headers forged every 30 s for 3 hours draw 6 HELLOs (they drew 60)
static void test_forged_header(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	CHECK(otar_set_next(&keys, 1, 78, 0, false));
	tek[78].used = true;
	memset(tek[78].k, 0x78, 32);
	view.ch.mode = RADIO_MODE_DMR;
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	view.dmr.last.src = PEER_ID;
	out_n = 0;
	run(25000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.result = OTAR_ACK_CURRENT;
	m.echo = r.msgnum;
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	out_n = 0;
	int hellos = 0, req_now_was = req_now;
	for (int i = 0; i < 360; i++) {
		next_heard_n++;
		run(30000);
		if (out_n == 0)
			continue;
		if (last_out(&r) && r.type == OTAR_HELLO) {
			hellos++;
			memset(&m, 0, sizeof m);
			m.rank = 1;
			m.result = OTAR_ACK_CURRENT;
			m.echo = r.msgnum;
			m.keyset = 4;
			deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
			run(1000);
		}
		out_n = 0;
	}
	CHECK(hellos == 6);
	// Nothing but HELLOs came of it: the keysets are as they were
	CHECK(keys.ks_active == 4 && keys.kid_active[0] == 77 && keys.kid_next[0] == 78 && req_now_was == req_now);
	// A key that comes of asking sets the gap back: the next ask is 3 minutes on, not an hour
	run(3600000);
	next_heard_n++;
	run(30000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	rekey_msg(&m, 4, 77, 0x10, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && hello_state() == UI_HELLO_GOT);
	out_n = 0;
	run(200000);
	next_heard_n++;
	run(30000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	memset(&view.ch, 0, sizeof view.ch);
}

// Off the net's channel, bounded (otar.md 36): the HELLO a member sends by itself waits for the net's channel 5
// minutes at most; a return asks at most once in 3 minutes; a scan or dual watch isn't "away"
static void test_away_bounds(void)
{
	otar_msg_t r;
	uint32_t c_id, d_id;
	uint8_t c_pub[32], c_km[32], d_pub[32], d_km[32];

	// The stored net channel is not where the net is (joined at the desk, the NETCHAN missed): on the real channel the
	// radio counts as off it. Its HELLO at the start waits 5 minutes, then goes all the same
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	other_member(2, &c_id, c_pub, c_km);
	other_member(3, &d_id, d_pub, d_km);
	roster_add(c_id, 0, c_pub);
	roster_add(d_id, 0, d_pub);
	uint32_t wait = jit(4);
	keys_on(77, 0x10, 4);
	dmr_channel("REAL NET", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.ch.system = 0;
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	memcpy(live.otar_chan.name, "DESK", 4);
	out_n = 0;
	run(280000);
	CHECK(out_n == 0);
	run(40000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();

	// Working two channels: 12 s away, back, four times in two minutes: one HELLO at the first return, none at the
	// others (each drew one, with its answer, the time and the net's channel)
	memcpy(&live.otar_chan.rx_hz, &view.ch.rx_hz, sizeof live.otar_chan.rx_hz);
	live.otar_chan.tx_hz = live.otar_chan.rx_hz;
	run(200000);
	out_n = 0;
	int hellos = 0;
	for (int i = 0; i < 4; i++) {
		dmr_channel("OTHER", 464700000u, 1, 1);
		run(12000);
		dmr_channel("REAL NET", 464600000u, 1, 1);
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		run(wait + 3000);
		if (out_n != 0 && last_out(&r) && r.type == OTAR_HELLO) {
			hellos += out_n;
			hello_up_to_date();
			out_n = 0;
		}
	}
	CHECK(hellos == 1);
	// ... and again once 3 minutes have passed
	run(180000);
	dmr_channel("OTHER", 464700000u, 1, 1);
	run(12000);
	dmr_channel("REAL NET", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	run(wait + 3000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();

	// A scan (or dual watch) moves the channel on view by itself: not "away". Nothing is said, and stopping on the
	// net's channel again asks nothing
	run(200000);
	out_n = 0;
	away_ev_n = ev_n;
	away_events = 0;
	view.scan = 1;
	dmr_channel("OTHER", 464700000u, 1, 1);
	run(30000);
	CHECK(away_seen() == 0);
	dmr_channel("REAL NET", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.scan = 0;
	run(wait + 3000);
	CHECK(out_n == 0 && away_seen() == 0);
#if CONFIG_DMR_ROAMING
	// ... nor a roaming zone's (the review of 2026-11-29, L11: compiled for the radios with roaming and never run here)
	view.roam.zone_on = true;
	dmr_channel("OTHER", 464700000u, 1, 1);
	run(30000);
	CHECK(away_seen() == 0);
	dmr_channel("REAL NET", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.roam.zone_on = false;
	run(wait + 3000);
	CHECK(out_n == 0 && away_seen() == 0);
#endif
	// ... without a scan the same 30 s are said, and asked about at the return
	dmr_channel("OTHER", 464700000u, 1, 1);
	run(30000);
	CHECK(away_seen() == 0);
	dmr_channel("REAL NET", 464600000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	run(wait + 3000);
	CHECK(out_n == 1);
	hello_up_to_date();
	memset(&view.ch, 0, sizeof view.ch);
	memset(&live.otar_chan, 0, sizeof live.otar_chan);
}

// The time for a member without a clock goes after its catch-up's ACK had its time, not into it, and twice
static void test_time_after_ack(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 3;				// behind: the catch-up
	m.flags = OTAR_HELLO_NO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(15000);
	CHECK(raw_to(PEER_ID, OTAR_REKEY) == 1 && raw_to(PEER_ID, OTAR_TIME) == 0);
	run(10000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 1);
	run(25000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 2);
	run(60000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 2);
}

// Send the time on the Net screen says how many members' radios took it (found on air 2026-11-30: only a toast said it
// was being sent). A TIME isn't answered: taken is its link ACK. The catch-up TIME to a HELLO isn't counted, nor shown
static void test_time_results(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	uint32_t b;
	uint8_t b_pub[32], b_km[32];
	ui_time_view_t tv;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, b_pub, b_km);
	roster_add(b, 0, b_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	ui_svc_net_time_view(&tv);
	CHECK(!tv.shown);
	out_n = 0;
	CHECK(ui_svc_net_send_time(v_now()) == UI_NET_OK);
	ui_svc_net_time_view(&tv);
	CHECK(tv.shown && tv.on && tv.sent == 0);
	run(20000);
	ui_svc_net_time_view(&tv);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 1 && raw_to(b, OTAR_TIME) == 1);
	CHECK(tv.shown && !tv.on && tv.sent == 2 && tv.failed == 0);
	// A HELLO without a clock gets its catch-up TIME: not one of Send the time's
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_NO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(60000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) >= 2);
	ui_svc_net_time_view(&tv);
	CHECK(tv.sent == 2 && tv.failed == 0);
	// Not delivered: counted so
	send_state = OTAR_SEND_FAILED;
	CHECK(ui_svc_net_send_time(v_now()) == UI_NET_OK);
	ui_svc_net_time_view(&tv);
	CHECK(tv.sent == 0 && tv.failed == 0 && tv.on);
	run(20000);
	ui_svc_net_time_view(&tv);
	CHECK(!tv.on && tv.sent == 0 && tv.failed == 2);
	send_state = OTAR_SEND_SENT;
	// Shown an hour, then gone
	run(30u * 60u * 1000u);
	ui_svc_net_time_view(&tv);
	CHECK(tv.shown && tv.age_s >= 30u * 60u);
	run(31u * 60u * 1000u);
	ui_svc_net_time_view(&tv);
	CHECK(!tv.shown);
}

// ===================== a new key every hour for years (otar.md 36)
// Run the engine for ms, a tick every step ms, with the radio task's part (sim_poll) when radio_sim is on
static void run_by(uint32_t ms, uint32_t step)
{
	for (uint32_t t = 0; t < ms; t += step) {
		now_ms += step;
		sim_poll();
		(void)ui_svc_net_tick(v_now(), now_ms);
	}
}

// One Check all members with the engine as net control: the test's radio answers ks_a (and ks_a2 when not 0), member b
// answers ks_b alone, each with check value kcv (a2: kcv2)
static void rollcall_two(uint32_t b, const uint8_t b_km[32], uint32_t ks_a, uint32_t ks_a2, uint32_t ks_b,
			 const uint8_t kcv[3], const uint8_t kcv2[3])
{
	otar_msg_t r;
	ui_rc_view_t cv;
	int seen = 0;
	out_n = 0;
	CHECK(ui_svc_net_rollcall(v_now()) == UI_NET_OK);
	ui_svc_net_rollcall_view(&cv);
	for (int step = 0; step < 600 && cv.on; step++) {
		for (; seen < out_n; seen++) {
			if (open_to(seen, PEER_ID, kmac, &r) && r.type == OTAR_INVENTORY) {
				inv_answer(PEER_ID, kmac, r.msgnum, OTAR_ACK_HELD, ks_a, kcv);
				if (ks_a2 != 0)
					inv_answer(PEER_ID, kmac, r.msgnum, OTAR_ACK_HELD, ks_a2, kcv2);
			} else if (open_to(seen, b, b_km, &r) && r.type == OTAR_INVENTORY) {
				inv_answer(b, b_km, r.msgnum, OTAR_ACK_HELD, ks_b, kcv);
			}
		}
		if (out_n >= 12) {
			out_n = 0;
			seen = 0;
		}
		run(500);
		ui_svc_net_rollcall_view(&cv);
	}
	CHECK(!cv.on && cv.done);
}

// Task A: keyset numbers are 16 bits and go round: after 65535 comes 2, and "newer" is by the way round. The net
// control rekeys past the top; a member that was off across it catches up by HELLO; a member takes the numbers past
// the top, refuses the ones behind it, and catches up itself; the withdrawn keyset's mark, the silent revoke's number
// and Check all members across the top
static void test_keyset_top(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], b_uk[32], b_km2[32];
	uint32_t b;
	otar_msg_t m, r;
	ui_rekey_view_t rv;
	static const uint16_t want[] = { 65534u, 65535u, 2u, 3u };

	// The engine net control 1 on keyset 65533, two members: the test's radio answers, member b is off
	nc_two(&b, b_km);
	member_keys(1, b, b_uk, b_km2);
	keys_on(77, 0x10, 65533);
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++) {
		out_n = 0;
		CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
		run(3000);
		CHECK(last_of(OTAR_REKEY, &r) && r.keyset == want[i] && keys.ks_next == want[i]);
		ack_rekey(want[i], &r, OTAR_ACK_STORED, buf);
		run(500);
		CHECK(ui_svc_net_change_over(v_now()) == UI_NET_OK);
		run(10000);
		ui_svc_net_rekey_view(&rv);
		CHECK(keys.ks_active == want[i] && !(keys.flags & OTAR_F_NEXT) && !rv.on && changeovers() >= 1);
	}
	// Member b comes back on keyset 65533 and says HELLO: it is behind (not "ahead on a number this net never had"),
	// and gets the active key under keyset 3, flagged now and not flagged reset
	uint32_t ks[4];
	uint8_t fl[4];
	out_n = 0;
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 65533, 900, buf));
	run(2000);
	CHECK(rekeys_to(b, b_uk, b_km2, ks, fl) == 1 && ks[0] == 3 && (fl[0] & OTAR_RK_NOW) && !(fl[0] & OTAR_RK_RESET));
	// One on the active number is up to date
	out_n = 0;
	run(130000);
	memset(&m, 0, sizeof m);
	m.keyset = 3;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && r.keyset == 3);

	// The withdrawn keyset at the top: 65535 cancelled, and the next key is numbered past it, 2. Once the net is on
	// keyset 2 the mark is cleared: 65535 means nothing when the numbers come round to it again
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65534);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_of(OTAR_REKEY, &r) && r.keyset == 65535);
	ack_rekey(65535, &r, OTAR_ACK_STORED, buf);
	run(500);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK && cut_of() == 65535 && keys.ks_active == 65534);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_of(OTAR_REKEY, &r) && r.keyset == 2 && keys.ks_next == 2 && cut_of() == 65535);
	ack_rekey(2, &r, OTAR_ACK_STORED, buf);
	run(500);
	CHECK(ui_svc_net_change_over(v_now()) == UI_NET_OK);
	run(10000);
	CHECK(keys.ks_active == 2);
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_of(OTAR_REKEY, &r) && r.keyset == 3 && cut_of() == 0 && live.otar_cut_kid == 0);

	// Keyset 2 withdrawn on keyset 65535: the mark stays (2 is above 65535), a member still holding keyset 2 as its
	// next is sent the WITHDRAW at its HELLO, and the cancel run is taken up after a restart
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65535);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	CHECK(last_of(OTAR_REKEY, &r) && r.keyset == 2);
	ack_rekey(2, &r, OTAR_ACK_STORED, buf);
	run(500);
	CHECK(ui_svc_net_cancel_change(v_now()) == UI_NET_OK && cut_of() == 2);
	restart();
	out_n = 0;
	run(5000);
	CHECK(raw_to(PEER_ID, OTAR_WITHDRAW) == 1 && last_of(OTAR_WITHDRAW, &r) && r.keyset == 2 && cut_of() == 2);
	memset(&m, 0, sizeof m);
	m.keyset = 2;
	m.ckr = 1;
	m.result = OTAR_ACK_DROPPED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(3000);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_DROPPED;
	m.keyset = 2;
	m.ckr = 1;
	m.echo = raw_num(b, OTAR_WITHDRAW);
	m.net_id = NET_ID;
	m.msgnum = 901;
	otar_addr_t ba = { b, ENGINE_ID };
	deliver(b, ENGINE_ID, false, buf, otar_ack_build(buf, &ba, b_km, &m));
	run(3000);
	ui_svc_net_rekey_view(&rv);
	CHECK(!rv.on);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 65535;
	m.next_keyset = 2;
	m.flags = OTAR_HELLO_NEXT;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_WITHDRAW && r.keyset == 2);
	// The silent revoke's throwaway key is numbered past the net's every number, the withdrawn one too: 3
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), b) == UI_NET_OK);
	run(1000);
	CHECK(rekeys_to(b, b_uk, b_km2, ks, fl) == 1 && ks[0] == 3 && (fl[0] & OTAR_RK_NOW));
	// ... and past this radio's next keyset: on 65535 with keyset 2 next, 3 again
	restart();	// the silent revoke above still waits for its answer
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65535);
	CHECK(otar_set_next(&keys, 1, 78, 0, false) && keys.ks_next == 2);
	tek[78].used = true;
	run(1000);
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), b) == UI_NET_OK);
	run(1000);
	CHECK(rekeys_to(b, b_uk, b_km2, ks, fl) == 1 && ks[0] == 3 && (fl[0] & OTAR_RK_NOW));
	// ... and past the number of a run whose key isn't this radio's next keyset yet (the radio is in an over)
	restart();
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65535);
	req_hold = true;
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(1000);
	CHECK(!(keys.flags & OTAR_F_NEXT));
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), b) == UI_NET_OK);
	run(1000);
	CHECK(rekeys_to(b, b_uk, b_km2, ks, fl) == 1 && ks[0] == 3 && (fl[0] & OTAR_RK_NOW));
	req_release();
	// With nothing next and nothing withdrawn: past 65535 comes 2
	restart();
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65535);
	out_n = 0;
	CHECK(ui_svc_net_silent_revoke(v_now(), PEER_ID) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & OTAR_RK_NOW) && r.keyset == 2);

	// Check all members across the top. This radio on keyset 65535 with keyset 2 next: a member holding both is OK
	// (65535 is its active one, the older of the two), one on 65534 is behind. On keyset 2: one on 65535 is behind.
	// On keyset 40000: one still on keyset 1, the number a radio starts on, is behind (1 is older than every number)
	uint8_t kcv_a[3], kcv_n[3];
	restart();
	nc_two(&b, b_km);
	keys_on(77, 0x10, 65535);
	CHECK(otar_set_next(&keys, 1, 78, 0, false) && keys.ks_next == 2);
	tek[78].used = true;
	memset(tek[78].k, 0x78, 32);
	kcv_of(0x10, kcv_a);
	kcv_of(0x78, kcv_n);
	run(3000);
	rollcall_two(b, b_km, 65535, 2, 65534, kcv_a, kcv_n);
	ui_rc_member_t mr;
	CHECK(rc_of(PEER_ID, &mr) && mr.state == UI_RC_OK && mr.keyset == 65535 && mr.next == 2);
	CHECK(rc_of(b, &mr) && mr.state == UI_RC_BEHIND && mr.keyset == 65534);
	nc_two(&b, b_km);
	keys_on(77, 0x10, 2);
	run(3000);
	rollcall_two(b, b_km, 2, 0, 65535, kcv_a, kcv_n);
	CHECK(rc_of(PEER_ID, &mr) && mr.state == UI_RC_OK && mr.keyset == 2);
	CHECK(rc_of(b, &mr) && mr.state == UI_RC_BEHIND && mr.keyset == 65535);
	nc_two(&b, b_km);
	keys_on(77, 0x10, 40000);
	run(3000);
	rollcall_two(b, b_km, 40000, 0, 1, kcv_a, kcv_n);
	CHECK(rc_of(PEER_ID, &mr) && mr.state == UI_RC_OK && mr.keyset == 40000);
	CHECK(rc_of(b, &mr) && mr.state == UI_RC_BEHIND && mr.keyset == 1);
	// ... and its HELLO naming keyset 1 gets the active key, flagged now and not flagged reset: it is behind
	out_n = 0;
	deliver(b, ENGINE_ID, false, buf, hello_from(b, b_km, 1, 950, buf));
	run(2000);
	CHECK(rekeys_to(b, b_uk, b_km2, ks, fl) == 1 && ks[0] == 40000 && (fl[0] & OTAR_RK_NOW) && !(fl[0] & OTAR_RK_RESET));
	view.dmr.target_id = 0;

	// The engine a member on keyset 65534, the test its net control: 65535, then 2, each stored as the next keyset and
	// changed over to; a number behind is old, on either side of the top; a number past 16 bits is no keyset's
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 65534);
	run(1000);
	rekey_msg(&m, 65535, 78, 0x21, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_next == 65535);
	rekey_msg(&m, 65535, 78, 0x21, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && keys.ks_active == 65535 && keys.kid_active[0] == 78);
	// Too far ahead, counted round the top (100 on), from a REKEY not flagged now: refused as on any number
	rekey_msg(&m, 100, 83, 0x26, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && !(keys.flags & OTAR_F_NEXT));
	rekey_msg(&m, 2, 79, 0x22, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && r.keyset == 2 && keys.ks_next == 2 && keys.kid_next[0] == 79);
	rekey_msg(&m, 65534, 80, 0x23, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.kid_next[0] == 79);
	rekey_msg(&m, 2, 79, 0x22, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && keys.ks_active == 2 && keys.kid_active[0] == 79);
	// Keyset 1 is the number a radio starts on, never the net's after its first rekey: older than every number
	rekey_msg(&m, 1, 84, 0x27, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 2);
	rekey_msg(&m, 65535, 81, 0x24, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 2);
	rekey_msg(&m, 0x10002u, 82, 0x25, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && keys.ks_active == 2 && !tek[82].used);

	// A member that was off across the top: on keyset 65531 it says HELLO, its net control answers with the active
	// key under keyset 4, flagged now. Taken, changed over to, and the asking ends
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 65531);
	out_n = 0;
	run(25000);
	CHECK(last_out(&r) && r.type == OTAR_HELLO && r.keyset == 65531 && hello_state() == UI_HELLO_ASKING);
	rekey_msg(&m, 4, 90, 0x31, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.keyset == 4);
	CHECK(keys.ks_active == 4 && keys.kid_active[0] == 90 && tek[90].k[0] == 0x31 && hello_state() == UI_HELLO_GOT);
	// ... also far behind, as long as it missed fewer than 32767 rekeys; past that it can't tell newer from older,
	// answers "old" and has to join again (3.7 years off at a key an hour)
	keys_on(77, 0x10, 40000);
	rekey_msg(&m, 7000, 91, 0x32, OTAR_RK_NOW);	// 32534 on
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 7000 && keys.kid_active[0] == 91);
	keys_on(77, 0x10, 40000);
	rekey_msg(&m, 7300, 92, 0x33, OTAR_RK_NOW);	// 32834 on
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 40000);
	// The ring has 65534 numbers. Exactly half way round (32767 steps either way) neither number is newer: until
	// 2026-11-29 each was newer than the other, and a net control saw such a member both behind and ahead. One
	// step short of that is still newer, one way only
	CHECK(otar_ks_ahead(32769, 2) == 32767 && otar_ks_ahead(2, 32769) == 32767);
	CHECK(!otar_ks_newer(32769, 2) && !otar_ks_newer(2, 32769));
	CHECK(otar_ks_ahead(7233, 40000) == 32767 && !otar_ks_newer(7233, 40000) && !otar_ks_newer(40000, 7233));
	CHECK(otar_ks_newer(32768, 2) && !otar_ks_newer(2, 32768));
	CHECK(otar_ks_newer(7232, 40000) && !otar_ks_newer(40000, 7232));
	CHECK(!otar_ks_newer(7234, 40000) && otar_ks_newer(40000, 7234));
	keys_on(77, 0x10, 40000);
	rekey_msg(&m, 7232, 94, 0x35, OTAR_RK_NOW);	// 32766 on: the last number taken
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 7232 && keys.kid_active[0] == 94);
	keys_on(77, 0x10, 40000);
	rekey_msg(&m, 7233, 95, 0x36, OTAR_RK_NOW);	// 32767 on: half way, "old"
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 40000 && !tek[95].used);
	// A radio still on keyset 1 (it started managing, or joined, and took no key since) is behind every number: the
	// authority's active key is taken however far on, as before
	keys_on(77, 0x10, 1);
	rekey_msg(&m, 40000, 93, 0x34, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(2000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 40000 && keys.kid_active[0] == 93);

	// Behind, holding the key of an open run as its next keyset, across the top: active 65534, next 2 (the run's REKEY
	// reached it first), and the authority's active key comes under 65535, flagged now. Taken between the two; the
	// next keyset stays (7.1, OTAR_RESET_KEEP_NEXT)
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 65534);
	run(1000);
	rekey_msg(&m, 2, 79, 0x22, 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_next == 2);
	rekey_msg(&m, 65535, 78, 0x21, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && keys.ks_active == 65535 && keys.kid_active[0] == 78 &&
	      (keys.flags & OTAR_F_NEXT) && keys.ks_next == 2 && keys.kid_next[0] == 79);
}

// Task C: the scrub of the settings ring after a Leave or after "Removed" is owed in the settings (OTAR_NET_SCRUB),
// saved with the zeroed key pair: a power cut before it ran doesn't lose it
static void test_scrub_owed(void)
{
	static const uint8_t zero[32];
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;
	ui_net_view_t nv;

	// Leave, and a power cut before the scrub ran: it runs at the next start, in no net, once
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	ui_svc_net_leave(v_now());
	CHECK(saved.otar_net.flags == OTAR_NET_SCRUB && memcmp(saved.otar_net.priv, zero, 32) == 0);
	restart();
	CHECK(scrubs == 0);
	run(1000);
	CHECK(scrubs == 1 && live.otar_net.flags == 0 && saved.otar_net.flags == 0);
	restart();
	run(5000);
	CHECK(scrubs == 1);

	// Told it is removed, and a power cut before the scrub could run (the settings were held): the same, and the
	// radio still says "Removed from the net"
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrub_busy = true;
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.flags = OTAR_M_REVOKED;
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	// Owed in the very save that zeroes the key pair: looked at on the tick the removal is stored, not a tick later
	for (int i = 0; i < 20 && !(saved.otar_net.flags & OTAR_NET_REMOVED); i++)
		run(100);
	CHECK(saved.otar_net.flags == (OTAR_NET_IN | OTAR_NET_REMOVED | OTAR_NET_SCRUB) &&
	      memcmp(saved.otar_net.priv, zero, 32) == 0);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	restart();
	scrub_busy = false;
	scrubs = 0;
	run(1000);
	ui_svc_net_view(&nv);
	CHECK(scrubs == 1 && live.otar_net.flags == (OTAR_NET_IN | OTAR_NET_REMOVED) && nv.removed);
	run(5000);
	CHECK(scrubs == 1);

	// A new net started, or a net joined (key fill writes the flags so), before the scrub could run: still owed, and
	// done once it can be
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrub_busy = true;
	ui_svc_net_leave(v_now());
	run(500);
	live.otar_net.flags = OTAR_NET_IN;
	run(500);
	CHECK(live.otar_net.flags == (OTAR_NET_IN | OTAR_NET_SCRUB) && saved.otar_net.flags == live.otar_net.flags);
	ui_svc_net_leave(v_now());
	run(500);
	ui_svc_net_start(ENGINE_ID);
	run(1000);
	CHECK(live.otar_net.flags == (OTAR_NET_IN | OTAR_NET_SCRUB) && live.otar_net.rank == 1);
	scrub_busy = false;
	scrubs = 0;
	run(3000);
	CHECK(scrubs == 1 && live.otar_net.flags == OTAR_NET_IN);

	// Every try failed: it stays owed, is tried once more every 10 minutes, and at once at the next start
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	scrubs = 0;
	scrub_fail = true;
	ui_svc_net_leave(v_now());
	run(80000);
	CHECK(scrubs == 4 && (live.otar_net.flags & OTAR_NET_SCRUB));
	run(500000);
	CHECK(scrubs == 4);
	run(110000);
	CHECK(scrubs == 5 && (live.otar_net.flags & OTAR_NET_SCRUB));
	restart();
	scrubs = 0;
	run(1000);
	CHECK(scrubs == 1 && (live.otar_net.flags & OTAR_NET_SCRUB));
	scrub_fail = false;
	restart();
	scrubs = 0;
	run(1000);
	CHECK(scrubs == 1 && live.otar_net.flags == 0);
}

// Task B: of the managed system's traffic keys only these exist: the active keyset's, a next keyset's, the previous
// keyset's while its overlap runs, and (run_kid >= 0) the key a net control's run has stored and not yet made next. A
// previous key whose overlap ended may still be there for PREV_LINGER_MS. And each of the three is there
static bool keys_exact(int run_kid)
{
	uint8_t a = 0, n = 0, p = 0;
	bool ha = otar_kid(&keys, OTAR_ACTIVE, 1, &a), hn = otar_kid(&keys, OTAR_NEXT, 1, &n);
	bool hp = sim_prev_live && otar_kid(&keys, OTAR_PREV, 1, &p);
	if (!ha || !tek[a].used || (hn && !tek[n].used) || (hp && !tek[p].used))
		return false;
	for (int id = 0; id < 256; id++) {
		if (!tek[id].used || id == a || (hn && id == n) || (hp && id == p) || id == run_kid)
			continue;
		if (sim_late && id == sim_late_kid && (uint32_t)(now_ms - sim_late_at) <= PREV_LINGER_MS)
			continue;
		return false;
	}
	return true;
}

// 620 rekeys, a key every 40 minutes (and every seventh one 10 minutes into the overlap of the one before): the key ID
// comes round more than twice and the keyset number once (65535, then 2). First the engine as net control with the test's radio its
// member, then the engine as a member. At every step the key store holds only the keys keys_exact names, and key
// ID 0 is never used. (settingsTest's test_rekey_wear drove the storage alone)
#define SOAK_REKEYS	620
static void test_rekey_soak(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	ui_rekey_view_t rv;
	int bad = 0, zero = 0, wraps = 0, top = 0, no_send = 0, no_co = 0, early = 0;

	now_ms = 1000000u;
	ui_svc_net_test_reset();
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(250, 0x10, 65000);
	radio_sim = true;
	sim_prev_live = false;
	sim_late = false;
	view.dmr.target_id = 9;
	view.dmr.target_private = false;
	run_by(3000, 100);
	uint16_t ks = 65000;
	uint8_t kid = 250;
	for (int i = 0; i < SOAK_REKEYS; i++) {
		uint8_t old = kid;
		out_n = 0;
		if (ui_svc_net_rekey(v_now(), 5) != UI_NET_OK) {
			no_send++;
			break;
		}
		// The key made and stored, not yet this radio's next keyset: the run's key is the one more key there
		run_by(100, 100);
		ui_svc_net_rekey_view(&rv);
		bad += !keys_exact(rv.on ? rv.kid : -1);
		run_by(4900, 100);
		ks = otar_ks_after(ks);
		if (!last_of(OTAR_REKEY, &r) || r.keyset != ks || keys.ks_next != ks || keys.kid_next[0] != r.kid) {
			no_send++;
			break;
		}
		kid = r.kid;
		wraps += kid < old;
		top += ks == 2;
		ack_rekey(ks, &r, OTAR_ACK_STORED, buf);
		run_by(1000, 100);
		ui_svc_net_rekey_view(&rv);
		no_send += !(rv.on && rv.done == 1);
		bad += !keys_exact(-1) || !tek[old].used || !tek[kid].used;
		zero += kid == 0 || tek[0].used;
		// The changeover 5 minutes after the key was made, by the clocks; CHANGEOVER for a member without one
		run_by(6u * 60000u, 1000);
		ui_svc_net_rekey_view(&rv);
		no_co += !(keys.ks_active == ks && keys.kid_active[0] == kid && !(keys.flags & OTAR_F_NEXT) && !rv.on &&
			   changeovers() >= 1);
		bad += !keys_exact(-1) || !tek[old].used;	// the previous key through its overlap
		if (i % 7 == 3) {	// the next rekey 10 minutes into this overlap: three keys held, the overlap cut short
			early++;
			run_by(4u * 60000u, 1000);
			bad += !keys_exact(-1) || !tek[old].used;
			continue;
		}
		run_by(20u * 60000u, 1000);
		bad += !keys_exact(-1) || !tek[old].used;
		run_by(10u * 60000u, 1000);
		bad += !keys_exact(-1) || tek[old].used;	// 30 minutes after the changeover the previous key is gone
		run_by(4u * 60000u, 1000);
	}
	CHECK(no_send == 0);
	CHECK(no_co == 0);
	CHECK(bad == 0);
	CHECK(zero == 0);
	CHECK(wraps >= 2 && top == 1 && early > 80 && keys.ks_active == 86);

	// The engine a member; the test its net control, which picks key IDs as the engine does (the next one, never 0).
	// Two of three changeovers by the member's clock, the third by CHANGEOVER; every 50th overlap ends by a restart
	now_ms = 1000000u;
	ui_svc_net_test_reset();
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(250, 0x10, 65000);
	sim_prev_live = false;
	sim_late = false;
	run_by(3000, 100);
	ks = 65000;
	kid = 250;
	bad = zero = no_send = no_co = early = 0;
	int restarts = 0;
	for (int i = 0; i < SOAK_REKEYS; i++) {
		uint8_t old = kid;
		bool by_co = i % 3 == 2;
		out_n = 0;
		kid = (uint8_t)(kid % 255u + 1u);
		ks = otar_ks_after(ks);
		uint8_t fill = (uint8_t)(i % 251 + 1);	// never an all-zero key: that one is not stored
		rekey_msg(&m, ks, kid, fill, by_co ? 0 : OTAR_RK_CLOCK);
		m.changeover = by_co ? 0u : v_now()->otar.now_min + 5u;
		deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
		run_by(2000, 100);
		no_send += !(last_of(OTAR_ACK, &r) && r.result == OTAR_ACK_STORED && r.keyset == ks && keys.ks_next == ks &&
			     keys.kid_next[0] == kid);
		bad += !keys_exact(-1) || !tek[old].used || tek[kid].k[0] != fill;
		zero += tek[0].used;
		run_by(5u * 60000u + 30000u, 1000);
		if (by_co) {
			uint8_t gk[32];
			otar_addr_t ga = { PEER_ID, 9 };
			otar_group_mac_key(tek[kid].k, OTAR_GK_CO, gk);
			memset(&m, 0, sizeof m);
			m.net_id = NET_ID;
			m.rank = 1;
			m.msgnum = ++peer_msgnum;
			m.keyset = ks;
			m.kid = kid;
			deliver(PEER_ID, 9, true, buf, otar_changeover_build(buf, &ga, gk, &m));
		}
		run_by(30000, 1000);
		no_co += !(keys.ks_active == ks && keys.kid_active[0] == kid && !(keys.flags & OTAR_F_NEXT));
		bad += !keys_exact(-1) || !tek[old].used;
		if (i % 7 == 3) {
			early++;
			run_by(4u * 60000u, 1000);
			bad += !keys_exact(-1) || !tek[old].used;
			continue;
		}
		run_by(20u * 60000u, 1000);
		bad += !keys_exact(-1) || !tek[old].used;
		if (i % 50 == 25) {	// a restart ends the overlap: the previous key goes at once
			restarts++;
			restart();
			sim_prev_live = false;
			run_by(2000, 100);
			bad += !keys_exact(-1) || tek[old].used;
		}
		run_by(10u * 60000u, 1000);
		bad += !keys_exact(-1) || tek[old].used;
		run_by(4u * 60000u, 1000);
	}
	CHECK(no_send == 0);
	CHECK(no_co == 0);
	CHECK(bad == 0);
	CHECK(zero == 0);
	CHECK(early > 80 && restarts >= 10 && keys.ks_active == 86);
	radio_sim = false;
	sim_prev_live = false;
	view.dmr.target_id = 0;
}

// A member 32,767 rekeys or more behind (36): it can't take the net's key, so it says it must join again instead of
// "Requesting rekey", and Check all members shows it so instead of "other key". Found by review, 2026-11-30
static void test_far_behind(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_km[32], kcv_a[3], kcv_n[3];
	uint32_t b;
	otar_msg_t m, r;
	ui_rc_member_t mr;
	// The net control on keyset 5: a member that says 30,000 looks 29,995 ahead, so it is far behind; one on 65,534
	// (7 behind, across the top) is behind
	nc_two(&b, b_km);
	keys_on(77, 0x10, 5);
	kcv_of(0x10, kcv_a);
	kcv_of(0x78, kcv_n);
	run(3000);
	rollcall_two(b, b_km, 5, 0, 30000, kcv_a, kcv_n);
	CHECK(rc_of(PEER_ID, &mr) && mr.state == UI_RC_OK);
	CHECK(rc_of(b, &mr) && mr.state == UI_RC_REJOIN && mr.keyset == 30000);
	nc_two(&b, b_km);
	keys_on(77, 0x10, 5);
	run(3000);
	rollcall_two(b, b_km, 5, 0, 65534, kcv_a, kcv_n);
	CHECK(rc_of(b, &mr) && mr.state == UI_RC_BEHIND);
	// The engine a member on keyset 30,000: the authority's active key, keyset 5 flagged now, is "old" to it; it stops
	// asking and says it must join again
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 30000);
	run(1000);
	rekey_msg(&m, 5, 80, 0x24, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_OLD && keys.ks_active == 30000);
	CHECK(hello_state() == UI_HELLO_REJOIN);
	// ... while one a few behind across the top takes it
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 65533);
	run(1000);
	rekey_msg(&m, 3, 80, 0x24, OTAR_RK_NOW);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && hello_state() != UI_HELLO_REJOIN);
}

// A member asked by its net control for its HELLO (SAYHELLO, 43.3) says one, with its keysets, the check value and
// its clock's flag; at most one a minute however often it is asked; a SAYHELLO under another MAC key is nothing
static void test_sayhello_member(void)
{
	uint8_t buf[OTAR_MSG_MAX], bad[32];
	otar_msg_t m, r;
	otar_addr_t pa = { PEER_ID, ENGINE_ID };
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(120000);		// its own HELLO at the start, answered or not, is over
	hello_up_to_date();
	run(5000);
	out_n = 0;
	memset(bad, 0xEE, sizeof bad);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	m.rank = 1;
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_sayhello_build(buf, &pa, bad, &m));
	run(10000);
	CHECK(out_n == 0);
	memset(&m, 0, sizeof m);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SAYHELLO, &m, buf));
	run(10000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO && r.keyset == 4 && (r.flags & OTAR_HELLO_KCV));
	hello_up_to_date();
	run(2000);
	int was = out_n;
	memset(&m, 0, sizeof m);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SAYHELLO, &m, buf));
	run(10000);
	CHECK(out_n == was);		// a minute hasn't passed
	run(60000);
	memset(&m, 0, sizeof m);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_SAYHELLO, &m, buf));
	run(10000);
	CHECK(out_n == was + 1 && last_out(&r) && r.type == OTAR_HELLO);
}

// Leave the net tells the net control (LEFT, 43.4), which takes it as a revoke and tells the net. A LEFT under
// another MAC key, or from a net control ranked above the authority, is nothing
static void test_left(void)
{
	uint8_t buf[OTAR_MSG_MAX], bad[32], pub[32], km[32];
	uint32_t c;
	otar_msg_t m, r;
	otar_member_t e;
	// The engine a member: Leave sends LEFT to its net control (the test), sealed before its key pair went
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(120000);
	hello_up_to_date();
	run(5000);
	out_n = 0;
	ui_svc_net_leave(v_now());
	run(3000);
	CHECK(out_n == 1 && out_open(0, &r) && r.type == OTAR_LEFT);
	// The engine net control 1: a member's LEFT, its MAC checked: revoked, marked left, the net told
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(2, &c, pub, km);
	roster_add(c, 0, pub);
	run(3000);
	otar_addr_t pa = { PEER_ID, ENGINE_ID };
	memset(bad, 0xEE, sizeof bad);
	memset(&m, 0, sizeof m);
	m.net_id = NET_ID;
	m.msgnum = ++peer_msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, otar_left_build(buf, &pa, bad, &m));
	run(2000);
	CHECK(otar_roster_find(PEER_ID, &e) && !(e.flags & OTAR_M_REVOKED));
	out_n = 0;
	memset(&m, 0, sizeof m);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_LEFT, &m, buf));
	run(2000);
	CHECK(otar_roster_find(PEER_ID, &e) && (e.flags & OTAR_M_REVOKED) && (e.flags & OTAR_M_LEFT));
	run(120000);
	CHECK(raw_to(c, OTAR_ROSTER) >= 1);	// the other member told
	CHECK(otar_roster_find(PEER_ID, &e) && !(e.flags & OTAR_M_UNTOLD) && (e.flags & OTAR_M_LEFT));
}

// Found on air 2026-11-30: a member that missed a take over (NC 1 lost, NC 2 took over) and is asking NC 1 for keys
// meanwhile gets NC 2's roster. The take over's entry is ranked above its sender by its nature: it is asked about
// (ASKED, the question on the Net screen), not refused; accepted, NC 1 is revoked and NC 2 is the authority. A backup
// still can't add or rank an entry above itself
static void test_missed_takeover_roster(void)
{
	uint8_t buf[OTAR_MSG_MAX], pub1[32], km1[32], pub9[32], km9[32];
	uint32_t nc1, x;
	otar_msg_t m, r;
	otar_member_t e;
	ui_net_view_t nv;
	setup(0);
	other_member(6, &nc1, pub1, km1);
	roster_add(nc1, 1, pub1);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	run(40000);		// its HELLO to NC 1, unanswered
	out_n = 0;
	e = (otar_member_t){ .id = nc1, .rank = 1, .flags = OTAR_M_REVOKED };
	memcpy(e.pub, pub1, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(3000);
	ui_svc_net_view(&nv);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_ASKED && nv.pend);
	CHECK(ui_svc_net_accept(true) == UI_NET_OK);
	run(3000);
	CHECK(otar_roster_find(nc1, &e) && (e.flags & OTAR_M_REVOKED));
	// A new entry ranked 1 from NC 2 (not a take over): refused as before
	other_member(9, &x, pub9, km9);
	e = (otar_member_t){ .id = x, .rank = 1 };
	memcpy(e.pub, pub9, 32);
	memset(&m, 0, sizeof m);
	m.rank = 2;
	otar_member_pack(&e, m.rec);
	setup(0);
	roster_add(nc1, 1, pub1);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(3000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && !otar_roster_find(x, &e));
}

// Found on air 2026-11-30: a member zeroized and joined again has a new key pair under the same DMR ID. The net
// control that had worked out the pair keys with its old one went on sealing INVENTORY (and ROSTER, LOCATE...) under
// them until it restarted, and the member dropped them unread: a roll call after the rejoin got no answer
static void test_rejoin_pair_keys(void)
{
	uint32_t b;
	uint8_t pub[32], km[32], pub2[32], uk2[32], km2[32], priv2[32];
	x25519_ws_t ws;
	otar_msg_t r;
	otar_member_t e;
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	other_member(3, &b, pub, km);
	roster_add(b, 0, pub);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_inventory(v_now(), b) == UI_NET_OK);
	run(3000);
	CHECK(out_n >= 1 && open_to(out_n - 1, b, km, &r) && r.type == OTAR_INVENTORY);
	run(30000);
	// The member joins again: a new key pair, its entry replaced as a join replaces it
	for (int i = 0; i < 32; i++)
		priv2[i] = (uint8_t)(i * 7 + 99);
	x25519_public(pub2, priv2, &ws);
	CHECK(otar_pair_keys(priv2, eng_pub, NET_ID, b, ENGINE_ID, uk2, km2, &ws));
	e = (otar_member_t){ .id = b, .rank = 0 };
	memcpy(e.pub, pub2, 32);
	CHECK(otar_roster_put(&e));
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_inventory(v_now(), b) == UI_NET_OK);
	run(3000);
	CHECK(out_n >= 1 && open_to(out_n - 1, b, km2, &r) && r.type == OTAR_INVENTORY);	// under the new pair keys
}

// ===================== key check-in (otar.md 44)
// The engine's spread before a check-in (hop_spread), and its UI events by kind
static uint32_t hop_spread_of(uint32_t id)
{
	return ((id * 2654435761u) >> 8) % 90000u;
}
static int hop_n, back_n, fail_n;
static void hop_count(void)
{
	static int seen;
	if (ev_n == seen)
		return;
	seen = ev_n;
	if (ev_last.kind == UI_EV_NET_HOP)
		hop_n++;
	else if (ev_last.kind == UI_EV_NET_HOP_BACK)
		back_n++;
	else if (ev_last.kind == UI_EV_NET_HOP_FAIL)
		fail_n++;
}
// Run in steps of 100 ms with the radio task's part (run_by), counting the check-in's events (one per tick at most)
static void run_c(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 100) {
		run_by(100, 100);
		hop_count();
	}
}
static uint16_t ci_net, ci_work;
// The user's channel: FM CALL at zone 2, position 5
static void ci_work_chan(void)
{
	dmr_channel("FM CALL", 446000000u, 1, 1);
	view.ch.mode = RADIO_MODE_FM;
	view.channel_number = ci_work;
	view.vfo = false;
	view.zone_index = 2;
	view.zone_pos = 5;
}
static void ci_net_chan(void)
{
	dmr_channel("AES TEST", 464500000u, 1, 1);
	view.ch.kind = CODEPLUG_KIND_DMR_AES;
	view.channel_number = ci_net;
	view.zone_index = 0;
	view.zone_pos = 0;
}
// The UI's part of a check-in: it went, and is on the net's channel
static void ci_went(void)
{
	ui_svc_net_hop_went(true);
	ci_net_chan();
}

// The engine net control 1: its schedule goes with the net's channel, and a new schedule goes to every member at once
static void test_checkin_nc(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	dmr_channel("AES TEST", 464500000u, 1, 1);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_set_channel(v_now()) == UI_NET_OK);
	run(1000);
	otar_msg_t r, m;
	uint8_t buf[OTAR_MSG_MAX];
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_NETCHAN && r.has_sched && r.sched == 0 && r.sched_at == 0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	uint32_t now_min = v_now()->otar.now_min;
	CHECK(ui_svc_net_set_schedule(v_now(), OTAR_SCHED_HOURS | 1u) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 2 && last_out(&r) && r.type == OTAR_NETCHAN && r.has_sched && r.sched == (OTAR_SCHED_HOURS | 1u) &&
	      r.sched_at == now_min + 60u && r.chan.rx_hz == 464500000u);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	CHECK(ui_svc_net_set_schedule(v_now(), 0) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 3 && last_out(&r) && r.type == OTAR_NETCHAN && r.has_sched && r.sched == 0);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
}

// A member learns the net's schedule from net control 1's NETCHAN and, off the net's channel, goes there by itself after
// each scheduled rekey, asks, takes the key and comes back to where it was; not answered, again a minute later; at the
// changeover without the key it says so once; never when it can't leave its channel
static void test_checkin(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	radio_sim = true;	// the next key changes over by the clock
	chans_n = 0;
	ci_net = chan_add("AES TEST", 464500000u, 464500000u, 1, 1, true, 0);
	ci_work = chan_add("FM CALL", 446000000u, 446000000u, 1, 1, false, 0);
	ci_net_chan();
	view.state = RS_IDLE;
	view.scan = SCAN_OFF;
	radio_silence_flag = false;
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	memcpy(live.otar_chan.name, "AES TEST", 8);
	out_n = 0;
	run(25000 + jit(2));
	CHECK(out_n == 1);
	hello_up_to_date();

	// Net control 1's NETCHAN with its schedule, a rekey every hour, the next in 3 minutes: kept
	uint32_t at = v_now()->otar.now_min + 3u;
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	m.sched = OTAR_SCHED_HOURS | 1u;
	m.sched_at = at;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_STORED);
	CHECK(live.otar_msched == (OTAR_SCHED_HOURS | 1u) &&
	      (((uint32_t)live.otar_msched_at[0] << 16) | ((uint32_t)live.otar_msched_at[1] << 8) | live.otar_msched_at[2]) == at);

	// A schedule coded wrong (hours with no count): the message dropped, the schedule kept
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	m.sched = OTAR_SCHED_HOURS;
	m.sched_at = at;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == -1 && live.otar_msched == (OTAR_SCHED_HOURS | 1u));

	// On the net's channel through the rekey and its changeover: no check-in, the run reaches it there
	hop_n = back_n = fail_n = 0;
	run_c((uint32_t)(at + 16u - v_now()->otar.now_min) * 60000u);
	CHECK(hop_n == 0);

	// The next hour, on the user's channel: nothing until 2 minutes after the rekey and this radio's spread
	ci_work_chan();
	uint32_t c2 = at + 60u;
	uint32_t spread = hop_spread_of(ENGINE_ID);
	uint32_t to_go = (c2 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) + spread;
	run_c(to_go - 1000u);
	CHECK(hop_n == 0);
	out_n = 0;
	run_c(2000);
	CHECK(hop_n == 1 && ev_last.kind == UI_EV_NET_HOP && ev_last.index == ci_net &&
	      memcmp(ev_last.name, "AES TEST", 9) == 0);
	CHECK(out_n == 0);	// nothing sent from the user's channel
	// The UI went: the HELLO at once there
	ci_went();
	run_c(300);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_HELLO);
	// The net control's answer: the run's key, changing over at the quarter hour
	rekey_msg(&m, 5, 78, 0x20, OTAR_RK_CLOCK);
	m.changeover = c2 + 15u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(1000);
	CHECK(v_now()->otar.has_next && back_n == 0);
	// ... and back once the answers have settled: to zone 2, position 5, no scan, the answer had
	run_c(4000);
	CHECK(back_n == 1 && ev_last.kind == UI_EV_NET_HOP_BACK && ev_last.ok && ev_last.index == 5 &&
	      ev_last.id == 2u);
	// The radio dropped the way back (a reply of its own went out: found on air 2026-12-03), still on the net's
	// channel: asked again once it isn't transmitting, the same way back
	view.state = RS_TX;
	view.tx_auto = true;
	run_c(6000);
	CHECK(back_n == 1);
	view.state = RS_IDLE;
	view.tx_auto = false;
	run_c(200);
	CHECK(back_n == 2 && ev_last.kind == UI_EV_NET_HOP_BACK && ev_last.ok && ev_last.index == 5 &&
	      ev_last.id == 2u);
	// ... a key pressed on the way: the user's own doing, not asked again
	ui_svc_net_hop_user();
	run_c(12000);
	CHECK(back_n == 2);
	ci_work_chan();
	back_n = 1;	// the counts below as before
	// Done for this hour: no other check-in, no failure said, nothing sent from here
	out_n = 0;
	run_c(40u * 60000u);
	CHECK(hop_n == 1 && fail_n == 0 && out_n == 0);

	// The hour after (the key changed over by the clock): not answered. Back after 20 s, again a minute later
	uint32_t c3 = c2 + 60u;
	run_c((c3 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) + spread + 1000u);
	CHECK(hop_n == 2);
	ci_went();
	run_c(19000);
	CHECK(back_n == 1);
	run_c(2000);
	CHECK(back_n == 2 && !ev_last.ok);
	ci_work_chan();
	run_c(58000);
	CHECK(hop_n == 2);
	run_c(3000);
	CHECK(hop_n == 3);
	// The UI couldn't go (a menu open): again a minute later, nothing restored
	ui_svc_net_hop_went(false);
	run_c(59000);
	CHECK(hop_n == 3 && back_n == 2);
	run_c(2000);
	CHECK(hop_n == 4);
	// A key pressed while there: back at once, before any answer
	ci_went();
	run_c(1000);
	ui_svc_net_hop_user();
	run_c(200);
	CHECK(back_n == 3);
	ci_work_chan();
	// A call on the user's channel: no check-in while it lasts, nor for 5 s after it
	view.state = RS_RX;
	run_c(70000);
	CHECK(hop_n == 4);
	view.state = RS_IDLE;
	view.last_rx_ms = now_ms;
	run_c(4500);
	CHECK(hop_n == 4);
	run_c(1000);
	CHECK(hop_n == 5);
	ui_svc_net_hop_went(false);
	// Radio silence, dual watch, a scan stopped on a signal: none
	radio_silence_flag = true;
	run_c(70000);
	CHECK(hop_n == 5);
	radio_silence_flag = false;
	view.scan = SCAN_DUAL;
	run_c(70000);
	CHECK(hop_n == 5);
	view.scan = SCAN_ZONE;
	view.scan_phase = SCAN_PH_HOLD;
	run_c(70000);
	CHECK(hop_n == 5);
	// A zone scan listening: it goes, and the way back starts the scan again
	view.scan_phase = SCAN_PH_LISTEN;
	run_c(1000);
	CHECK(hop_n == 6);
	ci_went();
	view.scan = SCAN_OFF;
	run_c(21000);
	CHECK(back_n == 4 && (ev_last.id >> 24) == SCAN_ZONE);
	ci_work_chan();
	// The changeover passed without the key: said once, then tries every 5 minutes
	run_c((c3 + 15u - v_now()->otar.now_min) * 60000u + 1000u);
	CHECK(fail_n == 1 && ev_last.kind == UI_EV_NET_HOP_FAIL && memcmp(ev_last.name, "AES TEST", 9) == 0);
	int h = hop_n;
	run_c(5u * 60000u + 1000u);
	CHECK(fail_n == 1 && hop_n == h + 1);
	ui_svc_net_hop_went(false);

	// No schedule from net control 1 (it turned it off): no check-in
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	CHECK(live.otar_msched == 0);
	h = hop_n;
	run_c(2u * 60u * 60000u);
	CHECK(hop_n == h);

	// The schedule again. On the net's channel the run's key reaches it; tuned away after that, before the changeover:
	// it has the key, no check-in and nothing said
	ci_net_chan();
	uint32_t c5 = v_now()->otar.now_min + 3u;
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	m.sched = OTAR_SCHED_HOURS | 1u;
	m.sched_at = c5;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run_c((c5 + 1u - v_now()->otar.now_min) * 60000u);
	rekey_msg(&m, 9, 90, 0x30, OTAR_RK_CLOCK);
	m.changeover = c5 + 15u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(2u * 60000u);
	CHECK(v_now()->otar.has_next);
	ci_work_chan();
	h = hop_n;
	int f = fail_n;
	run_c(20u * 60000u);
	CHECK(hop_n == h && fail_n == f);

	// Started without a clock on the user's channel, after the next changeover; its own Ask for the key answered
	// "up to date" there, the clock with it: it holds that hour's key, no check-in and nothing said (found on air)
	uint32_t c6 = c5 + 60u;
	run_c((c6 + 1u - v_now()->otar.now_min) * 60000u);
	no_clock = true;
	run_c(19u * 60000u);
	CHECK(ui_svc_net_request_keys(v_now()) == UI_NET_OK);
	run_c(1000);
	hello_up_to_date();
	no_clock = false;
	h = hop_n;
	f = fail_n;
	run_c(30u * 60000u);
	CHECK(hop_n == h && fail_n == f);

	// A real-time clock three years ahead, past that "hour's" changeover (found on air: a member started at day 1152
	// said "Key check failed" at once, a held banner): nothing said by a clock that isn't GPS's or the net's
	clock_rtc = true;
	clock_ahead_min = 3 * 365 * 1440 + 30;
	run_c(3u * 60000u);
	CHECK(fail_n == f);
	// GPS puts it right: the next hour's check-in as usual, the key taken, nothing said
	clock_rtc = false;
	clock_ahead_min = 0;
	uint32_t c7 = c6 + 60u;
	while (c7 <= v_now()->otar.now_min)
		c7 += 60u;
	h = hop_n;
	run_c((c7 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) + spread + 1000u);
	CHECK(hop_n > h);
	ci_went();
	run_c(300);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	rekey_msg(&m, 11, 99, 0x40, OTAR_RK_CLOCK);
	m.changeover = c7 + 15u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(6000);
	CHECK(v_now()->otar.has_next && ev_last.kind == UI_EV_NET_HOP_BACK && ev_last.ok && fail_n == f);
	ci_work_chan();

	// A keyset behind (it missed an hour): the net control answers its check-in with the active key flagged now, and
	// the run's key 20 s later. It stays for that one too, then comes back holding both
	uint32_t c8 = c7 + 60u;
	run_c((c7 + 20u - v_now()->otar.now_min) * 60000u);	// keyset 11 changed over
	h = hop_n;
	int b = back_n;
	run_c((c8 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) + spread + 1000u);
	CHECK(hop_n == h + 1);
	ci_went();
	run_c(300);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	rekey_msg(&m, 12, 100, 0x41, OTAR_RK_NOW);	// the net's active key: the hour this radio missed
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(15000);
	CHECK(v_now()->otar.keyset == 12 && !v_now()->otar.has_next && back_n == b);	// still there, waiting
	rekey_msg(&m, 13, 101, 0x42, OTAR_RK_CLOCK);	// the run's key
	m.changeover = c8 + 15u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(6500);	// the settle counts from the end of the ACK (names, 45); within HOP_TUNE_MS of the way back
	CHECK(v_now()->otar.has_next && back_n == b + 1 && ev_last.ok);
	ci_work_chan();
	run_c(30u * 60000u);
	CHECK(hop_n == h + 1 && fail_n == f && v_now()->otar.keyset == 13);

	radio_sim = false;
}

// ===================== key expiry (otar.md 46)
// Run for ms in steps of a minute's ticks, the outbox emptied between (a long silence fills it with nothing)
static void run_long(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 60000u) {
		out_n = 0;
		run(ms - t < 60000u ? ms - t : 60000u);
	}
}
static uint8_t own_entry_flags(uint32_t id)
{
	otar_member_t e;
	return otar_roster_find(id, &e) ? e.flags : 0xFFu;
}
static int xp_expired_n(void)
{
	return live.otar_xp_bits[0] & (uint8_t)(SETTINGS_XP_EXPIRED >> 24);
}
// Net control 1's ROSTER with this radio's own entry and limit code: a contact (taken under its key alone, as with key
// updates off)
static void xp_contact(uint8_t code)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;
	otar_member_t e;
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.flags = (uint8_t)(code << OTAR_M_XP_SHIFT);
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
}

// The member: its limit from its own entry; asks for the key by itself at half of it on the net's channel; out of touch
// past it, the net's keys erased (FORGET) once and said; a contact ends that. Across a power-off the time off counts by
// a trusted clock, not by a backed clock gone three years ahead; without a clock the time since the start alone
static void test_xp_member(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	otar_member_t e;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	memset(&live.otar_chan, 0, sizeof live.otar_chan);	// no net channel: on it wherever it is
	saved = live;
	out_n = 0;
	run(25000 + jit(2));
	hello_up_to_date();

	// Net control 1's ROSTER with this radio's own entry, a 2 h limit: kept with its limit
	memset(&e, 0, sizeof e);
	e.id = ENGINE_ID;
	e.flags = 1u << OTAR_M_XP_SHIFT;
	memcpy(e.pub, eng_pub, 32);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	otar_member_pack(&e, m.rec);
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ROSTER, &m, buf));
	run(1000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_STORED);
	CHECK(own_entry_flags(ENGINE_ID) == (1u << OTAR_M_XP_SHIFT));

	// Half the limit without a word from the net: a HELLO of its own, answered: in touch again, nothing erased at 2 h
	int f0 = req_forget;
	run_long(59u * 60000u);
	out_n = 0;
	run(62000u + jit(2));
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();
	run_long(65u * 60000u);
	CHECK(req_forget == f0 && !xp_expired_n());

	// Nothing answered from here (the HELLOs go unheard): 2 h after the last answer, the keys erased and said, once
	uint32_t ev0 = (uint32_t)ev_n;
	run_long(56u * 60000u);
	CHECK(req_forget == f0 + 1 && xp_expired_n());
	CHECK(ev_n > (int)ev0 && ev_last.kind == UI_EV_NET_EXPIRED && ev_last.index == 2);
	run_long(60u * 60000u);
	CHECK(req_forget == f0 + 1);

	// A message from the net control: in touch, the mark cleared, so a later silence erases again
	xp_contact(1);
	run(2000);
	CHECK(!xp_expired_n());

	// Off for 3 hours after that contact, by GPS: erased within seconds of the start
	run(15u * 60000u);	// the contact's minute saved by the trusted clock
	restart();
	now_ms += 3u * 3600000u;
	run(3000);
	CHECK(req_forget == f0 + 2 && xp_expired_n());

	// A contact; off 1 hour; the backed clock three years ahead at the start: the jump isn't taken for time off
	xp_contact(1);
	run(15u * 60000u);
	CHECK(!xp_expired_n());
	restart();
	now_ms += 3600000u;
	clock_rtc = true;
	clock_ahead_min = 3 * 365 * 1440;
	run(5000);
	CHECK(req_forget == f0 + 2);
	// ... and back on GPS the time off is right: an hour plus the minutes since, under the limit
	clock_rtc = false;
	clock_ahead_min = 0;
	run(5000);
	CHECK(req_forget == f0 + 2);

	// No clock at the start: the time off can't be counted; the limit's 2 h since the start do it
	xp_contact(1);
	run(15u * 60000u);
	restart();
	now_ms += 5u * 3600000u;
	no_clock = true;
	run(5000);
	CHECK(req_forget == f0 + 2);
	run_long(121u * 60000u);
	CHECK(req_forget == f0 + 3);
	no_clock = false;

	// Held by its net control: "held: needs approval" is shown and asked again later, but isn't a contact: the erase
	// still comes 2 h after the last one (counted as one, it would come an hour later). The key back first (the last
	// erase turned key updates off)
	keys_on(77, 0x10, 4);
	xp_contact(1);
	uint32_t mins = 0;
	bool asked = false;
	while (!asked && mins < 100u) {
		out_n = 0;
		run(60000u);
		mins++;
		if (last_out(&r) && r.type == OTAR_HELLO) {
			if (mins >= 59u)
				asked = true;	// at half the limit
			else {
				hello_up_to_date();	// a try left from the silence before: answered, the last contact
				mins = 0;
			}
		}
	}
	CHECK(asked);
	hello_held();
	CHECK(hello_state() == UI_HELLO_HELD);
	run_long((115u - mins) * 60000u);
	CHECK(req_forget == f0 + 3);
	out_n = 0;
	run_long(10u * 60000u);
	CHECK(req_forget == f0 + 4 && xp_expired_n());

	// No limit (Off): no erase however long
	xp_contact(0);
	CHECK(own_entry_flags(ENGINE_ID) == 0);
	run_long(5u * 3600000u);
	CHECK(req_forget == f0 + 4);
}

// A member told "held" (46): shown, the key asked for no faster; once a key comes (the net control approved it), "held"
// is over
static void test_xp_held_member(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	memset(&live.otar_chan, 0, sizeof live.otar_chan);
	saved = live;
	out_n = 0;
	run(25000 + jit(2));
	hello_held();
	CHECK(hello_state() == UI_HELLO_HELD);
	// Not asked again for a minute (hello_gap: 1, then 5, then 15 minutes)
	out_n = 0;
	run(50000u);
	CHECK(count_to(PEER_ID, OTAR_HELLO) == 0 && hello_state() == UI_HELLO_HELD);
	// Approved: the net control's key comes; stored, "held" is over
	rekey_msg(&m, 5, 78, 0x22, 0);
	m.changeover = 0;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(3000);
	CHECK(ack_of(PEER_ID, kmac, m.msgnum) == OTAR_ACK_STORED);
	CHECK(hello_state() == UI_HELLO_GOT);
}

static void xp_hello(uint32_t num, uint8_t *buf)
{
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.msgnum = num;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
}

// The net control: the limit sent to the member in its own entry; silent past it, held: its HELLO unanswered, the rekey
// run's key not sent, shown held; approved, the key goes. A recorded HELLO doesn't count as heard. The hold and the time
// heard outlast a restart; joining again in person releases it; Off forgets it
static void test_xp_nc(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r;
	otar_member_t e;
	uint32_t id;
	uint8_t state, tries;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	run(3000);

	// Refused: this radio, an unknown code, a member not on the roster
	CHECK(ui_svc_net_set_expiry(v_now(), ENGINE_ID, 1) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, OTAR_XP_CODES) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_set_expiry(v_now(), 4699999u, 1) == UI_NET_NO_MEMBER);
	// 2 h: the entry to the member itself, with its limit; stored here with it
	out_n = 0;
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, 1) == UI_NET_OK);
	run(2000);
	CHECK(own_entry_flags(PEER_ID) == (1u << OTAR_M_XP_SHIFT));
	CHECK(last_out(&r) && r.type == OTAR_ROSTER && otar_member_unpack(r.rec, OTAR_REC_LEN, &e) && e.id == PEER_ID &&
	      e.flags == (1u << OTAR_M_XP_SHIFT));
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	// ... and on a run to every member, its own entry with the rest
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	bool own = false;
	for (int k = 0; k < 4 && !own; k++) {
		run(1000);
		if (!last_out(&r) || r.type != OTAR_ROSTER)
			continue;
		own = otar_member_unpack(r.rec, OTAR_REC_LEN, &e) && e.id == PEER_ID && e.flags == (1u << OTAR_M_XP_SHIFT);
		memset(&m, 0, sizeof m);
		m.result = OTAR_ACK_STORED;
		m.echo = r.msgnum;
		deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	}
	CHECK(own);
	run(ACK_WAIT_TEST_MS);

	// Heard: answered. 1 h 55 min later, still answered
	out_n = 0;
	xp_hello(5000, buf);
	run(2500);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && !ui_svc_net_held(PEER_ID));
	run_long(115u * 60000u);
	out_n = 0;
	xp_hello(5001, buf);
	run(2500);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT && !ui_svc_net_held(PEER_ID));
	// Heard then: not held an hour on, past 2 h from the limit's start
	run_long(60u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	// A recording of that HELLO 1 h 59 min on doesn't count as heard: held 2 h after the real one
	run_long(59u * 60000u);
	xp_hello(5001, buf);
	run(2500);
	run_long(2u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID) && ui_svc_net_held_count() == 1);
	CHECK((ui_svc_net_member_flags(1) & UI_NET_M_HELD) || (ui_svc_net_member_flags(0) & UI_NET_M_HELD));
	// Held: its HELLO gets only "held: needs approval", no key and no catch-up
	out_n = 0;
	xp_hello(5002, buf);
	run(3000);
	CHECK(sent_to(PEER_ID) == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_APPROVAL &&
	      r.echo == 5002 && r.keyset == 0);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 0);
	// The same HELLO again (a recording) gets nothing more
	out_n = 0;
	xp_hello(5002, buf);
	run(3000);
	CHECK(sent_to(PEER_ID) == 0);
	// A rekey run: shown held, its key not sent
	CHECK(ui_svc_net_rekey(v_now(), 60) == UI_NET_OK);
	run(5000);
	CHECK(ui_svc_net_rekey_member(0, &id, &state, &tries) && id == PEER_ID && state == UI_RK_HELD);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 0);
	// The hold outlasts a restart
	restart();
	run(5000);
	CHECK(ui_svc_net_held(PEER_ID));
	// Approved: the run's key goes, and a HELLO is answered again
	CHECK(ui_svc_net_approve(v_now(), 4699999u) == UI_NET_NO_MEMBER);
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK && !ui_svc_net_held(PEER_ID));
	out_n = 0;
	run(5000);
	CHECK(count_to(PEER_ID, OTAR_REKEY) == 1);
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_NO_MEMBER);	// not held any more

	// Heard by GPS 90 minutes on, then this radio off 40 minutes: the minute heard was saved, not held at its start
	run_long(90u * 60000u);
	out_n = 0;
	xp_hello(5003, buf);
	run(2500);
	run(15u * 60000u);
	restart();
	now_ms += 40u * 60000u;
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID));
	// Heard again, then off 3 hours: held at its start
	xp_hello(5004, buf);
	run(2500);
	run(15u * 60000u);
	restart();
	now_ms += 3u * 3600000u;
	// Its HELLO in the first tick, before the slots' first look: held first, not taken as a contact
	xp_hello(5005, buf);
	run(3000);
	CHECK(ui_svc_net_held(PEER_ID));
	// Joined again in person: released
	ui_svc_net_member_added(PEER_ID);
	CHECK(!ui_svc_net_held(PEER_ID));
	// Heard every 20 minutes for 3 hours (its quarters never change), then this radio off 10 minutes: the minute is
	// saved every 10 minutes all the same, so the time off counts from near the end, not from 3 hours back
	for (uint32_t k = 0; k < 9u; k++) {
		run_long(20u * 60000u);
		xp_hello(5100u + k, buf);
		run(2500);
	}
	restart();
	now_ms += 10u * 60000u;
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID));
	run_long(60u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	ui_svc_net_member_added(PEER_ID);
	// Idle with GPS and nobody heard: nothing saved (the minute was moved every 10 minutes, 8 writes an hour on the
	// bench, 2026-12-05). Heard once: the minute saved once, at the next tick, then nothing until a quarter changes
	run(3000);
	unsigned n0 = xp_save_n;
	run_long(29u * 60000u);
	CHECK(xp_save_n == n0);
	xp_hello(5200, buf);
	run(2500);
	CHECK(xp_save_n == n0 + 1u && ((uint32_t)saved.otar_xp_touch[0] << 16 | (uint32_t)saved.otar_xp_touch[1] << 8 |
	      saved.otar_xp_touch[2]) + 1u >= v_now()->otar.now_min);
	run_long(29u * 60000u);
	CHECK(xp_save_n == n0 + 1u);
	run_long(2u * 60000u);
	CHECK(xp_save_n == n0 + 2u);	// its first quarter (30 minutes) gone silent
	ui_svc_net_member_added(PEER_ID);
	// Silent 1 h 40 min (three quarters saved, 90 minutes, with a minute up to 10 older), then this radio off 5
	// minutes: it starts 95 to 105 minutes in, never more than the 105 there were. Not held 10 minutes on, held by 26:
	// late by under a quarter, never early
	run_long(100u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	restart();
	now_ms += 5u * 60000u;
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID));
	run_long(10u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	run_long(16u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));
	// A hold saved for a slot it has no member in: nobody held while the slots are in the order saved ...
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK);
	run(3000);
	CHECK(saved.otar_xp_bits[3] == 0 && (saved.otar_xp_bits[0] & 0x78u) != 0);	// no hold, a check saved
	saved.otar_xp_bits[2] |= 0x01u;		// slot 8 held
	restart();
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID));
	// ... and when they aren't (the order changed by a power cut before it was saved), every member with a limit
	saved.otar_xp_bits[2] |= 0x01u;
	saved.otar_xp_bits[0] ^= 0x08u;
	restart();
	CHECK(ui_svc_net_held(PEER_ID));	// before the first tick too: a hold saved counts for all
	run(3000);
	CHECK(ui_svc_net_held(PEER_ID) && ui_svc_net_held_count() == 1);
	ui_svc_net_member_added(PEER_ID);
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID));
	// Heard just after a restart, before the first tick: counted as heard, never held for the time off before it
	restart();
	now_ms += 100u * 60000u;
	xp_hello(5006, buf);
	run(3000);
	run_long(30u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	run_long(91u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));	// held 2 h after that HELLO: Off below must free a held slot
	// Off: forgotten, never held
	run(ACK_WAIT_TEST_MS);
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, 0) == UI_NET_OK);
	run(2000);
	CHECK(own_entry_flags(PEER_ID) == 0);
	run_long(4u * 3600000u);
	CHECK(!ui_svc_net_held(PEER_ID) && ui_svc_net_held_count() == 0);
	// Its slot freed: no hold, quarter or check saved
	CHECK((live.otar_xp_bits[0] & 0x7Fu) == 0 && live.otar_xp_bits[1] == 0 && live.otar_xp_bits[2] == 0 &&
	      live.otar_xp_bits[3] == 0);
	// A limit set again: a new slot, counted from now, nothing of the held one before
	run(ACK_WAIT_TEST_MS);
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, 1) == UI_NET_OK);
	run(2000);
	CHECK(!ui_svc_net_held(PEER_ID));
	// No trusted clock: held on the millisecond clock, the hold saved with no minute (no time off counted from it), and
	// held after a restart
	no_clock = true;
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));
	run(2000);
	CHECK((saved.otar_xp_bits[3] & 1u) && saved.otar_xp_touch[0] == 0 && saved.otar_xp_touch[1] == 0 &&
	      saved.otar_xp_touch[2] == 0);
	restart();
	run(3000);
	CHECK(ui_svc_net_held(PEER_ID));
	no_clock = false;
}

// REKEYs to the member over min minutes, the outbox emptied each minute
static int xp_rekeys_over(uint32_t min)
{
	int k = 0;
	for (uint32_t t = 0; t < min; t++) {
		out_n = 0;
		run(60000u);
		k += count_to(PEER_ID, OTAR_REKEY);
	}
	return k;
}

// Approve keys (46) with no rekey run open: the net's active key goes to the member at once, flagged now, and its ACK
// ends it ("key sent"). Unanswered, tried again 1, 2, 4 and 8 minutes on, then "no answer". Approved while it is off,
// it is let in when it comes back past its limit, without a second approval. Found on air 2026-12-05: the hold was
// cleared and nothing sent, the member waiting up to 15 minutes for its own next HELLO
// A rekey's TIME (otar.md 48.1): none to a member whose last HELLO said its clock is its own GPS (it takes none),
// its REKEY flagged so. Until 2026-12-05 every member got one at every rekey by the clocks: 4 sends an hour on the
// bench for nothing. A member whose clock isn't GPS after all asks for the time; one that says it lost GPS gets it
static int sent_n(uint8_t type, uint32_t dst)
{
	int k = 0;
	for (int i = 0; i < out_n; i++)
		k += outbox[i].m[2] == type && outbox[i].dst == dst && !outbox[i].group;
	return k;
}
static bool rekey_to_peer(otar_msg_t *r)
{
	for (int i = out_n - 1; i >= 0; i--)
		if (outbox[i].m[2] == OTAR_REKEY && out_open(i, r))
			return true;
	return false;
}
static void test_rekey_time_gps(void)
{
	uint8_t buf[OTAR_MSG_MAX], b_pub[32], b_km[32];
	otar_msg_t m, r;
	uint32_t b;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(1, &b, b_pub, b_km);
	roster_add(b, 0, b_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	utc_src = UTC_SRC_GPS;
	run(3000);
	// The peer's clock is its own GPS (its HELLO); b never said
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_CLOCK | OTAR_HELLO_GPS;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(count_type(OTAR_ACK) == 1 && sent_n(OTAR_TIME, PEER_ID) == 0);
	// A rekey by the clocks: TIME to b alone; the peer's REKEY says none came
	out_n = 0;
	CHECK(ui_svc_net_rekey(v_now(), 60) == UI_NET_OK);
	run(30000);
	CHECK(sent_n(OTAR_TIME, b) == 1 && sent_n(OTAR_TIME, PEER_ID) == 0);
	CHECK(rekey_to_peer(&r) && r.flags == (OTAR_RK_CLOCK | OTAR_RK_NO_TIME));
	// Send the time by hand still goes to every member
	run(60000);
	out_n = 0;
	CHECK(ui_svc_net_send_time(v_now()) == UI_NET_OK);
	run(60000);
	CHECK(sent_n(OTAR_TIME, b) == 1 && sent_n(OTAR_TIME, PEER_ID) == 1);
	// Its clock no longer GPS (the net's: the clock flag still set): the time with the answer, and its next REKEY
	// without the flag
	run(130000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_CLOCK;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(sent_n(OTAR_TIME, PEER_ID) == 1);
	CHECK(rekey_to_peer(&r) && r.flags == OTAR_RK_CLOCK);
	// GPS again, then asking for the time (a REKEY flagged, its clock set by hand since): the time with the answer
	run(130000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_CLOCK | OTAR_HELLO_GPS;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(5000);
	CHECK(sent_n(OTAR_TIME, PEER_ID) == 0);
	run(130000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_TIME;
	peer_hand_clock = true;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	peer_hand_clock = false;
	run(5000);
	CHECK(sent_n(OTAR_TIME, PEER_ID) >= 1);
	// The net's policy sends no time: nothing flagged, no TIME (58.2) is covered by test_policy's rules

	// The member's side: a REKEY flagged no TIME while its clock is GPS: nothing more said
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	utc_src = UTC_SRC_GPS;
	run(25000);
	memset(&m, 0, sizeof m);	// its HELLO at start answered
	m.result = OTAR_ACK_CURRENT;
	m.keyset = 4;
	CHECK(last_out(&r) && r.type == OTAR_HELLO && (r.flags & OTAR_HELLO_GPS) && !(r.flags & OTAR_HELLO_TIME));
	m.echo = r.msgnum;
	kcv_of(0x10, m.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_CLOCK | OTAR_RK_NO_TIME);
	m.changeover = v_now()->otar.now_min + 60u;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(120000);
	CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_HELLO) == 0);
	// ... its clock set by hand: a HELLO asking for the time once the ACK has gone, the clock flags clear
	utc_src = UTC_SRC_HAND;
	rekey_msg(&m, 5, 78, 0x55, OTAR_RK_CLOCK | OTAR_RK_NO_TIME);
	m.changeover = v_now()->otar.now_min + 60u;
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run(1000);
	CHECK(count_type(OTAR_ACK) == 1 && count_type(OTAR_HELLO) == 0);
	run(ACK_WAIT_TEST_MS + 5000u);
	CHECK(count_type(OTAR_HELLO) == 1 && last_out(&r) && r.type == OTAR_HELLO && (r.flags & OTAR_HELLO_TIME) &&
	      !(r.flags & (OTAR_HELLO_GPS | OTAR_HELLO_CLOCK)));
	// Answered (with the time): asked no more
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_CURRENT;
	m.keyset = 4;
	m.echo = r.msgnum;
	kcv_of(0x10, m.kcv);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(1000);
	out_n = 0;
	run(20u * 60000u);
	CHECK(count_type(OTAR_HELLO) == 0);
	utc_src = UTC_SRC_GPS;
}

// Message numbers' reservation (otar.md 7.6): a net control left trying a member that never answers spends a number
// a try. Reserved 64 at a time, that was a settings save every 32 tries: about every 44 minutes at the old minute
// retries (2026-12-05), every few hours at the rekey run's backoff, all year. Reserved 1024 at a time: none in 12 hours
// of tries. And numbers still never go back after a power cut: the first after a restart is past every one sent
static uint32_t out_num(int i)
{
	const uint8_t *b = outbox[i].m;
	return (uint32_t)b[5] << 24 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 8 | b[8];
}
static void test_msgnum_idle(void)
{
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	run(3000);
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK);
	run(3000);
	unsigned n0 = mn_save_n, sent = 0;
	uint32_t top = 0;
	for (int h = 0; h < 12 * 60; h++) {
		out_n = 0;
		run(60000u);
		for (int i = 0; i < out_n; i++, sent++)
			top = out_num(i) > top ? out_num(i) : top;
	}
	CHECK(sent >= 40u && top != 0);		// tried all along: numbers spent
	CHECK(mn_save_n == n0);			// ... and no save for them
	// A power cut: numbering goes on past all that was sent
	restart();
	out_n = 0;
	run(3000);
	CHECK(mn_save_n == n0 + 1u);		// the restart's reservation, once
	CHECK(ui_svc_net_rekey(v_now(), 0) == UI_NET_OK || out_n > 0);
	for (int k = 0; k < 600 && out_n == 0; k++)
		run(100);
	CHECK(out_n > 0 && out_num(0) > top);
}

// As on the bench 2026-12-06: the held member asks (answered "held"), then is approved while it holds the net's key
// already (it heard every changeover): the key goes, its ACK "held already", and Approve says "sent", not "refused"
static void test_xp_approve_held_key(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r, m;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, 1) == UI_NET_OK);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(ACK_WAIT_TEST_MS);
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));
	out_n = 0;
	xp_hello(7001, buf);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_APPROVAL);
	run(30000);
	out_n = 0;
	// The key can't be read for a moment (found on the bench: "Approved, key refused" twice in four): still sending,
	// nothing sent, and the key goes once it can be read
	tek[77].used = false;
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK);
	run(5000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENDING && count_to(PEER_ID, OTAR_REKEY) == 0);
	tek[77].used = true;
	run(3000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENDING);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & OTAR_RK_NOW) && r.keyset == 4);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_HELD;
	m.keyset = 4;
	m.ckr = 1;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENT);
	// Held again, and the key can't be read at all: refused after XP_APV_FAILS tries, not at once
	run_long(4u * 3600000u);
	CHECK(ui_svc_net_held(PEER_ID));
	tek[77].used = false;
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK);
	run(10000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENDING);
	run(20000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_REFUSED);
	tek[77].used = true;
}

static void test_xp_approve(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r, m;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_set_expiry(v_now(), PEER_ID, 1) == UI_NET_OK);
	run(2000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(ACK_WAIT_TEST_MS);
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID) && ui_svc_net_approve_state(PEER_ID) == UI_APV_NONE);

	// Approved: the active key flagged now within seconds, "sending" until its ACK, then "sent"
	out_n = 0;
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK && !ui_svc_net_held(PEER_ID));
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENDING);
	run(3000);
	CHECK(last_out(&r) && r.type == OTAR_REKEY && (r.flags & OTAR_RK_NOW) && r.keyset == 4 && r.kid == 77);
	memset(&m, 0, sizeof m);
	m.result = OTAR_ACK_STORED;
	m.keyset = 4;
	m.ckr = 1;
	m.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &m, buf));
	run(2000);
	CHECK(ui_svc_net_approve_state(PEER_ID) == UI_APV_SENT);
	CHECK(xp_rekeys_over(5) == 0);	// nothing more

	// Held again 2 h on; approved, never answered: 5 tries in 16 minutes, then "no answer" and nothing more
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));
	out_n = 0;
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK);
	int tries = xp_rekeys_over(1);
	CHECK(tries == 1 && ui_svc_net_approve_state(PEER_ID) == UI_APV_SENDING);
	tries += xp_rekeys_over(16);
	CHECK(tries == 5 && ui_svc_net_approve_state(PEER_ID) == UI_APV_NO_ANSWER);
	CHECK(xp_rekeys_over(10) == 0);

	// ... and it was off: back 3 hours later, past its 2 h limit, not held again. Its HELLO is answered
	run_long(180u * 60000u);
	CHECK(!ui_svc_net_held(PEER_ID));
	out_n = 0;
	xp_hello(6000, buf);
	run(3000);
	CHECK(!ui_svc_net_held(PEER_ID) && sent_to(PEER_ID) > 0);
	// Heard: its limit counts again from then
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(PEER_ID));
}

// Key expiry set on a member once the roster run before it is over (members that don't answer keep it open)
static uint8_t xp_set_wait(uint32_t id, uint8_t code)
{
	uint8_t r = UI_NET_BUSY;
	for (int t = 0; t < 120 && (r = ui_svc_net_set_expiry(v_now(), id, code)) == UI_NET_BUSY; t++)
		run(10000);
	return r;
}

// The net control's slots across a restart with three members with a limit: each hold stays its member's, as the
// slots go in DMR ID order, and after one member's limit is removed and the others' slots move
static void test_xp_order(void)
{
	uint32_t b, c;
	uint8_t b_pub[32], b_km[32], c_pub[32], c_km[32];
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	other_member(1, &b, b_pub, b_km);
	roster_add(b, 0, b_pub);
	roster_add(PEER_ID, 0, peer_pub);
	other_member(2, &c, c_pub, c_km);
	roster_add(c, 0, c_pub);
	keys_on(77, 0x10, 4);
	radio_sim = false;
	no_clock = clock_rtc = false;
	clock_ahead_min = 0;
	run(3000);
	const uint32_t ids[3] = { c, PEER_ID, b };
	for (unsigned i = 0; i < 3; i++) {
		CHECK(xp_set_wait(ids[i], 1) == UI_NET_OK);
	}
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(b) && ui_svc_net_held(PEER_ID) && ui_svc_net_held(c) && ui_svc_net_held_count() == 3);
	CHECK(ui_svc_net_approve(v_now(), PEER_ID) == UI_NET_OK && ui_svc_net_approve(v_now(), c) == UI_NET_OK);
	run(3000);
	restart();
	run(3000);
	CHECK(ui_svc_net_held(b) && !ui_svc_net_held(PEER_ID) && !ui_svc_net_held(c) && ui_svc_net_held_count() == 1);
	// The lowest ID's limit removed: the slots after it move down. The other two held again, the higher approved: the
	// lower's hold is the one after a restart
	ui_svc_net_member_added(b);	// released, as heard: approved, it would not be held again until heard (46)
	uint32_t lo = ids[0], x = ids[1], y = ids[2];	// lo the lowest, x < y
	for (unsigned i = 0; i < 3; i++) {
		uint32_t t;
		for (unsigned k = 0; k + 1u < 3u; k++) {
			uint32_t *a = k == 0 ? &lo : &x, *z = k == 0 ? &x : &y;
			if (*a > *z) {
				t = *a;
				*a = *z;
				*z = t;
			}
		}
	}
	run(1000);
	CHECK(xp_set_wait(lo, 0) == UI_NET_OK);
	run(1000);
	CHECK(!ui_svc_net_held(x) && !ui_svc_net_held(y));
	run_long(121u * 60000u);
	CHECK(ui_svc_net_held(x) && ui_svc_net_held(y) && !ui_svc_net_held(lo));
	CHECK(ui_svc_net_approve(v_now(), y) == UI_NET_OK);
	run(3000);
	restart();
	run(3000);
	CHECK(ui_svc_net_held(x) && !ui_svc_net_held(y) && !ui_svc_net_held(lo) && ui_svc_net_held_count() == 1);
}
// ===================== members' names (otar.md 45)
// The engine's last ROSTER to the test's radio answered: stored, with the entry's fingerprint
static void ack_roster(const otar_msg_t *r)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_member_t e;
	otar_msg_t a;
	memset(&a, 0, sizeof a);
	CHECK(otar_member_unpack(r->rec, OTAR_ROSTER_REC, &e));
	otar_fingerprint(e.pub, a.kcv);
	a.result = OTAR_ACK_STORED;
	a.echo = r->msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &a, buf));
	run(500);
}

// A ROSTER to the engine carrying entry e, from the test's radio (sender's rank), with a name (NULL: the 55-octet form)
static int roster_named(uint8_t *buf, const otar_member_t *e, uint8_t rank, const char *name)
{
	otar_msg_t m;
	memset(&m, 0, sizeof m);
	m.rank = rank;
	otar_member_pack(e, m.rec);
	if (name != NULL) {
		m.has_name = true;
		snprintf(m.name, sizeof m.name, "%s", name);
	}
	return build(OTAR_ROSTER, &m, buf);
}

static void test_names(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	char nm[UI_NET_NAME_MAX];
	otar_msg_t r;
	otar_member_t e, me;

	// The names allowed: letters, digits and spaces, at most 10, no space first or last; "" (none)
	CHECK(otar_name_ok("") && otar_name_ok("Alpha 1") && otar_name_ok("SGT SMITH") && otar_name_ok("ABCDEFGHIJ") &&
	      otar_name_ok("truck 12"));
	CHECK(!otar_name_ok("ABCDEFGHIJK") && !otar_name_ok(" Alpha") && !otar_name_ok("Alpha ") &&
	      !otar_name_ok("Al\tpha") && !otar_name_ok("Caf\xe9") && !otar_name_ok("N0CALL/M") && !otar_name_ok("A-1"));

	// ---- the engine is net control 1, the test's radio a member
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	// By default a member is its DMR ID: no name record, the lists show the digits
	CHECK(otar_name_get(PEER_ID, nm) == -1);
	ui_svc_net_name(PEER_ID, nm);
	CHECK(strcmp(nm, "4678512") == 0);
	// ... and Send roster sends the 55-octet form, as builds before names did
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && outbox[0].len == (int)OTAR_ROSTER_LEN && last_out(&r) && !r.has_name);
	ack_roster(&r);
	run(3000);

	// Names that aren't one, a radio not on the roster
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, " Alpha") == UI_NET_BAD_NAME);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "ABCDEFGHIJK") == UI_NET_BAD_NAME);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "A.B") == UI_NET_BAD_NAME);
	CHECK(ui_svc_net_set_name(v_now(), 4600001u, "Alpha") == UI_NET_NO_MEMBER);
	// The net control names a member: stored here, then sent to it at once in the 67-octet form
	out_n = 0;
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Alpha") == UI_NET_OK);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Bravo") == UI_NET_BUSY);	// one change at a time
	run(1000);
	CHECK(otar_name_get(PEER_ID, nm) == 5 && strcmp(nm, "Alpha") == 0);
	ui_svc_net_name(PEER_ID, nm);
	CHECK(strcmp(nm, "Alpha") == 0);
	CHECK(otar_roster_find(PEER_ID, &e) && e.rank == 0 && memcmp(e.pub, peer_pub, 32) == 0);	// the entry as it was
	CHECK(out_n == 1 && outbox[0].len == (int)OTAR_ROSTER_N_LEN && last_out(&r) && r.type == OTAR_ROSTER &&
	      r.has_name && strcmp(r.name, "Alpha") == 0 && otar_member_unpack(r.rec, OTAR_ROSTER_REC, &e) &&
	      e.id == PEER_ID && e.rank == 0);
	ack_roster(&r);
	// ... and from then on Send roster carries it, to the member itself too (a rename it missed is put right)
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(1000);
	bool named = false, own_unnamed = false;
	while (last_out(&r) && r.type == OTAR_ROSTER && out_n < 8) {
		CHECK(otar_member_unpack(r.rec, OTAR_ROSTER_REC, &e));
		if (e.id == PEER_ID)
			named = r.has_name && strcmp(r.name, "Alpha") == 0;
		if (e.id == ENGINE_ID)
			own_unnamed = !r.has_name && outbox[out_n - 1].len == (int)OTAR_ROSTER_LEN;
		int before = out_n;
		ack_roster(&r);
		run(1000);
		if (out_n == before)
			break;
	}
	CHECK(named && own_unnamed);
	run(3000);
	// The net control names itself too; "" names a member back to its DMR ID, said to the net (the record kept, so
	// members holding a name drop it)
	CHECK(ui_svc_net_set_name(v_now(), ENGINE_ID, "Net Ctl") == UI_NET_OK);
	run(1000);
	ui_svc_net_name(ENGINE_ID, nm);
	CHECK(strcmp(nm, "Net Ctl") == 0);
	CHECK(last_out(&r) && r.has_name && strcmp(r.name, "Net Ctl") == 0);	// to the member
	ack_roster(&r);
	run(3000);
	out_n = 0;
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "") == UI_NET_OK);
	run(1000);
	CHECK(otar_name_get(PEER_ID, nm) == 0);
	ui_svc_net_name(PEER_ID, nm);
	CHECK(strcmp(nm, "4678512") == 0);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER && r.has_name && r.name[0] == 0 &&
	      outbox[out_n - 1].len == (int)OTAR_ROSTER_N_LEN);
	ack_roster(&r);
	// The roster's place of a member, for the lists that open its screen (Rekey status, Roll call)
	CHECK(ui_svc_net_member_index(ENGINE_ID) == 0 && ui_svc_net_member_index(PEER_ID) == 1 &&
	      ui_svc_net_member_index(4600001u) == -1);
	// Leaving the net clears the names with the roster
	CHECK(otar_name_put(PEER_ID, "Alpha") && otar_roster_clear());
	CHECK(otar_name_get(PEER_ID, nm) == -1 && otar_name_get(ENGINE_ID, nm) == -1);

	// A rename while a rekey run is open (an hourly net has one open most of the time): taken, the entry sent between
	// the run's REKEYs
	uint32_t b;
	uint8_t b_km[32], kcv[3];
	nc_two(&b, b_km);
	run_half_done(b, 60, &r, kcv, buf);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Echo") == UI_NET_OK);
	for (int i = 0; i < 4; i++)
		run(60000);
	CHECK(otar_name_get(PEER_ID, nm) == 4 && strcmp(nm, "Echo") == 0 && raw_to(PEER_ID, OTAR_ROSTER) >= 1);

	// ---- a net control below the authority, and a member, can't name
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(3000);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Alpha") == UI_NET_NOT_FIRST && otar_name_get(PEER_ID, nm) == -1);
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	CHECK(ui_svc_net_set_name(v_now(), ENGINE_ID, "Alpha") == UI_NET_NOT_NC && otar_name_get(ENGINE_ID, nm) == -1);

	// ---- the engine a member, the test's radio its net control 1 (the authority)
	CHECK(otar_roster_find(ENGINE_ID, &me) && otar_roster_find(PEER_ID, &e));
	// A name from the authority: stored, ACKed stored; the entry unchanged
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 1, "Bravo"));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED);
	CHECK(otar_name_get(ENGINE_ID, nm) == 5 && strcmp(nm, "Bravo") == 0);
	ui_svc_net_name(ENGINE_ID, nm);
	CHECK(strcmp(nm, "Bravo") == 0);
	// The same again: held, nothing written
	uint8_t ser = codeplug_kv_serial();
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 1, "Bravo"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && codeplug_kv_serial() == ser);
	// The old 55-octet form (a build from before names): taken as before, the name this radio holds kept
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 1, NULL));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && otar_name_get(ENGINE_ID, nm) == 5 && strcmp(nm, "Bravo") == 0);
	// ... and one that changes the entry (a new member) is stored without a name: the member is its DMR ID
	otar_member_t x;
	memset(&x, 0, sizeof x);
	x.id = 4677001u;
	memset(x.pub, 0x41, 32);
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &x, 1, NULL));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_roster_find(4677001u, &x) &&
	      otar_name_get(4677001u, nm) == -1);
	// A new member with its name; the net control's own entry with its name
	x.id = 4677002u;
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &x, 1, "Charlie"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_name_get(4677002u, nm) == 7 && strcmp(nm, "Charlie") == 0);
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &e, 1, "Net Ctl"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_name_get(PEER_ID, nm) == 7);
	// Named back to its DMR ID: the name dropped
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 1, ""));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_name_get(ENGINE_ID, nm) == 0);
	ui_svc_net_name(ENGINE_ID, nm);
	CHECK(strcmp(nm, "4675810") == 0);
	// A name that isn't one (punctuation): the message is malformed, not answered, nothing stored
	int before = out_n;
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 1, "Bad-1"));
	run(1000);
	CHECK(out_n == before && otar_name_get(ENGINE_ID, nm) == 0);

	// A radio revoked, then joined again (otar.md 43.8). The authority revokes 4677003
	x.id = 4677003u;
	memset(x.pub, 0x43, 32);
	x.flags = OTAR_M_REVOKED;
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &x, 1, NULL));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_roster_find(4677003u, &x) && (x.flags & OTAR_M_REVOKED));
	// ... back with its old key, even from the authority: refused (a lost radio is never let back over the air)
	x.flags = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &x, 1, "Base 5"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_REFUSED && otar_roster_find(4677003u, &x) &&
	      (x.flags & OTAR_M_REVOKED) && x.pub[0] == 0x43 && otar_name_get(4677003u, nm) == -1);
	// ... a new key from a net control below the authority: refused (only the authority adds or changes a key)
	x.flags = 0;
	memset(x.pub, 0x44, 32);
	deliver(OTHER_NC, ENGINE_ID, false, buf, roster_named(buf, &x, 2, "Base 5"));
	run(1000);
	CHECK(otar_roster_find(4677003u, &x) && (x.flags & OTAR_M_REVOKED) && x.pub[0] == 0x43);
	// ... joined again: a new key pair, from the authority. Taken: not revoked, the new key, its name
	x.flags = 0;
	memset(x.pub, 0x44, 32);
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &x, 1, "Base 5"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_roster_find(4677003u, &x) &&
	      !(x.flags & OTAR_M_REVOKED) && x.pub[0] == 0x44 && otar_name_get(4677003u, nm) == 6 && strcmp(nm, "Base 5") == 0);

	// ---- a net control below the authority sends a name: not taken (the entry itself as before: held)
	setup(0);
	x25519_ws_t ws;
	uint8_t nc1_pub[32], nc1_priv[32];
	memset(nc1_priv, 0x21, 32);
	x25519_public(nc1_pub, nc1_priv, &ws);
	roster_add(OTHER_NC, 1, nc1_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	CHECK(otar_roster_find(ENGINE_ID, &me));
	deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &me, 2, "Delta"));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_HELD && otar_name_get(ENGINE_ID, nm) == -1);
}

// ===================== missed names at the next HELLO (otar.md 45)
// The member's roster entry on the net control: OTAR_M_OWED set
static bool owed(uint32_t id)
{
	otar_member_t e;
	return otar_roster_find(id, &e) && (e.flags & OTAR_M_OWED);
}

// The net control: a rename the member didn't take is owed to it; its next HELLO brings every named entry, at once,
// during an open rekey run too; taken, nothing is owed and the next HELLO brings none
// The net's names in the contact list (otar.md 62)
static void test_names_contacts(void)
{
	otar_msg_t r;
	memset(ct, 0, sizeof ct);
	ct_put(1, "Local TG", 3100u, CONTACT_GROUP);	// a talkgroup of the same number space: never touched
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	run(20000);
	CHECK(ct_count() == 1);			// no names: nothing added
	// Named: not at once (the names of a run come 1.7 s apart), then added in the lowest free slot
	int w = ct_writes;
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Charlie 5") == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.has_name);
	ack_roster(&r);
	run(3000);
	CHECK(ct_writes == w && ct_name(PEER_ID) == NULL);
	run(15000);
	CHECK(ct_writes == w + 1 && ct[2].used && ct[2].c.id == PEER_ID && ct[2].c.type == CONTACT_PRIVATE &&
	      strcmp(ct[2].c.name, "Charlie 5") == 0 && ct[2].c.timeslot == 0);
	CHECK(ct[1].used && strcmp(ct[1].c.name, "Local TG") == 0 && ct[1].c.id == 3100u);
	// Already right: nothing written again
	CHECK(otar_names_contacts(ENGINE_ID) == 0 && ct_writes == w + 1);
	// This radio's own name makes no contact
	CHECK(ui_svc_net_set_name(v_now(), ENGINE_ID, "Net Ctl") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	run(20000);
	CHECK(codeplug_contact_find_index(ENGINE_ID, false, NULL) == 0 && ct_count() == 2);
	// A rename (the net control renames every location): the contact takes it, in its slot. Not while the radio
	// receives, nor on a check-in: when it is quiet again
	w = ct_writes;
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Echo 2") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	view.state = RS_RX;
	run(30000);
	CHECK(ct_writes == w && strcmp(ct_name(PEER_ID), "Charlie 5") == 0);
	view.state = RS_IDLE;
	run(1000);
	CHECK(ct_writes == w + 1 && strcmp(ct[2].c.name, "Echo 2") == 0 && ct_count() == 2);
	// A contact the user had for that radio takes the net's name too (a global address list's), and is not doubled
	ct[2].used = false;
	ct_put(4, "Joe", PEER_ID, CONTACT_PRIVATE);
	ct[4].c.timeslot = 2;
	CHECK(otar_names_contacts(ENGINE_ID) == 1 && strcmp(ct[4].c.name, "Echo 2") == 0 && ct[4].c.timeslot == 2 &&
	      ct_count() == 2);
	// Named back to its DMR ID: the net's contact goes
	w = ct_writes;
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	run(20000);
	CHECK(ct_name(PEER_ID) == NULL && ct_count() == 1 && ct_writes == w + 1);
	// ... but one the user renamed since is theirs, and kept
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Delta") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	run(20000);
	CHECK(strcmp(ct_name(PEER_ID), "Delta") == 0);
	strcpy(ct[codeplug_contact_find_index(PEER_ID, false, NULL)].c.name, "My buddy");
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	run(20000);
	CHECK(ct_name(PEER_ID) != NULL && strcmp(ct_name(PEER_ID), "My buddy") == 0);
	// A full contact list: nothing written, nothing lost
	for (int i = 1; i <= CT_MAX; i++)
		if (!ct[i].used)
			ct_put((uint16_t)i, "Filler", 4000000u + (uint32_t)i, CONTACT_PRIVATE);
	codeplug_delete_contact(codeplug_contact_find_index(PEER_ID, false, NULL));
	ct_put(2, "Filler", 4000002u, CONTACT_PRIVATE);
	CHECK(ui_svc_net_set_name(v_now(), PEER_ID, "Foxtrot") == UI_NET_OK);
	run(1000);
	if (last_out(&r))
		ack_roster(&r);
	run(20000);
	CHECK(ct_name(PEER_ID) == NULL && ct_count() == CT_MAX);
	ct_unread = true;
	CHECK(otar_names_contacts(ENGINE_ID) == 0);
	ct_unread = false;
	// Leaving the net: the contacts the net's names made go with them, the user's stay
	ct[3].used = false;
	CHECK(otar_names_contacts(ENGINE_ID) == 1 && strcmp(ct[3].c.name, "Foxtrot") == 0);
	ui_svc_net_leave(v_now());
	run(3000);
	CHECK(ct_name(PEER_ID) == NULL && ct_count() == CT_MAX - 1 && strcmp(ct[1].c.name, "Local TG") == 0);
	view.state = RS_IDLE;
}

static void test_names_owed_nc(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r, m;

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	keys_on(77, 0x10, 4);
	run(3000);
	// The net control names itself; the member is off the net's channel and never answers
	out_n = 0;
	CHECK(ui_svc_net_set_name(v_now(), ENGINE_ID, "Net Ctl") == UI_NET_OK);
	run(4u * 60000u);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) >= 3);
	run(3000);
	CHECK(owed(PEER_ID) && !owed(ENGINE_ID));
	// A name not missed: a run whose entry has no name owes nothing (the 55-octet form, ros_fail)
	CHECK(otar_name_put(ENGINE_ID, "Net Ctl"));
	// Back on the channel, its HELLO: answered, then the named entry to it alone
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(last_of(OTAR_ROSTER, &r) && r.has_name && strcmp(r.name, "Net Ctl") == 0);
	otar_member_t e;
	CHECK(otar_member_unpack(r.rec, OTAR_ROSTER_REC, &e) && e.id == ENGINE_ID);
	ack_roster(&r);
	run(3000);
	CHECK(!owed(PEER_ID));
	// The next HELLO: nothing more
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) == 0);
	// A run whose entries have no name, missed: nothing owed
	CHECK(otar_roster_clear());
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(4u * 60000u);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) >= 1);
	run(3000);
	CHECK(!owed(PEER_ID));

	// During an open rekey run (an hourly net's check-in comes while it is open): the names go between its REKEYs
	uint32_t b;
	uint8_t b_km[32], kcv[3];
	nc_two(&b, b_km);
	CHECK(otar_name_put(ENGINE_ID, "Net Ctl"));
	otar_member_t pm;
	CHECK(otar_roster_find(PEER_ID, &pm));
	pm.flags |= OTAR_M_OWED;
	CHECK(otar_roster_put(&pm));
	run_half_done(b, 60, &r, kcv, buf);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 5;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	for (int i = 0; i < 4; i++)
		run(30000);
	CHECK(raw_to(PEER_ID, OTAR_ROSTER) >= 1);
}

// A member on a check-in stays on the net's channel while missed names come in after the answer, then goes back; never
// past HOP_NAMES_MS (60 s) there
static void test_names_checkin(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;

	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	keys_on(77, 0x10, 4);
	radio_sim = true;
	chans_n = 0;
	ci_net = chan_add("AES TEST", 464500000u, 464500000u, 1, 1, true, 0);
	ci_work = chan_add("FM CALL", 446000000u, 446000000u, 1, 1, false, 0);
	ci_net_chan();
	view.state = RS_IDLE;
	view.scan = SCAN_OFF;
	radio_silence_flag = false;
	live.otar_chan.rx_hz = live.otar_chan.tx_hz = 464500000u;
	live.otar_chan.cc_ts = 1u;
	memcpy(live.otar_chan.name, "AES TEST", 8);
	out_n = 0;
	run(25000 + jit(2));
	hello_up_to_date();
	uint32_t at = v_now()->otar.now_min + 3u;
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	m.sched = OTAR_SCHED_HOURS | 1u;
	m.sched_at = at;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	run(1000);
	run_c((uint32_t)(at + 16u - v_now()->otar.now_min) * 60000u);
	ci_work_chan();
	hop_n = back_n = fail_n = 0;
	uint32_t c2 = at + 60u;
	uint32_t to_go = (c2 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) +
			 hop_spread_of(ENGINE_ID) + 1000u;
	run_c(to_go);
	CHECK(hop_n == 1);
	ci_went();
	run_c(300);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	// Answered with the run's key, then the net's channel 3 s later, then three named entries 3 s apart: it stays for
	// each. As on air (found 2026-12-03): the first name comes more than the 4 s settle after the answer, behind the
	// net's channel and its ACK, 1.7 s on air each
	rekey_msg(&m, 5, 78, 0x20, OTAR_RK_CLOCK);
	m.changeover = c2 + 15u;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_REKEY, &m, buf));
	run_c(3000);
	CHECK(back_n == 0);
	chan_msg(&m, 464500000u, 1u, "AES TEST");
	m.sched = OTAR_SCHED_HOURS | 1u;
	m.sched_at = c2;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_NETCHAN, &m, buf));
	send_state = OTAR_SEND_SENDING;	// its ACK on air for 3.5 s: the settle counts from its end
	run_c(3500);
	send_state = OTAR_SEND_SENT;
	CHECK(back_n == 0);
	otar_member_t e;
	CHECK(otar_roster_find(ENGINE_ID, &e));
	static const char *const nm[] = { "Alpha", "Bravo", "Charlie" };
	for (int i = 0; i < 3; i++) {
		run_c(3000);
		CHECK(back_n == 0);
		deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &e, 1, nm[i]));
	}
	run_c(1000);
	char got[UI_NET_NAME_MAX];
	CHECK(otar_name_get(ENGINE_ID, got) == 7 && strcmp(got, "Charlie") == 0 && back_n == 0);
	run_c(5000);
	CHECK(back_n == 1 && ev_last.ok);	// back once they stopped
	ci_work_chan();

	// The next hour: names keep coming every 3 s; back 60 s after arriving all the same
	uint32_t c3 = c2 + 60u;
	run_c((c3 + 2u - v_now()->otar.now_min) * 60000u - (uint32_t)(now_ms % 60000u) + hop_spread_of(ENGINE_ID) + 1000u);
	CHECK(hop_n == 2);
	ci_went();
	run_c(300);
	CHECK(last_out(&r) && r.type == OTAR_HELLO);
	hello_up_to_date();
	char n2[8];
	for (int i = 0; i < 25 && back_n == 1; i++) {
		snprintf(n2, sizeof n2, "N%d", i);
		deliver(PEER_ID, ENGINE_ID, false, buf, roster_named(buf, &e, 1, n2));
		run_c(3000);
	}
	CHECK(back_n == 2);
	CHECK(otar_name_get(ENGINE_ID, got) > 0 && got[0] == 'N' && atoi(&got[1]) >= 17 && atoi(&got[1]) <= 21);
}
#if CONFIG_ZONE_SHARE
#include "otarEngineTest_zone.h"	// zones over the air (otar.md 47)
#include "otarEngineTest_status.h"	// Get status (otar.md 57)
#endif
#include "otarEngineTest_watch.h"	// intruder alert (otar.md 49)


// ===================== The net PIN (otar.md 58.3): the engine the senior net control
static bool kv_has(const uint8_t *b, int n)
{
	for (int i = 0; i < kv_n; i++)
		for (int j = 0; j + n <= kv[i].len; j++)
			if (memcmp(&kv[i].v[j], b, (size_t)n) == 0)
				return true;
	return false;
}

static void test_net_pin(void)
{
	// 8 digits, nothing else; the hash by the salt
	CHECK(otar_pin_valid("12345678", 8) && !otar_pin_valid("1234567", 7) && !otar_pin_valid("1234567a", 8) &&
	      !otar_pin_valid("123456789", 9));
	uint8_t s1[4] = { 1, 2, 3, 4 }, s2[4] = { 1, 2, 3, 5 }, h1[16], h2[16], h3[16];
	otar_pin_hash(s1, "12345678", h1);
	otar_pin_hash(s1, "12345678", h2);
	otar_pin_hash(s2, "12345678", h3);
	CHECK(memcmp(h1, h2, 16) == 0 && memcmp(h1, h3, 16) != 0);
	otar_pin_hash(s1, "12345679", h3);
	CHECK(memcmp(h1, h3, 16) != 0);
	// The wait: none for 5, then 30 s doubled, at most 15 minutes
	CHECK(otar_pin_delay_ms(4) == 0 && otar_pin_delay_ms(5) == 30000u && otar_pin_delay_ms(6) == 60000u &&
	      otar_pin_delay_ms(9) == 480000u && otar_pin_delay_ms(10) == 900000u && otar_pin_delay_ms(15) == 900000u);

	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	run(1000);
	// A net from an older build: no record, no PIN (its senior net control is asked to set one, the UI's part)
	ui_pol_view_t pv;
	ui_svc_net_policy_view(&pv);
	CHECK(!pv.pin_set && pv.flags == 0 && pv.co == OTAR_POL_CO_5MIN && pv.co_min == 5u);
	uint32_t w = 1;
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_NONE && w == 0);
	CHECK(ui_svc_net_pin_set(v_now(), "1234", 4) == UI_NET_BAD_PIN);
	CHECK(ui_svc_net_pin_set(v_now(), "12345678", 8) == UI_NET_OK);
	run(1000);
	ui_svc_net_policy_view(&pv);
	CHECK(pv.pin_set);
	// Stored as the hash: the digits are nowhere in the codeplug
	otar_policy_t p;
	CHECK(otar_policy_get(&p) && p.pin_set && p.wrong == 0);
	CHECK(!kv_has((const uint8_t *)"12345678", 8));
	otar_pin_hash(p.salt, "12345678", h1);
	CHECK(memcmp(h1, p.hash, 16) == 0);
	// Right, and wrong: 5 free, then the wait
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_RIGHT && w == 0);
	for (int i = 0; i < 4; i++)
		CHECK(ui_svc_net_pin_try("87654321", 8, &w) == UI_NP_WRONG && w == 0);
	CHECK(ui_svc_net_pin_try("87654321", 8, &w) == UI_NP_WRONG && w == 30000u);
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_WAIT && w == 30000u);	// not tried: the right one too
	run(20000);
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_WAIT && w <= 10000u && w > 0);
	run(10000);
	CHECK(ui_svc_net_pin_try("87654321", 8, &w) == UI_NP_WRONG && w == 60000u);	// doubled
	run(1000);
	CHECK(otar_policy_get(&p) && p.wrong == 6);	// saved: kept over a restart
	// A restart: the count kept, the wait counted from the start (the test's clock is far past it)
	ui_svc_net_test_reset();
	run(1000);
	CHECK(ui_svc_net_pin_try("87654321", 8, &w) == UI_NP_WRONG && w == 120000u);
	run(120000);
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_RIGHT && w == 0);
	run(1000);
	CHECK(otar_policy_get(&p) && p.wrong == 0);
	CHECK(ui_svc_net_pin_try("87654321", 8, &w) == UI_NP_WRONG && w == 0);	// free tries again
	// A new PIN: the old one no longer opens it
	CHECK(ui_svc_net_pin_set(v_now(), "11112222", 8) == UI_NET_OK);
	run(1000);
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_WRONG);
	CHECK(ui_svc_net_pin_try("11112222", 8, &w) == UI_NP_RIGHT);
	// Leave the net: the policy and its PIN go with the roster
	ui_svc_net_leave(v_now());
	run(2000);
	ui_svc_net_policy_view(&pv);
	CHECK(!pv.pin_set && !otar_policy_get(&p));

	// A backup net control sets no PIN and no rule: members take them from the senior one alone
	setup(2);
	roster_add(OTHER_NC, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	run(1000);
	CHECK(ui_svc_net_pin_set(v_now(), "12345678", 8) == UI_NET_NOT_FIRST);
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_LOCATE, 0) == UI_NET_NOT_FIRST);
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(1000);
	CHECK(ui_svc_net_pin_set(v_now(), "12345678", 8) == UI_NET_NOT_NC);
}

// ===================== Net policy sent (otar.md 58.4): the engine the senior net control, the test a member, then a
// backup
static void ack_last(uint8_t result)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t r, a;
	CHECK(last_out(&r));
	memset(&a, 0, sizeof a);
	a.result = result;
	a.echo = r.msgnum;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ACK, &a, buf));
	run(500);
}

static void test_policy_nc(void)
{
	uint8_t buf[OTAR_MSG_MAX];
	otar_msg_t m, r;
	setup(1);
	roster_add(ENGINE_ID, 1, eng_pub);
	roster_add(PEER_ID, 0, peer_pub);
	otar_start(&keys, 0, 77);
	tek[77].used = true;
	keys.ks_active = 4;
	run(3000);
	// A net with no policy (an older one): no POLICY after a HELLO's answer, none in Send roster
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	CHECK(raw_to(PEER_ID, OTAR_POLICY) == 0);

	// A rule changed: stored, then to every radio at once, one at a time, ACKed
	out_n = 0;
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_LOCATE | 0x40u, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && outbox[0].len == (int)OTAR_POLICY_LEN && last_out(&r) && r.type == OTAR_POLICY &&
	      r.flags == OTAR_POL_NO_LOCATE && r.pol.co_min == 60u && r.pol.xp == 0 && !r.has_pin);
	ui_roster_view_t rv;
	ui_svc_net_roster_view(&rv);
	CHECK(rv.on && rv.pol_only && rv.sent == 0);
	ack_last(OTAR_ACK_STORED);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.done && rv.sent == 1 && rv.failed == 0);
	otar_policy_t p;
	CHECK(otar_policy_get(&p) && p.flags == OTAR_POL_NO_LOCATE && p.co == OTAR_POL_CO_1H);
	// This radio's own permission follows it too
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(!nv.share_location && nv.remote_wipe && nv.remote_silence);
	// Lone worker and survival mode (58.6): in octet 3 beside key expiry's default, the rules kept, to every radio;
	// this radio follows them too
	CHECK(ui_svc_net_lone() == -1 && ui_svc_net_surv() == -1);
	out_n = 0;
	CHECK(ui_svc_net_set_opts(v_now(), 3, 2) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_POLICY && r.flags == OTAR_POL_NO_LOCATE &&
	      r.pol.co_min == 60u && r.pol.xp == (uint8_t)((3u << OTAR_POL_LW_SHIFT) | (2u << OTAR_POL_SV_SHIFT)));
	ack_last(OTAR_ACK_STORED);
	CHECK(otar_policy_get(&p) && otar_policy_lw(p.xp) == 3 && otar_policy_sv(p.xp) == 2 && p.flags == OTAR_POL_NO_LOCATE);
	CHECK(ui_svc_net_lone() == 15 && ui_svc_net_surv() == 2);
	ui_pol_view_t pv2;
	ui_svc_net_policy_view(&pv2);
	CHECK(pv2.lw == 3 && pv2.sv == 2);
	// ... a rule changed after keeps them; out of range, the radio's own
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_LOCATE, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	CHECK(ui_svc_net_lone() == 15 && ui_svc_net_surv() == 2);
	CHECK(ui_svc_net_set_opts(v_now(), 9, 7) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	CHECK(ui_svc_net_lone() == -1 && ui_svc_net_surv() == -1);
	// Net data on a repeater's other slot (60): a member counts as missing until its HELLO says its build can; the
	// note is stored in its roster entry (this radio's own, never sent), and cleared by a HELLO without it
	otar_member_t dm;
	CHECK(ui_svc_net_dslot_missing(ENGINE_ID) == 1 && !ui_svc_net_dslot());
	CHECK(otar_roster_find(PEER_ID, &dm) && !(dm.flags & OTAR_M_DSLOT));
	run(200000);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	m.flags = OTAR_HELLO_DSLOT;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(otar_roster_find(PEER_ID, &dm) && (dm.flags & OTAR_M_DSLOT) && ui_svc_net_dslot_missing(ENGINE_ID) == 0);
	{	// ... and it isn't shown held: OTAR_M_DSLOT is bit 7, as UI_NET_M_HELD is (the whole roster "held", 2026-12-11)
		uint32_t did;
		uint8_t drank, dfp[3];
		bool seen = false;
		for (uint16_t k = 0; ui_svc_net_member(k, &did, &drank, dfp); k++)
			if (did == PEER_ID) {
				seen = true;
				CHECK(!ui_svc_net_held(PEER_ID) && !(ui_svc_net_member_flags(k) & UI_NET_M_HELD));
			}
		CHECK(seen);
	}
	ack_last(OTAR_ACK_STORED);	// the policy after the HELLO's answer
	out_n = 0;
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_LOCATE | OTAR_POL_DSLOT, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_POLICY && r.flags == (OTAR_POL_NO_LOCATE | OTAR_POL_DSLOT));
	ack_last(OTAR_ACK_STORED);
	CHECK(otar_policy_get(&p) && (p.flags & OTAR_POL_DSLOT) && ui_svc_net_dslot());
	ui_svc_net_policy_view(&pv2);
	CHECK(pv2.dslot);
	run(11000);	// the radio told: listen there, and send the net's data there
	CHECK(net_slot_req == (RADIO_NET_SLOT_LISTEN | RADIO_NET_SLOT_SEND));
	run(200000);
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(3000);
	CHECK(otar_roster_find(PEER_ID, &dm) && !(dm.flags & OTAR_M_DSLOT) && ui_svc_net_dslot_missing(ENGINE_ID) == 1);
	ack_last(OTAR_ACK_STORED);
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_LOCATE, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	CHECK(!ui_svc_net_dslot());
	run(11000);	// still listening there while in the net: a member that missed the change hears the next one
	CHECK(net_slot_req == RADIO_NET_SLOT_LISTEN);
	// No answer: 3 tries, then counted
	out_n = 0;
	CHECK(ui_svc_net_set_policy(v_now(), 0, OTAR_POL_CO_1H) == UI_NET_OK);
	run(70000);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.failed == 1 && out_n == 3 && raw_to(PEER_ID, OTAR_POLICY) == 3);
	// The PIN never goes to a member
	out_n = 0;
	CHECK(ui_svc_net_pin_set(v_now(), "12345678", 8) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POLICY && !r.has_pin && outbox[out_n - 1].len == (int)OTAR_POLICY_LEN);
	ack_last(OTAR_ACK_STORED);
	// After a HELLO's answer, once (its ACK not waited for): a member back from away learns a change it missed
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(2000);
	CHECK(out_n == 2 && out_open(0, &r) && r.type == OTAR_ACK && r.result == OTAR_ACK_CURRENT);
	CHECK(out_open(1, &r) && r.type == OTAR_POLICY && !r.has_pin);
	run(30000);
	CHECK(out_n == 2);
	// Send roster: the policy after the member's entries
	out_n = 0;
	CHECK(ui_svc_net_roster_send(0) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	ack_roster(&r);
	CHECK(last_out(&r) && r.type == OTAR_POLICY);
	ack_last(OTAR_ACK_STORED);
	ui_svc_net_roster_view(&rv);
	CHECK(!rv.on && rv.failed == 0);

	// Send GPS time off: no TIME after a HELLO from a radio whose clock is set by hand; on, it is sent
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_GPS_TIME, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	peer_hand_clock = true;
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(45000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 0 && raw_to(PEER_ID, OTAR_POLICY) == 1);
	CHECK(ui_svc_net_set_policy(v_now(), 0, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	run(200000);
	out_n = 0;
	memset(&m, 0, sizeof m);
	m.keyset = 4;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_HELLO, &m, buf));
	run(45000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 2);
	peer_hand_clock = false;
	// ... and Send the time sends it whatever the policy says
	CHECK(ui_svc_net_set_policy(v_now(), OTAR_POL_NO_GPS_TIME, OTAR_POL_CO_1H) == UI_NET_OK);
	run(1000);
	ack_last(OTAR_ACK_STORED);
	out_n = 0;
	CHECK(ui_svc_net_send_time(v_now()) == UI_NET_OK);
	run(5000);
	CHECK(raw_to(PEER_ID, OTAR_TIME) == 1);

	// The member made a backup net control: its entry, then the policy with the PIN; made a member again: none
	run(30000);
	out_n = 0;
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 2) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	ack_roster(&r);
	CHECK(last_out(&r) && r.type == OTAR_POLICY && r.has_pin && outbox[out_n - 1].len == (int)OTAR_POLICY_PIN_LEN);
	CHECK(otar_policy_get(&p) && memcmp(r.pol.salt, p.salt, 4) == 0 && memcmp(r.pol.hash, p.hash, 16) == 0);
	ack_last(OTAR_ACK_STORED);
	// A rule changed: the backup gets the PIN with it
	out_n = 0;
	CHECK(ui_svc_net_set_policy(v_now(), 0, OTAR_POL_CO_24H) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_POLICY && r.has_pin && r.pol.co_min == 1440u);
	ack_last(OTAR_ACK_STORED);
	run(30000);
	out_n = 0;
	CHECK(ui_svc_net_set_rank(v_now(), PEER_ID, 0) == UI_NET_OK);
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ROSTER);
	ack_roster(&r);
	CHECK(last_out(&r) && r.type == OTAR_POLICY && !r.has_pin);
	ack_last(OTAR_ACK_STORED);
}

// The engine a member (then a backup), the test its senior net control
static int policy_msg(uint8_t *buf, otar_msg_t *m, uint8_t flags, uint16_t co_min, const uint8_t *salt,
		      const char *pin)
{
	memset(m, 0, sizeof *m);
	m->rank = 1;
	m->flags = flags;
	m->pol.co_min = co_min;
	if (pin != NULL) {
		m->has_pin = true;
		memcpy(m->pol.salt, salt, 4);
		otar_pin_hash(salt, pin, m->pol.hash);
	}
	return build(OTAR_POLICY, m, buf);
}

static void test_policy_member(void)
{
	uint8_t buf[OTAR_MSG_MAX], salt[4] = { 9, 8, 7, 6 };
	otar_msg_t m, r;
	otar_policy_t p;
	setup(0);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	ui_net_view_t nv;
	ui_svc_net_view(&nv);
	CHECK(nv.remote_wipe && nv.remote_silence && nv.share_location);	// no policy: all allowed (as 40.1)
	// From the authority: stored, ACKed. A member drops the PIN sent to it
	out_n = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_ZEROIZE | OTAR_POL_NO_SILENCE, 360, salt,
							   "12345678"));
	run(1000);
	CHECK(out_n == 1 && last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_STORED && r.echo == m.msgnum &&
	      r.ckr == 0);
	CHECK(otar_policy_get(&p) && p.flags == (OTAR_POL_NO_ZEROIZE | OTAR_POL_NO_SILENCE) && p.co == OTAR_POL_CO_6H &&
	      !p.pin_set);
	ui_svc_net_view(&nv);
	CHECK(!nv.remote_wipe && !nv.remote_silence && nv.share_location);
	// ... and it decides: a ZEROIZE refused, the user's own switch counts for nothing
	live.otar_wipe = 1;
	wipes = 0;
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.target = ENGINE_ID;
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_ZEROIZE, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && wipes == 0);
	// The same again: held, nothing written
	uint8_t ser = kv_ser;
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_ZEROIZE | OTAR_POL_NO_SILENCE, 360, salt,
							   NULL));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && kv_ser == ser);
	// A delay this build doesn't know keeps the one it has; flags it doesn't know aren't read
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_ZEROIZE, 7, salt, NULL));
	run(1000);
	CHECK(otar_policy_get(&p) && p.flags == OTAR_POL_NO_ZEROIZE && p.co == OTAR_POL_CO_6H);
	// A silence the net control holds becomes the user's once remote silence is off
	live.otar_sil |= SETTINGS_OSIL_BY_NC;
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_SILENCE, 5, salt, NULL));
	run(1000);
	CHECK(!(live.otar_sil & SETTINGS_OSIL_BY_NC));
	// A replay: not taken
	int n = policy_msg(buf, &m, 0, 5, salt, NULL);
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(1000);
	ser = kv_ser;
	deliver(PEER_ID, ENGINE_ID, false, buf, n);
	run(1000);
	CHECK(kv_ser == ser && otar_policy_get(&p) && p.flags == 0);
	// Lone worker and survival mode (58.6) from the authority: the net's over the radio's own, the octet kept whole
	// (key expiry's bits too)
	CHECK(ui_svc_net_lone() == -1 && ui_svc_net_surv() == -1);
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.pol.co_min = 5;
	m.pol.xp = (uint8_t)(5u | (1u << OTAR_POL_LW_SHIFT) | (1u << OTAR_POL_SV_SHIFT));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POLICY, &m, buf));
	run(1000);
	CHECK(last_out(&r) && r.result == OTAR_ACK_STORED && otar_policy_get(&p) && p.xp == m.pol.xp);
	CHECK(ui_svc_net_lone() == 5 && ui_svc_net_surv() == 1);
	// Codes this build doesn't know (lone worker 6 and 7, survival 3): the radio's own
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.pol.co_min = 5;
	m.pol.xp = (uint8_t)((6u << OTAR_POL_LW_SHIFT) | (3u << OTAR_POL_SV_SHIFT));
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POLICY, &m, buf));
	run(1000);
	CHECK(ui_svc_net_lone() == -1 && ui_svc_net_surv() == -1);
	// Net data on the other slot (60), from the authority; a flag past it not taken
	CHECK(!ui_svc_net_dslot());
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.pol.co_min = 5;
	m.flags = OTAR_POL_DSLOT | 0x40u;	// 0x20 is Remote stun's (65.5)
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POLICY, &m, buf));
	run(1000);
	CHECK(otar_policy_get(&p) && p.flags == OTAR_POL_DSLOT && ui_svc_net_dslot());
	// Removed from the net: its own again
	memset(&m, 0, sizeof m);
	m.rank = 1;
	m.pol.co_min = 5;
	m.pol.xp = (uint8_t)(2u << OTAR_POL_LW_SHIFT);
	deliver(PEER_ID, ENGINE_ID, false, buf, build(OTAR_POLICY, &m, buf));
	run(1000);
	CHECK(ui_svc_net_lone() == 10);
	live.otar_net.flags |= OTAR_NET_REMOVED;
	CHECK(ui_svc_net_lone() == -1);
	live.otar_net.flags &= (uint8_t)~OTAR_NET_REMOVED;

	// From a backup net control: refused, nothing stored
	setup(0);
	roster_add(OTHER_NC, 1, eng_pub);
	roster_add(PEER_ID, 2, peer_pub);
	roster_add(ENGINE_ID, 0, eng_pub);
	run(3000);
	out_n = 0;
	m.msgnum = 0;
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_LOCATE, 5, salt, NULL));
	run(1000);
	CHECK(last_out(&r) && r.type == OTAR_ACK && r.result == OTAR_ACK_REFUSED && !otar_policy_get(&p));

	// A backup net control keeps the PIN, and opens Policy with it once it takes over; the short form drops it
	setup(2);
	roster_add(PEER_ID, 1, peer_pub);
	roster_add(ENGINE_ID, 2, eng_pub);
	run(3000);
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_LOCATE, 60, salt, "24681357"));
	run(1000);
	CHECK(otar_policy_get(&p) && p.pin_set && memcmp(p.salt, salt, 4) == 0);
	uint32_t w;
	CHECK(ui_svc_net_pin_try("24681357", 8, &w) == UI_NP_RIGHT);
	CHECK(ui_svc_net_pin_try("12345678", 8, &w) == UI_NP_WRONG);
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_LOCATE, 60, salt, NULL));
	run(1000);
	CHECK(otar_policy_get(&p) && !p.pin_set);
	// Joining a net starts from the default
	deliver(PEER_ID, ENGINE_ID, false, buf, policy_msg(buf, &m, OTAR_POL_NO_LOCATE, 60, salt, "24681357"));
	run(1000);
	ui_svc_net_joined();
	ui_pol_view_t pv;
	ui_svc_net_policy_view(&pv);
	CHECK(!pv.pin_set && pv.flags == 0);
}

int main(void)
{
	test_msgnum();
	test_member();
	test_gps_time_member();
	test_ranks();
	test_nc();
	test_join_without_key();
	test_join_plain_makes_net_channel();
	test_revoke_queued();
	test_revoke_untold_restart();
	test_takeover_roster();
	test_join_run_skips_revoked();
	test_view_walks();
	test_roster_walks();
	test_pass_walks();
	test_new_net_keys();
	test_zeroize_member();
	test_zeroize_nc();
	test_wipe_radio();
	test_kill();
	test_silence_remote_member();
	test_silence_left_pending();
	test_silence_remote_nc();
	test_silent_revoke_member();
	test_silent_revoke_nc();
	test_rejoin_reset_member();
	test_rejoin_reset_nc();
	test_hello_nc();
	test_hello_member();
	test_key_lost();
	test_leave_forgets();
	test_sanitize_net();
	test_net_decides();
	test_oos_member();
	test_oos_nc();
	test_locate_member();
	test_locate_nc();
	test_move_member();
	test_move_nc();
	test_netchan_member();
	test_netchan_nc();
	test_planned_member();
	test_planned_nc();
#if CONFIG_RADIO_SILENCE
	test_silence_member();
	test_silence_nc();
	test_silence_sched();
	test_sched_hourly();
#endif
	test_review2_nc();
	test_review2_member();
#if CONFIG_RADIO_SILENCE
	test_review2_silence();
#endif
	test_auto_request();
	test_rollcall();
	test_rekey_backoff();
	test_revoke_in_run();
	test_join_roster();
	test_restart_nc();
	test_sends_in_run();
	test_take_over_who();
	test_leave_scrub();
	test_wipe_kept();
	test_clock_back();
	test_arm_in_over();
	test_missed_changeover();
	test_kid_wrap();
	test_two_runs();
	test_behind_with_next();
	test_now_rank();
	test_ram_wiped();
	test_wipe_removed_and_ranks();
	test_hello_slot_and_windows();
	test_away();
	test_backup_runs();
	test_hello_keys_kept();
	test_hello_forger();
	test_resume_kept();
	test_nc_asks();
	test_time_after_ack();
	test_time_results();
	test_long_uptime();
	test_one_at_a_time();
	test_forged_header();
	test_away_bounds();
	test_keyset_top();
	test_far_behind();
	test_sayhello_member();
	test_left();
	test_missed_takeover_roster();
	test_rejoin_pair_keys();
	test_checkin();
	test_checkin_nc();
	test_xp_member();
	test_xp_held_member();
	test_xp_approve_held_key();
	test_xp_nc();
	test_rekey_time_gps();
	test_msgnum_idle();
	test_xp_approve();
	test_xp_order();
	test_scrub_owed();
	test_rekey_soak();
#if CONFIG_ZONE_SHARE
	test_net_zone_msg();
	test_net_zone_member();
	test_net_zone_nc();
	test_net_zone_member_send();
	test_net_zone_fuzz();
	test_net_zone_review();
	test_nz_migrate();
#endif
	test_intruder();
	test_net_log();
	test_two_person();
	test_stun();
	test_track();
	test_fence();
	test_emergency();
	test_listen();
	test_keypair();
	test_names_clean();
	test_roster_migrate();
	test_names();
	test_names_owed_nc();
	test_names_contacts();
	test_names_checkin();
	test_status_msg();
	test_status_member();
	test_status_trend();
	test_status_nc();
	test_fleet();
	test_net_pin();
	test_policy_nc();
	test_policy_member();
	test_roster_no_answer();
	printf("otarEngineTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
