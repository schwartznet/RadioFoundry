// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The ui_svc.h calls for group key fill (docs/spec/group-key-fill.md): one session while the Group key screen is open,
// on the RTOS heap, wiped before it is freed on every way out. The sender builds the message once and hands the
// transport (keyfill/groupkey_api.h) its copies; a receiver checks each message under its own channel key and, on the
// user's OK, stores the key by a storage job on the housekeeping task. The emergency wipe clears a running session
// (ui_svc_gk_zeroize, called by zeroize_ram_hook in ui_svc_keyfill.c). Generate a key (group-key-fill.md 8) is the
// receiver's save with the key taken from the randomness pool instead of the air; from Settings > Privacy (8.2) the
// same, of a type picked and into a system picked instead of the channel's.
#include "config.h"

#if CONFIG_GROUP_KEY_FILL
#include <string.h>
#include "ui_svc.h"
#include "keyfill/groupkey.h"
#include "keyfill/groupkey_api.h"
#include "support/entropy.h"
#include "support/hkdf.h"
#include "support/kcv.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/key_store.h"
#include "radio/radio.h"
#include "storage/storage.h"
#include "hal_time.h"
#include "FreeRTOS.h"

enum { JOB_NONE, JOB_RUNNING, JOB_DONE };

typedef struct {
	uint8_t state;			// UI_GK_*
	uint8_t why;			// UI_GK_WHY_*
	bool send;			// the sender's session
	bool gen;			// Generate a key: the pool's key, saved like a received one
	uint16_t new_chan;		// Generate on a plain DMR channel: the channel the save makes an AES one (8.1), 0 none
	bool replaces;			// save_id holds a key in chan_system already
	bool ending;
	// Sender: the stored key as picked (class, record and check value must still match when it is read)
	uint16_t pick_record;
	uint8_t pick_kcv[KCV_LEN];
	uint8_t key_id;
	uint32_t own, tg;
	uint8_t copies;			// copies on air so far
	bool sending;			// a copy is with the transport
	uint32_t next_at;		// when the next copy goes
	uint8_t msg[GK_MSG_LEN];
	// Receiver
	uint32_t until;			// the window closes
	uint8_t chan_key[GK_KEY_LEN];	// the channel's key while the window is open
	uint8_t chan_system;
	gk_item_t got;			// the key shown, waiting for the user
	uint8_t seen[4][GK_SESSION_LEN];	// sessions already shown in this window
	uint8_t seen_n;
	uint8_t save_id;
	volatile uint8_t job;		// JOB_*: the store
	uint8_t job_result;
	key_put_t put;
	uint8_t kcv[KCV_LEN];
	bool kcv_ok;
	uint8_t seen_state;		// what the screen showed last
	uint32_t seen_s;
	// Generate from Privacy (8.2): the type (UI_KG_*, UI_KG_CHANNEL: not), the key IDs chan_system holds (for a type
	// 5 system of any algorithm, its IDs being unique), the record the key was saved in
	uint8_t kind;
	uint8_t used[32];
	uint16_t record;
} gk_ctx_t;

// The types Privacy > Generate a key makes (8.2): the system type, the algorithm id (channel-modes.md 4: type 5 the PI
// header's, type 6 dmrPrivacyType_t, type 2 P25's), the key's octets, or 0 for a privacy scheme's value in lo..hi
// (two octets, little endian)
static const struct {
	uint8_t sys_type, alg, len;
	uint16_t lo, hi;
} KINDS[UI_KG_COUNT] = {
	[UI_KG_CHANNEL] = { CODEPLUG_SYSTYPE_DMR_AES, GK_ALG_AES256, GK_KEY_LEN, 0, 0 },
	[UI_KG_AES256] = { CODEPLUG_SYSTYPE_DMR_AES, 0x25, 32, 0, 0 },	// DMR_AES_ALG_AES256
	[UI_KG_AES128] = { CODEPLUG_SYSTYPE_DMR_AES, 0x24, 16, 0, 0 },	// DMR_AES_ALG_AES128
	[UI_KG_ARC4] = { CODEPLUG_SYSTYPE_DMR_AES, 0x21, 5, 0, 0 },	// DMR_ARC4_ALG
	[UI_KG_MOTO_BP] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 1, 0, 1, 255 },	// DMR_PRIVACY_MOTOROLA_BP
	// Anytone takes 0 as a key too, but it is the first value anyone tries: never drawn
	[UI_KG_ANY_BP] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 2, 0, 1, 65535 },	// DMR_PRIVACY_ANYTONE_BP
	[UI_KG_KW_SCR] = { CODEPLUG_SYSTYPE_DMR_KW_SCR, 3, 0, 1, 32767 },	// DMR_PRIVACY_KENWOOD_SCR
	[UI_KG_P25_AES] = { CODEPLUG_SYSTYPE_P25, 0x84, 32, 0, 0 },	// P25_CP_ALG_AES256
	[UI_KG_P25_ADP] = { CODEPLUG_SYSTYPE_P25, 0xAA, 5, 0, 0 },	// P25_CP_ALG_ADP
};
_Static_assert(GK_ALG_AES256 == 0x25 && GK_KEY_LEN == 32u, "Generate's AES-256");

bool ui_svc_kg_built(uint8_t kind)
{
	switch (kind) {
	case UI_KG_AES256: case UI_KG_AES128: case UI_KG_ARC4: return CONFIG_DMR_AES;
	case UI_KG_MOTO_BP: case UI_KG_ANY_BP: case UI_KG_KW_SCR: return CONFIG_DMR_CHAN_PRIVACY;
#if CONFIG_P25_AES256
	case UI_KG_P25_AES: return codeplug_systype_built(CODEPLUG_SYSTYPE_P25);
#endif
#if CONFIG_P25_ADP
	case UI_KG_P25_ADP: return codeplug_systype_built(CODEPLUG_SYSTYPE_P25);
#endif
	default: return false;
	}
}

uint8_t ui_svc_kg_systype(uint8_t kind)
{
	return kind < UI_KG_COUNT ? KINDS[kind].sys_type : CODEPLUG_SYSTYPE_NONE;
}

// The key's octets as stored: a privacy scheme's value is two
static uint8_t kind_len(uint8_t kind)
{
	return KINDS[kind].len != 0 ? KINDS[kind].len : 2u;
}

static gk_ctx_t *gk;	// the UI task's; cleared before the block is freed
static volatile bool gk_wiped;	// an emergency wipe ran: a store job still to run stores nothing

static void finish(void)
{
	gk_ctx_t *c = gk;
	group_key_open(false);
	if (c->send && c->state != UI_GK_SENT)
		group_key_cancel();
	crypto_wipe(c, sizeof *c);
	gk = NULL;
	vPortFree(c);
}

// The channel on view: an AES channel with its key: the key into key, its system into *system
static bool channel_key(const radio_view_t *v, uint8_t key[GK_KEY_LEN], uint8_t *system)
{
	const channel_t *ch = &v->ch;
	if (ch->mode != RADIO_MODE_DMR || ch->kind != CODEPLUG_KIND_DMR_AES || ch->aes_ref == 0 || ch->aes_ref > 256)
		return false;
	*system = ch->system;
	return codeplug_traffic_key(ch->system, GK_ALG_AES256, (uint16_t)(ch->aes_ref - 1u), key, GK_KEY_LEN) ==
	       GK_KEY_LEN;
}

// The channel on view an AES one (its key needn't be there yet: Generate can make it): its system into *system
static bool channel_system(const radio_view_t *v, uint8_t *system)
{
	const channel_t *ch = &v->ch;
	if (ch->mode != RADIO_MODE_DMR || ch->kind != CODEPLUG_KIND_DMR_AES || ch->aes_ref == 0 || ch->aes_ref > 256)
		return false;
	*system = ch->system;
	return true;
}

// The DMR AES-256 system ui_svc_aes_system_make makes (network identity UI_AES_NEW_NETWORK), if one is here
static uint8_t made_system(void)
{
	codeplug_system_t s;
	uint8_t block[CODEPLUG_SYS_HDR + 1];
	for (uint8_t n = 0; n < CODEPLUG_SYSTEMS_RUN; n++)
		if (codeplug_system(n, &s, block, 1) >= 1 && s.type == CODEPLUG_SYSTYPE_DMR_AES && s.id_len == 1 &&
		    block[0] == UI_AES_NEW_NETWORK)
			return n;
	return CODEPLUG_SYSTEM_NONE;
}

// Whether system holds an AES-256 key under id
static bool key_there(uint8_t system, uint8_t id)
{
	if (system == CODEPLUG_SYSTEM_NONE)
		return false;
	uint8_t k[GK_KEY_LEN];
	bool there = codeplug_traffic_key(system, GK_ALG_AES256, id, k, sizeof k) == (int)sizeof k;
	crypto_wipe(k, sizeof k);
	return there;
}

static void store_job(void *ctx)
{
	gk_ctx_t *c = ctx;
	if (gk_wiped) {
		c->job_result = KEY_PUT_WRITE_FAILED;
		c->job = JOB_DONE;
		return;
	}
	// Generate on a plain DMR channel (group-key-fill.md 8.1): the system first, then the key into it, then the channel
	// made an AES one on that key. A radio with every system number taken saves nothing
	// (key_store_put finds it by its identity, the one the save gave the key)
	uint8_t system = c->new_chan != 0 ? ui_svc_aes_system_make() : CODEPLUG_SYSTEM_NONE;
	if (c->new_chan != 0 && system == CODEPLUG_SYSTEM_NONE) {
		c->job_result = KEY_PUT_NO_SYSTEM;
		c->job = JOB_DONE;
		return;
	}
	if (c->kind != UI_KG_CHANNEL) {
		// Generate from Privacy (8.2): into the system picked, or one made now on a radio without one of the type
		system = c->chan_system;
		if (system == CODEPLUG_SYSTEM_NONE) {
#if CONFIG_DMR_CHAN_PRIVACY
			if (KINDS[c->kind].sys_type == CODEPLUG_SYSTYPE_DMR_KW_SCR)
				system = ui_svc_priv_system_make();
			else
#endif
			if (KINDS[c->kind].sys_type == CODEPLUG_SYSTYPE_DMR_AES)
				system = ui_svc_aes_system_make();
		}
		c->job_result = system == CODEPLUG_SYSTEM_NONE ? KEY_PUT_NO_SYSTEM :
				key_store_put_to(&c->put, system, c->kcv, &c->record);
		c->job = JOB_DONE;
		return;
	}
	c->job_result = key_store_put(&c->put, c->kcv);
	if (c->new_chan != 0 && c->job_result == KEY_PUT_STORED) {
		channel_t ch;
		if (!codeplug_channel(c->new_chan, &ch) || ch.mode != RADIO_MODE_DMR || ch.kind != CODEPLUG_KIND_NONE) {
			c->job_result = KEY_PUT_WRITE_FAILED;
		} else {
			ch.kind = CODEPLUG_KIND_DMR_AES;
			ch.system = system;
			ch.aes_ref = (uint16_t)(c->put.key_id + 1u);
			ch.aes_opts = 0;
			if (!codeplug_set_channel(c->new_chan, &ch))
				c->job_result = KEY_PUT_WRITE_FAILED;
		}
	}
	c->job = JOB_DONE;
}

uint8_t ui_svc_gk_start(int32_t key, const radio_view_t *v)
{
	if (gk != NULL)
		return UI_GK_WHY_BUSY;
	uint8_t ck[GK_KEY_LEN], system = 0;
	if (key == UI_GK_GENERATE) {
		// On a stored plain DMR channel the save makes the channel an AES one on a new system (group-key-fill.md 8.1)
		uint16_t new_chan = 0;
		if (!channel_system(v, &system)) {
			if (v->vfo || v->channel_number == 0 || v->ch.mode != RADIO_MODE_DMR || v->ch.kind != CODEPLUG_KIND_NONE)
				return UI_GK_WHY_GEN_CHANNEL;
			new_chan = v->channel_number;
			system = made_system();	// one made before: its keys' IDs are taken (NONE: none yet)
		}
		gk_ctx_t *c = pvPortMalloc(sizeof *c);
		if (c == NULL)
			return UI_GK_WHY_BUSY;
		memset(c, 0, sizeof *c);
		gk_wiped = false;
		c->gen = true;
		c->new_chan = new_chan;
		c->state = UI_GK_RANDOM;
		c->chan_system = system;
		// Saved as the channel's own key ID while that is free (an AES channel without its key yet), else the first
		// free ID: the user types another to replace a key. A new AES channel starts at UI_AES_NEW_ID
		uint8_t id = new_chan != 0 ? (uint8_t)UI_AES_NEW_ID : (uint8_t)(v->ch.aes_ref - 1u);
		for (uint16_t i = 1; key_there(system, id) && i <= 256u; i++)
			id = (uint8_t)i;	// 1..255, then 0
		if (key_there(system, id))
			id = (uint8_t)(v->ch.aes_ref - 1u);	// none free: the channel's own, shown as replacing
		c->got.key_id = id;
		c->save_id = id;
		gk = c;
		return UI_GK_WHY_NONE;
	}
	bool have = channel_key(v, ck, &system);
	if (!have) {
		crypto_wipe(ck, sizeof ck);
		return UI_GK_WHY_CHANNEL;
	}
	uint32_t own = v->dmr.own_id;
	if (key >= 0 && (v->dmr.target_private || v->dmr.target_id == 0)) {
		crypto_wipe(ck, sizeof ck);
		return UI_GK_WHY_TARGET;
	}
	if (own == 0 || own > 0xFFFFFFu) {
		crypto_wipe(ck, sizeof ck);
		return UI_GK_WHY_NO_ID;
	}
	key_entry_t e;
	if (key >= 0 && (!ui_svc_key((uint16_t)key, &e) || e.cls != KCV_CLASS_TRAFFIC || e.alg != GK_ALG_AES256 ||
			 e.len != GK_KEY_LEN || !e.kcv_ok || e.key_id > 255)) {
		crypto_wipe(ck, sizeof ck);
		return UI_GK_WHY_KEY;
	}
	gk_ctx_t *c = pvPortMalloc(sizeof *c);
	if (c == NULL) {
		crypto_wipe(ck, sizeof ck);
		return UI_GK_WHY_BUSY;
	}
	memset(c, 0, sizeof *c);
	gk_wiped = false;
	c->own = own;
	if (key < 0) {
		c->state = UI_GK_LISTEN;
		memcpy(c->chan_key, ck, sizeof ck);
		c->chan_system = system;
		c->until = hal_millis() + GK_LISTEN_MS;
		group_key_open(true);
	} else {
		c->send = true;
		c->state = UI_GK_RANDOM;
		c->pick_record = e.record;
		memcpy(c->pick_kcv, e.kcv, KCV_LEN);
		memcpy(c->kcv, e.kcv, KCV_LEN);
		c->kcv_ok = true;
		c->key_id = (uint8_t)e.key_id;
		c->tg = v->dmr.target_id;
		memcpy(c->chan_key, ck, sizeof ck);	// wiped once the message is built
	}
	crypto_wipe(ck, sizeof ck);
	gk = c;
	return UI_GK_WHY_NONE;
}

// The key IDs system holds of algorithm alg: their bits set in used
static bool mark_used(uint16_t key_id, const uint8_t *key, int len, void *ctx)
{
	(void)key;
	(void)len;
	if (key_id <= 255u)
		((uint8_t *)ctx)[key_id / 8u] |= (uint8_t)(1u << (key_id % 8u));
	return true;
}

static bool id_used(const gk_ctx_t *c, uint8_t id)
{
	return (c->used[id / 8u] & (1u << (id % 8u))) != 0;
}

uint8_t ui_svc_gk_gen(uint8_t kind, uint8_t system)
{
	if (gk != NULL)
		return UI_GK_WHY_BUSY;
	if (kind == UI_KG_CHANNEL || kind >= UI_KG_COUNT || !ui_svc_kg_built(kind))
		return UI_GK_WHY_KEY;
	uint8_t type = KINDS[kind].sys_type;
	if (system == CODEPLUG_SYSTEM_NONE) {
		if (type == CODEPLUG_SYSTYPE_P25)
			return UI_GK_WHY_KEY;	// a P25 system is made in the editor, never here (its identity is the user's)
	} else {
		codeplug_system_t s;
		uint8_t block[CODEPLUG_SYS_HDR];
		if (codeplug_system(system, &s, block, 0) < 0 || s.type != type)
			return UI_GK_WHY_KEY;
	}
	gk_ctx_t *c = pvPortMalloc(sizeof *c);
	if (c == NULL)
		return UI_GK_WHY_BUSY;
	memset(c, 0, sizeof *c);
	gk_wiped = false;
	c->gen = true;
	c->kind = kind;
	c->state = UI_GK_RANDOM;
	c->chan_system = system;
	// The IDs taken, from one walk per algorithm: a type 5 system's key IDs are unique whatever their algorithm
	// (channel-modes.md 4), a type 6 system's per algorithm
	if (system != CODEPLUG_SYSTEM_NONE) {
		if (type == CODEPLUG_SYSTYPE_DMR_AES) {
			static const uint8_t algs[] = { 0x25, 0x24, 0x21 };
			for (unsigned i = 0; i < sizeof algs; i++)
				(void)codeplug_traffic_keys(system, algs[i], mark_used, c->used);
		} else {
			(void)codeplug_traffic_keys(system, KINDS[kind].alg, mark_used, c->used);
		}
	}
	// The first free key ID, 1..255 then 0; none free: 1, shown as replacing
	uint8_t id = 1;
	for (uint16_t i = 1; id_used(c, id) && i <= 256u; i++)
		id = (uint8_t)i;
	if (id_used(c, id))
		id = 1;
	c->got.key_id = id;
	c->save_id = id;
	gk = c;
	return UI_GK_WHY_NONE;
}

bool ui_svc_gk_view(ui_gk_view_t *out)
{
	memset(out, 0, sizeof *out);
	if (gk == NULL)
		return false;
	out->state = gk->state;
	out->why = gk->why;
	out->send = gk->send;
	out->gen = gk->gen;
	out->new_chan = gk->new_chan != 0;
	out->replaces = gk->replaces;
	out->copies = gk->copies;
	uint32_t now = hal_millis();
	out->left_s = gk->send || (int32_t)(gk->until - now) <= 0 ? 0 : (gk->until - now + 999u) / 1000u;
	out->sender = gk->got.sender;
	out->key_id = gk->send ? gk->key_id : gk->got.key_id;
	out->save_id = gk->save_id;
	out->kcv_ok = gk->kcv_ok;
	memcpy(out->kcv, gk->kcv, sizeof out->kcv);
	out->tg = gk->tg;
	out->kind = gk->kind;
	out->record = gk->record;
	out->presses = gk->state == UI_GK_RANDOM && entropy_bits() < ENTROPY_FULL ?
		(uint8_t)((ENTROPY_FULL - entropy_bits() + ENTROPY_KEY_BITS - 1u) / ENTROPY_KEY_BITS) : 0;
	return true;
}

void ui_svc_gk_save_id(uint8_t id)
{
	if (gk != NULL && gk->state == UI_GK_GOT && gk->save_id != id) {
		gk->save_id = id;
		gk->replaces = gk->kind != UI_KG_CHANNEL ? id_used(gk, id) : key_there(gk->chan_system, id);
	}
}

void ui_svc_gk_save(void)
{
	if (gk == NULL || gk->state != UI_GK_GOT || gk->job != JOB_NONE)
		return;
	key_put_t *k = &gk->put;
	memset(k, 0, sizeof *k);
	k->cls = KCV_CLASS_TRAFFIC;
	k->type = KINDS[gk->kind].sys_type;
	k->alg = KINDS[gk->kind].alg;
	k->key_id = gk->save_id;
	int n;
	if (gk->kind != UI_KG_CHANNEL) {
		n = 0;	// stored by system number (key_store_put_to), not by identity
	} else if (gk->new_chan != 0) {
		k->identity[0] = UI_AES_NEW_NETWORK;	// the system the save makes (store_job)
		n = 1;
	} else {
		n = key_store_identity(gk->chan_system, k->identity, sizeof k->identity);
	}
	if (n < 0) {
		gk->state = UI_GK_FAILED;
		gk->why = UI_GK_WHY_STORE;
		gk_wipe(&gk->got);
		return;
	}
	k->id_len = (uint8_t)n;
	k->key_len = kind_len(gk->kind);
	k->key = gk->got.key;
	gk->state = UI_GK_SAVING;
	gk->job = JOB_RUNNING;
	if (!storage_job_post(store_job, gk))
		gk->job = JOB_NONE;	// another job is running: the next tick tries again
}

void ui_svc_gk_drop(void)
{
	if (gk == NULL || gk->state != UI_GK_GOT || gk->gen)
		return;
	gk_wipe(&gk->got);	// its session stays seen: a later copy of it isn't shown again
	gk->kcv_ok = false;
	gk->state = UI_GK_LISTEN;
}

void ui_svc_gk_end(void)
{
	if (gk != NULL)
		gk->ending = true;
}

static bool seen(const uint8_t session[GK_SESSION_LEN])
{
	for (uint8_t i = 0; i < gk->seen_n; i++)
		if (memcmp(gk->seen[i], session, GK_SESSION_LEN) == 0)
			return true;
	return false;
}

static void remember(const uint8_t session[GK_SESSION_LEN])
{
	uint8_t i = gk->seen_n < 4 ? gk->seen_n++ : (uint8_t)(hal_millis() & 3u);
	memcpy(gk->seen[i], session, GK_SESSION_LEN);
}

// Generate: once the pool is full, the key from it, shown with its check value for the user's OK (as a received one)
// A privacy scheme's value in lo..hi into key (two octets, little endian): drawn until one lands in the range, never
// folded into it (a modulo would make some values likelier). Each draw is masked to hi's bit width first, so most land:
// all but 0 for the three schemes
static void draw_value(uint8_t key[2], uint16_t lo, uint16_t hi)
{
	uint16_t mask = hi;
	for (unsigned b = 1; b < 16u; b <<= 1)
		mask |= (uint16_t)(mask >> b);
	uint8_t r[32];
	bool found = false;
	while (!found) {
		entropy_take(r, sizeof r);
		for (unsigned i = 0; i + 1u < sizeof r && !found; i += 2u) {
			uint16_t v = (uint16_t)((r[i] | r[i + 1u] << 8) & mask);
			if (v >= lo && v <= hi) {
				key[0] = (uint8_t)v;
				key[1] = (uint8_t)(v >> 8);
				found = true;
			}
			crypto_wipe(&v, sizeof v);
		}
	}
	crypto_wipe(r, sizeof r);
}

static void gen_tick(void)
{
	if (gk->state != UI_GK_RANDOM || entropy_bits() < ENTROPY_FULL)
		return;
	uint8_t kind = gk->kind;
	if (KINDS[kind].len != 0)
		entropy_take(gk->got.key, KINDS[kind].len);
	else
		draw_value(gk->got.key, KINDS[kind].lo, KINDS[kind].hi);
	gk->kcv_ok = kcv_traffic(KINDS[kind].sys_type, KINDS[kind].alg, gk->got.key, kind_len(kind), gk->kcv);
	gk->replaces = kind != UI_KG_CHANNEL ? id_used(gk, gk->save_id) : key_there(gk->chan_system, gk->save_id);
	gk->state = UI_GK_GOT;
}

static void listen_tick(uint32_t now)
{
	if (gk->state == UI_GK_SAVING) {
		if (gk->job == JOB_NONE) {
			gk->job = JOB_RUNNING;
			if (!storage_job_post(store_job, gk))
				gk->job = JOB_NONE;
		} else if (gk->job == JOB_DONE) {
			gk->job = JOB_NONE;
			gk_wipe(&gk->got);
			if (gk->job_result == KEY_PUT_STORED) {
				gk->state = UI_GK_SAVED;
				gk->kcv_ok = true;
			} else {
				gk->state = UI_GK_FAILED;
				gk->why = gk->job_result != KEY_PUT_NO_SYSTEM ? UI_GK_WHY_STORE :
					  gk->new_chan != 0 ? UI_GK_WHY_NO_ROOM :
					  gk->kind != UI_KG_CHANNEL ? UI_GK_WHY_NO_SYSTEM : UI_GK_WHY_STORE;
			}
			group_key_open(false);
			crypto_wipe(gk->chan_key, sizeof gk->chan_key);
		}
		return;
	}
	if (gk->state != UI_GK_LISTEN && gk->state != UI_GK_GOT)
		return;
	uint8_t in[GK_MSG_LEN];
	uint32_t src;
	int n = group_key_take(in, &src);
	if (n > 0 && gk->state == UI_GK_LISTEN) {
		gk_item_t it;
		if (gk_open(in, n, src, gk->chan_key, &it) == GK_OK && !seen(it.session)) {
			remember(it.session);
			gk->got = it;
			gk->save_id = it.key_id;
			gk->kcv_ok = kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, GK_ALG_AES256, it.key, GK_KEY_LEN, gk->kcv);
			gk->state = UI_GK_GOT;
		}
		gk_wipe(&it);
	}
	crypto_wipe(in, sizeof in);
	if (gk->state == UI_GK_LISTEN && (int32_t)(now - gk->until) >= 0) {
		gk->state = UI_GK_FAILED;
		gk->why = UI_GK_WHY_TIMEOUT;
		group_key_open(false);
		crypto_wipe(gk->chan_key, sizeof gk->chan_key);
	}
}

// The stored key read again only now and checked against the pick; the message built and the channel key wiped
static bool build(void)
{
	key_entry_t e;
	uint8_t key[KEY_STORE_MAX_LEN];
	bool found = key_store_get_record(gk->pick_record, &e, key) && e.cls == KCV_CLASS_TRAFFIC && e.kcv_ok &&
		     memcmp(e.kcv, gk->pick_kcv, KCV_LEN) == 0 && e.len == GK_KEY_LEN;
	if (found) {
		uint8_t session[GK_SESSION_LEN];
		entropy_take(session, sizeof session);
		gk_build(gk->msg, gk->chan_key, session, gk->own, gk->key_id, key);
		crypto_wipe(session, sizeof session);
	}
	crypto_wipe(key, sizeof key);
	crypto_wipe(&e, sizeof e);
	crypto_wipe(gk->chan_key, sizeof gk->chan_key);
	return found;
}

static void send_tick(uint32_t now)
{
	if (gk->state == UI_GK_RANDOM) {
		if (entropy_bits() < ENTROPY_FULL)
			return;
		if (!build()) {
			gk->state = UI_GK_FAILED;
			gk->why = UI_GK_WHY_KEY;
			return;
		}
		gk->state = UI_GK_SENDING;
		gk->next_at = now;
	}
	if (gk->state != UI_GK_SENDING)
		return;
	if (gk->sending) {
		gk_send_state_t st = group_key_send_state();
		if (st == GK_SEND_SENDING)
			return;
		gk->sending = false;
		if (st != GK_SEND_SENT) {
			gk->state = UI_GK_FAILED;
			gk->why = UI_GK_WHY_SEND;
			crypto_wipe(gk->msg, sizeof gk->msg);
			return;
		}
		gk->copies++;
		gk->next_at = now + GK_COPY_GAP_MS;
		if (gk->copies >= GK_COPIES) {
			gk->state = UI_GK_SENT;
			crypto_wipe(gk->msg, sizeof gk->msg);
			return;
		}
	}
	if ((int32_t)(now - gk->next_at) >= 0) {
		if (group_key_send(gk->tg, gk->msg)) {
			gk->sending = true;
		} else {
			gk->state = UI_GK_FAILED;
			gk->why = UI_GK_WHY_SEND;
			crypto_wipe(gk->msg, sizeof gk->msg);
		}
	}
}

__attribute__((noinline)) bool ui_svc_gk_tick(const radio_view_t *v, uint32_t now)
{
	(void)v;
	if (gk == NULL)
		return false;
	if (gk->ending) {
		if (gk->job != JOB_RUNNING)
			finish();
		return false;
	}
	// While the pool still wants randomness (Generate, or a sender before its message): the receiver's noise, as key
	// fill and OTAR take it (key-fill.md 6.1); key presses go on counting
	if (gk->state == UI_GK_RANDOM && (gk->gen || gk->send))
		ui_svc_noise_want(now);
	if (gk->send)
		send_tick(now);
	else if (gk->gen && gk->state == UI_GK_RANDOM)
		gen_tick();
	else if (gk->gen && gk->state == UI_GK_SAVING)
		listen_tick(now);	// the store's steps only: a generated key has no window
	else if (!gk->gen)
		listen_tick(now);
	uint32_t s = gk->send || (int32_t)(gk->until - now) <= 0 ? 0 : (gk->until - now) / 1000u;
	bool changed = gk->state != gk->seen_state || s != gk->seen_s;
	gk->seen_state = gk->state;
	gk->seen_s = s;
	return changed;
}

// The emergency wipe's RAM step (zeroize.md 4.2): called by zeroize_ram_hook with the scheduler suspended. The session
// is wiped in place and left ending; the UI task frees it on its next tick
void ui_svc_gk_zeroize(void)
{
	gk_ctx_t *c = gk;
	if (c != NULL) {
		uint8_t job = c->job;
		crypto_wipe(c, sizeof *c);
		c->job = job;
		c->ending = true;
	}
	gk_wiped = true;
}

#endif	// CONFIG_GROUP_KEY_FILL
