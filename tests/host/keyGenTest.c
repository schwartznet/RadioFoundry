// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Generate a key (docs/spec/group-key-fill.md 8) through the group key session (core/ui/ui_svc_groupkey.c), with the
// randomness pool and the check value real and the transport, store, heap and codeplug faked: no key before the pool is
// full, the key ID it offers, the "replaces" warning, the key the store is handed and its check value, two keys never
// the same, and the session's block wiped on every way out (saved, left, the emergency wipe). And Privacy > Generate
// a key (8.2): a type and system picked, the first free key ID of that system, the key's length by type, a privacy
// scheme's value drawn in its range, the system made when there is none.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "keyfill/groupkey.h"
#include "keyfill/groupkey_api.h"
#include "support/entropy.h"
#include "support/kcv.h"
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_records.h"
#include "codeplug/codeplug_tag.h"
#include "codeplug/key_store.h"
#include "storage/storage.h"
#include "radio/radio.h"
#include "ui/ui_svc.h"
#include "board.h"
#include "FreeRTOS.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

const board_t board;
static uint32_t now, micros;
uint32_t hal_millis(void) { return now; }
uint32_t hal_micros(void) { return micros += 977u; }

static size_t nonzero(const void *p, size_t n)
{
	const uint8_t *b = p;
	size_t k = 0;
	for (size_t i = 0; i < n; i++)
		k += b[i] != 0;
	return k;
}

// The heap: a block freed is checked for leftovers first
static void *heap_block;
static size_t heap_size, freed_leftover;
static int frees;
void *pvPortMalloc(size_t n)
{
	heap_block = malloc(n);
	heap_size = n;
	return heap_block;
}
void vPortFree(void *p)
{
	freed_leftover = nonzero(p, heap_size);
	frees++;
	free(p);
	heap_block = NULL;
}

// The receiver's noise (ui_svc_keyfill.c): asked for while the pool still wants randomness
static int noise_asks;
void ui_svc_noise_want(uint32_t t) { (void)t; noise_asks++; }

// The transport: never used by Generate
static int transport_calls;
void group_key_open(bool open) { (void)open; }
void group_key_cancel(void) { transport_calls++; }
int group_key_take(uint8_t out[GK_MSG_LEN], uint32_t *src) { (void)out; (void)src; transport_calls++; return 0; }
bool group_key_send(uint32_t tg, const uint8_t msg[GK_MSG_LEN]) { (void)tg; (void)msg; transport_calls++; return false; }
gk_send_state_t group_key_send_state(void) { return GK_SEND_IDLE; }

// The codeplug: the channel's system holds AES-256 keys under the IDs in stored[]
#define SYSTEM	2u
static bool stored[256];
// Privacy > Generate (8.2): SYSTEM a DMR AES system when sys_aes (its AES-128 keys in stored128[]); PRIV a type 6 one
// once made (its Kenwood keys in stored_kw[])
#define PRIV	6u
static bool sys_aes, priv_made, stored128[256], stored_kw[256];
static int priv_makes;
int codeplug_traffic_keys(uint8_t system, uint8_t alg, codeplug_traffic_fn fn, void *ctx)
{
	static const uint8_t k[GK_KEY_LEN];
	const bool *ids = system == SYSTEM && alg == GK_ALG_AES256 ? stored : system == SYSTEM && alg == 0x24 ? stored128 :
			  system == PRIV && alg == 3 ? stored_kw : NULL;
	int n = 0;
	for (unsigned i = 0; ids != NULL && i < 256; i++)
		if (ids[i] && (n++, !fn((uint16_t)i, k, GK_KEY_LEN, ctx)))
			break;
	return n;
}
uint8_t ui_svc_priv_system_make(void)
{
	priv_makes++;
	priv_made = true;
	return PRIV;
}
int codeplug_traffic_key(uint8_t system, uint8_t alg, uint16_t key_id, uint8_t *key, uint16_t cap)
{
	if (system != SYSTEM || alg != GK_ALG_AES256 || key_id > 255 || !stored[key_id] || cap < GK_KEY_LEN)
		return -1;
	memset(key, 0xA5, GK_KEY_LEN);
	return GK_KEY_LEN;
}

// The store: the key it is handed, kept for the checks; its job held until the test runs it
static storage_job_fn job_fn;
static void *job_ctx;
static key_put_t put;
static uint8_t put_key[GK_KEY_LEN];
static int stores;
bool storage_job_post(storage_job_fn fn, void *ctx)
{
	if (job_fn != NULL)
		return false;
	job_fn = fn;
	job_ctx = ctx;
	return true;
}
uint16_t key_store_count(void) { return 0; }
bool key_store_get(uint16_t i, key_entry_t *e, uint8_t *key) { (void)i; (void)e; (void)key; return false; }
bool key_store_get_record(uint16_t r, key_entry_t *e, uint8_t *key) { (void)r; (void)e; (void)key; return false; }
bool ui_svc_key(uint16_t i, key_entry_t *e) { (void)i; (void)e; return false; }
int key_store_identity(uint8_t system, uint8_t *out, uint8_t cap)
{
	if (system != SYSTEM || cap < 1)
		return -1;
	out[0] = (uint8_t)system;
	return 1;
}
// Generate from Privacy stores by system number: the system it was given, the record it answers
static uint8_t put_to_system;
uint8_t key_store_put_to(const key_put_t *p, uint8_t system, uint8_t kcv[KCV_LEN], uint16_t *record)
{
	put = *p;
	memset(put_key, 0, sizeof put_key);
	memcpy(put_key, p->key, p->key_len);
	put.key = put_key;
	put_to_system = system;
	stores++;
	*record = 0x1905u;
	return kcv_traffic(p->type, p->alg, p->key, p->key_len, kcv) ? KEY_PUT_STORED : KEY_PUT_BAD;
}
uint8_t key_store_put(const key_put_t *p, uint8_t kcv[KCV_LEN])
{
	put = *p;
	memcpy(put_key, p->key, GK_KEY_LEN);
	put.key = put_key;
	stores++;
	return kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, p->alg, p->key, p->key_len, kcv) ? KEY_PUT_STORED : KEY_PUT_BAD;
}

// Generate on a plain DMR channel (group-key-fill.md 8.1): the system ui_svc_aes_system_make makes (number MADE,
// network 1), the channel read and written back by the store job
#define MADE	5u
#define CHAN	7u
static bool sys_made, make_fails;
static int makes, chan_writes;
static channel_t chan_stored;
int codeplug_system(uint8_t n, codeplug_system_t *s, uint8_t *block, uint16_t cap)
{
	if ((sys_aes && n == SYSTEM) || (priv_made && n == PRIV)) {
		memset(s, 0, sizeof *s);
		s->type = n == PRIV ? CODEPLUG_SYSTYPE_DMR_KW_SCR : CODEPLUG_SYSTYPE_DMR_AES;
		s->id_len = n == PRIV ? 0 : 1;
		if (cap >= 1)
			block[0] = (uint8_t)n;
		return n == PRIV ? 0 : 1;
	}
	if (!sys_made || n != MADE)
		return -1;
	memset(s, 0, sizeof *s);
	s->type = CODEPLUG_SYSTYPE_DMR_AES;
	s->id_len = 1;
	if (cap >= 1)
		block[0] = UI_AES_NEW_NETWORK;
	return 1;
}
uint8_t ui_svc_aes_system_make(void)
{
	makes++;
	if (make_fails)
		return CODEPLUG_SYSTEM_NONE;
	sys_made = true;
	return MADE;
}
bool codeplug_channel(uint16_t number, channel_t *out)
{
	if (number != CHAN)
		return false;
	*out = chan_stored;
	return true;
}
bool codeplug_set_channel(uint16_t number, const channel_t *ch)
{
	if (number != CHAN)
		return false;
	chan_stored = *ch;
	chan_writes++;
	return true;
}

static radio_view_t view(bool aes, uint16_t aes_ref)
{
	radio_view_t v;
	memset(&v, 0, sizeof v);
	v.ch.mode = aes ? RADIO_MODE_DMR : RADIO_MODE_FM;
	v.ch.kind = aes ? CODEPLUG_KIND_DMR_AES : 0;
	v.ch.aes_ref = aes_ref;
	v.ch.system = SYSTEM;
	return v;
}

static void tick(const radio_view_t *v)
{
	now += 20;
	(void)ui_svc_gk_tick(v, now);
}

static void fill_pool(void)
{
	for (int i = 0; i < 64 && entropy_bits() < ENTROPY_FULL; i++) {
		uint32_t press = (uint32_t)i * 2654435761u;
		entropy_stir(&press, sizeof press, ENTROPY_KEY_BITS);
	}
}

static void run_job(void)
{
	storage_job_fn fn = job_fn;
	void *ctx = job_ctx;
	job_fn = NULL;
	if (fn != NULL)
		fn(ctx);
}

// Start, fill the pool and tick until the key is shown
static bool shown(const radio_view_t *v, ui_gk_view_t *g)
{
	if (ui_svc_gk_start(UI_GK_GENERATE, v) != UI_GK_WHY_NONE)
		return false;
	fill_pool();
	tick(v);
	return ui_svc_gk_view(g) && g->state == UI_GK_GOT;
}

static void end_session(const radio_view_t *v)
{
	ui_svc_gk_end();
	tick(v);
}

// Privacy > Generate: start, fill the pool and tick until the key is shown
static bool gen_shown(uint8_t kind, uint8_t system, const radio_view_t *v, ui_gk_view_t *g)
{
	if (ui_svc_gk_gen(kind, system) != UI_GK_WHY_NONE)
		return false;
	fill_pool();
	tick(v);
	return ui_svc_gk_view(g) && g->state == UI_GK_GOT && g->kind == kind;
}

// ... and saved under the ID offered: the store's octets in put_key
static bool gen_saved(uint8_t kind, uint8_t system, const radio_view_t *v)
{
	ui_gk_view_t g;
	if (!gen_shown(kind, system, v, &g))
		return false;
	ui_svc_gk_save();
	run_job();
	tick(v);
	bool ok = ui_svc_gk_view(&g) && g.state == UI_GK_SAVED;
	end_session(v);
	return ok;
}

// A privacy scheme's value, drawn many times: always in lo..hi, never 0, never folded (the top of the range seen too)
static void range_draws(uint8_t kind, uint8_t alg, uint16_t lo, uint16_t hi, const radio_view_t *v)
{
	bool seen_top = false, seen_low = false;
	int bad = 0, distinct = 0;
	static bool hit[65536];
	memset(hit, 0, sizeof hit);
	for (int i = 0; i < 300; i++) {
		int before = stores;
		if (!gen_saved(kind, PRIV, v) || stores != before + 1 || put.alg != alg || put.key_len != 2) {
			bad++;
			continue;
		}
		uint16_t val = (uint16_t)(put_key[0] | put_key[1] << 8);
		bad += val < lo || val > hi;
		seen_top |= val > hi - hi / 4u;
		seen_low |= val <= lo + hi / 4u;
		distinct += !hit[val];
		hit[val] = true;
	}
	CHECK(bad == 0 && seen_top && seen_low);
	CHECK(distinct > (hi < 300 ? 150 : 280));	// two values the same now and then, not a stuck draw
	CHECK(frees > 0 && freed_leftover == 0);
}

static void privacy_generate(void)
{
	radio_view_t fm = view(false, 0);	// not tied to a channel: any channel will do
	ui_gk_view_t g;
	memset(stored, 0, sizeof stored);
	sys_aes = true;

	// Not in this build, or not a generate type: refused, nothing allocated
	CHECK(ui_svc_gk_gen(UI_KG_CHANNEL, SYSTEM) == UI_GK_WHY_KEY && heap_block == NULL);
	CHECK(ui_svc_gk_gen(UI_KG_P25_AES, CODEPLUG_SYSTEM_NONE) == UI_GK_WHY_KEY && heap_block == NULL);
	CHECK(!ui_svc_kg_built(UI_KG_P25_ADP) && ui_svc_kg_built(UI_KG_ARC4) && ui_svc_kg_built(UI_KG_KW_SCR));
	// A system of another type than the type's
	CHECK(ui_svc_gk_gen(UI_KG_KW_SCR, SYSTEM) == UI_GK_WHY_KEY && heap_block == NULL);

	// DMR AES-128 into SYSTEM: its key IDs are unique whatever their algorithm, so with AES-256 at 1 and AES-128 at 2
	// the first free one is 3; typing 1 or 2 says it replaces
	stored[1] = stored128[2] = true;
	CHECK(gen_shown(UI_KG_AES128, SYSTEM, &fm, &g) && g.save_id == 3 && !g.replaces && g.kcv_ok && !g.new_chan);
	ui_svc_gk_save_id(1);
	CHECK(ui_svc_gk_view(&g) && g.replaces);
	ui_svc_gk_save_id(2);
	CHECK(ui_svc_gk_view(&g) && g.replaces);
	ui_svc_gk_save_id(9);
	CHECK(ui_svc_gk_view(&g) && !g.replaces);
	ui_gk_view_t shown_g = g;
	ui_svc_gk_save();
	CHECK(job_fn != NULL);
	run_job();
	tick(&fm);
	CHECK(put_to_system == SYSTEM && put.cls == KCV_CLASS_TRAFFIC && put.type == CODEPLUG_SYSTYPE_DMR_AES &&
	      put.alg == 0x24 && put.key_len == 16 && put.key_id == 9 && put.id_len == 0);
	CHECK(nonzero(put_key, 16) > 10 && nonzero(&put_key[16], 16) == 0);
	uint8_t kcv[KCV_LEN];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, 0x24, put_key, 16, kcv) && memcmp(kcv, shown_g.kcv, KCV_LEN) == 0);
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_SAVED && g.record == 0x1905u && g.kind == UI_KG_AES128);
	CHECK(transport_calls == 0);
	int f = frees;
	end_session(&fm);
	CHECK(frees == f + 1 && freed_leftover == 0);

	// ARC4: five octets
	CHECK(gen_saved(UI_KG_ARC4, SYSTEM, &fm) && put.alg == 0x21 && put.key_len == 5 && nonzero(&put_key[5], 27) == 0);

	// Kenwood with no type 6 system: the save makes one, then stores into it; the first free ID of a new system is 1
	CHECK(gen_shown(UI_KG_KW_SCR, CODEPLUG_SYSTEM_NONE, &fm, &g) && g.save_id == 1 && !g.replaces);
	CHECK(priv_makes == 0);	// nothing written before the storage job
	ui_svc_gk_save();
	run_job();
	tick(&fm);
	CHECK(priv_makes == 1 && put_to_system == PRIV && put.type == CODEPLUG_SYSTYPE_DMR_KW_SCR && put.alg == 3 &&
	      put.key_len == 2 && put.key_id == 1);
	uint16_t val = (uint16_t)(put_key[0] | put_key[1] << 8);
	CHECK(val >= 1 && val <= 32767);
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_KW_SCR, 3, put_key, 2, kcv) && ui_svc_gk_view(&g) && g.kcv_ok &&
	      memcmp(kcv, g.kcv, KCV_LEN) == 0);
	end_session(&fm);
	// Its key IDs now: 1 taken, so 2 offered
	stored_kw[1] = true;
	CHECK(gen_shown(UI_KG_KW_SCR, PRIV, &fm, &g) && g.save_id == 2);
	// Left without a save: nothing stored, the key wiped with the block
	int s0 = stores;
	end_session(&fm);
	CHECK(stores == s0 && heap_block == NULL && freed_leftover == 0);
	// The emergency wipe with a privacy key shown: wiped in place, nothing stored after
	CHECK(gen_shown(UI_KG_MOTO_BP, PRIV, &fm, &g));
	ui_svc_gk_zeroize();
	CHECK(heap_block != NULL && nonzero(heap_block, heap_size) <= 1);
	tick(&fm);
	CHECK(heap_block == NULL && freed_leftover == 0 && stores == s0);

	// The range draws: Motorola 1-255, Anytone 1-65535 (never 0), Kenwood 1-32767
	range_draws(UI_KG_MOTO_BP, 1, 1, 255, &fm);
	range_draws(UI_KG_ANY_BP, 2, 1, 65535, &fm);
	range_draws(UI_KG_KW_SCR, 3, 1, 32767, &fm);
	sys_aes = false;
}

int main(void)
{
	radio_view_t fm = view(false, 0), aes = view(true, 4);	// the channel's key ID is 3
	ui_gk_view_t g;

	// Only on an AES channel; nothing allocated otherwise
	CHECK(ui_svc_gk_start(UI_GK_GENERATE, &fm) == UI_GK_WHY_GEN_CHANNEL && heap_block == NULL);
	CHECK(!ui_svc_gk_view(&g));

	// No key until the pool is full: the screen asks for presses
	entropy_wipe();
	CHECK(ui_svc_gk_start(UI_GK_GENERATE, &aes) == UI_GK_WHY_NONE);
	tick(&aes);
	CHECK(ui_svc_gk_view(&g) && g.gen && !g.send && g.state == UI_GK_RANDOM && g.presses > 0);
	CHECK(noise_asks == 1);	// the receiver's noise asked for, as key fill does (key-fill.md 6.1)
	CHECK(ui_svc_gk_start(UI_GK_GENERATE, &aes) == UI_GK_WHY_BUSY);
	fill_pool();
	tick(&aes);
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_GOT && g.kcv_ok && !g.replaces);
	tick(&aes);
	CHECK(noise_asks == 2);	// not once the key is shown
	// Offered as the channel's own key ID while that is free
	CHECK(g.key_id == 3 && g.save_id == 3);
	ui_gk_view_t first = g;

	// OK stores it in the channel's system as an AES-256 traffic key; the check value shown is the stored key's
	ui_svc_gk_save();
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_SAVING && job_fn != NULL);
	run_job();
	tick(&aes);
	CHECK(stores == 1 && put.cls == KCV_CLASS_TRAFFIC && put.type == CODEPLUG_SYSTYPE_DMR_AES &&
	      put.alg == GK_ALG_AES256 && put.key_id == 3 && put.key_len == GK_KEY_LEN && put.id_len == 1 &&
	      put.identity[0] == SYSTEM);
	CHECK(nonzero(put_key, sizeof put_key) > 20);
	uint8_t kcv[KCV_LEN];
	CHECK(kcv_traffic(CODEPLUG_SYSTYPE_DMR_AES, GK_ALG_AES256, put_key, GK_KEY_LEN, kcv) &&
	      memcmp(kcv, first.kcv, KCV_LEN) == 0);
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_SAVED && g.save_id == 3);
	CHECK(transport_calls == 0);	// nothing went on air or was listened for
	end_session(&aes);
	CHECK(!ui_svc_gk_view(&g) && frees == 1 && freed_leftover == 0);
	uint8_t key1[GK_KEY_LEN];
	memcpy(key1, put_key, sizeof key1);

	// The channel's key ID taken: the first free one (1 is taken too, so 2). Typing a taken ID warns
	stored[3] = stored[1] = true;
	CHECK(shown(&aes, &g) && g.save_id == 2 && !g.replaces);
	ui_svc_gk_save_id(1);
	CHECK(ui_svc_gk_view(&g) && g.save_id == 1 && g.replaces);
	ui_svc_gk_save_id(9);
	CHECK(ui_svc_gk_view(&g) && g.save_id == 9 && !g.replaces);
	ui_svc_gk_save_id(3);
	ui_svc_gk_save();
	run_job();
	tick(&aes);
	CHECK(stores == 2 && put.key_id == 3 && ui_svc_gk_view(&g) && g.state == UI_GK_SAVED);
	// A second key is not the first
	CHECK(memcmp(key1, put_key, sizeof key1) != 0);
	end_session(&aes);
	CHECK(frees == 2 && freed_leftover == 0);

	// Back on the key: Drop does nothing (there is no window), leaving stores nothing and wipes the key
	CHECK(shown(&aes, &g));
	ui_svc_gk_drop();
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_GOT);
	end_session(&aes);
	CHECK(stores == 2 && frees == 3 && freed_leftover == 0);

	// The emergency wipe with a key shown: wiped in place, freed by the next tick, nothing stored after
	CHECK(shown(&aes, &g));
	ui_svc_gk_zeroize();
	CHECK(heap_block != NULL && nonzero(heap_block, heap_size) <= 1);	// only the job state is kept
	tick(&aes);
	CHECK(frees == 4 && freed_leftover == 0 && stores == 2);

	// Every ID taken: offered the channel's own, and saving says it replaces
	memset(stored, 1, sizeof stored);
	CHECK(shown(&aes, &g) && g.save_id == 3 && g.replaces);
	end_session(&aes);

	// A plain DMR channel (8.1): the VFO and a channel of another kind are refused; a stored one offers key ID 1 and
	// says the save makes it an AES channel. The save makes the system, stores the key under its identity and turns
	// the channel into an AES one on it with that key ID
	radio_view_t dmr = view(false, 0), vfo;
	dmr.ch.mode = RADIO_MODE_DMR;
	dmr.ch.system = CODEPLUG_SYSTEM_NONE;
	dmr.channel_number = CHAN;
	vfo = dmr;
	vfo.vfo = true;
	vfo.channel_number = 0;
	CHECK(ui_svc_gk_start(UI_GK_GENERATE, &vfo) == UI_GK_WHY_GEN_CHANNEL && heap_block == NULL);
	radio_view_t p25 = dmr;
	p25.ch.kind = CODEPLUG_KIND_DMR_AES + 1u;
	CHECK(ui_svc_gk_start(UI_GK_GENERATE, &p25) == UI_GK_WHY_GEN_CHANNEL && heap_block == NULL);
	chan_stored = dmr.ch;
	chan_stored.color_code = 4;
	CHECK(shown(&dmr, &g) && g.new_chan && g.save_id == UI_AES_NEW_ID && !g.replaces && makes == 0);
	ui_svc_gk_save();
	CHECK(makes == 0 && job_fn != NULL);	// nothing written before the storage job runs
	run_job();
	tick(&dmr);
	CHECK(put.id_len == 1 && put.identity[0] == UI_AES_NEW_NETWORK && put.key_id == UI_AES_NEW_ID);
	CHECK(makes == 1 && chan_writes == 1 && chan_stored.kind == CODEPLUG_KIND_DMR_AES && chan_stored.system == MADE &&
	      chan_stored.aes_ref == UI_AES_NEW_ID + 1u && chan_stored.aes_opts == 0 && chan_stored.color_code == 4);
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_SAVED && g.save_id == UI_AES_NEW_ID);
	end_session(&dmr);
	CHECK(heap_block == NULL && freed_leftover == 0);
	// Every system number taken: nothing stored, the channel unchanged, and the screen says why
	chan_stored = dmr.ch;
	make_fails = true;
	int before = stores;
	CHECK(shown(&dmr, &g) && g.new_chan);
	ui_svc_gk_save();
	run_job();
	tick(&dmr);
	CHECK(stores == before && chan_writes == 1 && chan_stored.kind == CODEPLUG_KIND_NONE);
	CHECK(ui_svc_gk_view(&g) && g.state == UI_GK_FAILED && g.why == UI_GK_WHY_NO_ROOM);
	end_session(&dmr);
	// A channel that changed under the save (no longer plain DMR): the key is stored, the channel left alone
	make_fails = false;
	chan_stored = dmr.ch;
	chan_stored.mode = RADIO_MODE_FM;
	CHECK(shown(&dmr, &g));
	ui_svc_gk_save();
	run_job();
	tick(&dmr);
	CHECK(chan_writes == 1 && ui_svc_gk_view(&g) && g.state == UI_GK_FAILED && g.why == UI_GK_WHY_STORE);
	end_session(&dmr);

	privacy_generate();

	if (failures == 0)
		printf("# keyGenTest PASSED\n");
	else
		printf("# keyGenTest FAILED (%d)\n", failures);
	return failures != 0;
}
