// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
#include "config.h"
#if CONFIG_DMR_AES
#include <string.h>
#include "board.h"
#include "codeplug/codeplug_records.h"
#include "dmr/dmrAes.h"
#include "dmr/dmrArc4.h"
#include "dmr/dmrData.h"
#include "dmr/dmrPrivacy.h"
#include "radio/radio.h"
#include "radio/radio_aes.h"
#include "settings/settings.h"
#if CONFIG_OTAR
#include "otar/otar_keys.h"
#include "storage/storage.h"
#include "support/utc_clock.h"
#include "hal_rtc.h"
#if CONFIG_SATELLITE_TLE
#include "position/position.h"
#endif
#endif

static dmrAesState_t channel_keys;
static uint16_t channel_key_ref;
static uint8_t channel_key_alg;
static uint8_t channel_key_system;
static bool channel_tx_allowed;
static dmrAesSeq_t aes_seq;		// the radio's MI sequence, every key

#define RADIO_AES_PART
#include "radio_aes_otar.c"	// the OTAR engine's half (the fork's)


static uint8_t radio_aes_alg(const channel_t *ch)
{
	return ch->aes_alg == DMR_ARC4_ALG || ch->aes_alg == DMR_AES_ALG_AES128 ? ch->aes_alg : DMR_AES_ALG_AES256;
}

void radio_aes_start(uint32_t saved)
{
	dmrAesSeqStart(&aes_seq, saved);	// TX waits for the next reservation
	radio_aes_otar_start();
}

uint8_t radio_aes_tx_deny(const channel_t *ch)
{
	if (!ch->aes_ref || channel_key_ref != ch->aes_ref || channel_key_alg != radio_aes_alg(ch) ||
	    channel_key_system != ch->system || !channel_tx_allowed)
		return TXDENY_AES_KEY;
	return aes_seq.left == 0 ? TXDENY_AES_WAIT : TXDENY_NONE;
}

typedef struct {
	int tx_id;		// the channel's TX key ID, -1 = none
	uint8_t next;		// the next free slot for another key
	uint8_t alg;		// the keys' algorithm (the channel's)
} load_ctx_t;

static bool load_key(uint16_t key_id, const uint8_t *key, int len, void *ctx)
{
	load_ctx_t *l = (load_ctx_t *)ctx;

	// The PI header carries 8 bits of key ID: a key past them can't be named by a call
	if (len != (int)dmrAesKeyBytes(l->alg) || key_id > 0xFF)
		return true;
	if ((int)key_id == l->tx_id) {
		dmrAesSetKey(&channel_keys, 0, l->alg, (uint8_t)key_id, key);
	} else if (l->next < DMR_AES_KEY_SLOTS) {
		dmrAesSetKey(&channel_keys, l->next++, l->alg, (uint8_t)key_id, key);
	}
	// Full: walk on only while the TX key may be still to come
	return l->next < DMR_AES_KEY_SLOTS || (l->tx_id >= 0 && channel_keys.keys[0].alg == 0);
}

bool radio_aes_configure(const channel_t *ch, dmr_call_config_t *cfg)
{
	// The call stack refuses an over it can't encrypt, even if it gets past the radio task's TX check.
	cfg->tx_crypt_required = ch->kind == CODEPLUG_KIND_DMR_AES;
	// Encrypted only: digital monitor (hear_all, set before) still plays everything, as it does other color codes
	cfg->listen.encrypted_only = radio_aes_enc_only(ch, cfg->listen.hear_all);
	if (!cfg->tx_crypt_required) {
		if (channel_key_ref != 0 || dmrAesHasKeys(&channel_keys)) {
			dmrAesClearKeys(&channel_keys);
			channel_key_ref = 0;
			channel_tx_allowed = false;
		}
		return false;
	}

	codeplug_system_t sys;
	uint8_t block[CODEPLUG_SYS_HDR];
	uint8_t alg = radio_aes_alg(ch);
	channel_tx_allowed = false;
	channel_key_ref = 0;
	channel_key_alg = alg;
	channel_key_system = ch->system;
	dmrAesClearKeys(&channel_keys);
	bool sys_ok = codeplug_system(ch->system, &sys, block, 0) >= 0 && sys.type == CODEPLUG_SYSTYPE_DMR_AES;
#if CONFIG_OTAR
	if (sys_ok && alg == DMR_AES_ALG_AES256 && ch->aes_ref && ch->aes_ref <= 256 && otar_on(&otar) &&
	    otar_system(&otar) == ch->system) {
		// A managed system (otar.md 8): the channel's reference is a CKR; TX with the active keyset's key, RX with
		// the active, the next and, through the overlap, the previous one, chosen by each call's key ID
		uint8_t ckr = otar_ckr(ch->aes_ref), kid;
		// The net runs a single keyset on CKR 1 (otar_start/rk_step). A channel whose reference was filled as a
		// low CKR (aes_ref = key id + 1, e.g. the net control's own start key) resolves to CKR 2-4, which the net
		// never keys; fall back to the net's CKR 1 so the channel still binds the net key instead of showing NO KEY.
		if (ckr != 1u && !otar_kid(&otar, OTAR_ACTIVE, ckr, &kid) && otar_kid(&otar, OTAR_ACTIVE, 1u, &kid))
			ckr = 1u;
		if (otar_kid(&otar, OTAR_ACTIVE, ckr, &kid) && load_slot(0, ch->system, kid)) {
			dmrAesSetTx(&channel_keys, 0);
			channel_key_ref = ch->aes_ref;
			channel_tx_allowed = (sys.flags & CODEPLUG_SYS_TX) != 0;
		}
		if (otar_kid(&otar, OTAR_NEXT, ckr, &kid))
			(void)load_slot(1, ch->system, kid);
		if (prev_live && otar_kid(&otar, OTAR_PREV, ckr, &kid))
			(void)load_slot(2, ch->system, kid);
	} else
#endif
	if (sys_ok) {
		// Every key of the system of the channel's algorithm (AES-256, AES-128 or ARC4): slot 0 for the channel's
		// TX key, the rest heard by the PI header's key ID
		load_ctx_t l = { .tx_id = ch->aes_ref && ch->aes_ref <= 256 ? (int)ch->aes_ref - 1 : -1, .next = 1,
				 .alg = alg };
		codeplug_traffic_keys(ch->system, alg, load_key, &l);
		if (dmrAesSetTx(&channel_keys, 0)) {
			channel_key_ref = ch->aes_ref;
			channel_tx_allowed = (sys.flags & CODEPLUG_SYS_TX) != 0;
		}
	}
	channel_keys.seq = &aes_seq;
	if (!dmrAesHasKeys(&channel_keys))
		return false;
	cfg->crypt = RADIO_AES_CALL_HOOK;
	cfg->crypt_ctx = &channel_keys;
	if (!dmrAesTxKey(&channel_keys, &cfg->tx_crypt_alg, &cfg->tx_crypt_key_id))
		return false;
	cfg->crypt_mi = dmrAesNewMi;
	cfg->tx_fid = DMR_PRIVACY_FID;
	cfg->tx_svc |= DMR_PRIVACY_SERVICE_OPTION;
	return true;
}

void radio_aes_wipe(void)
{
	dmrAesClearKeys(&channel_keys);	// keeps the MI sequence: positions already sent stay used
	channel_key_ref = 0;
	channel_key_system = 0;
	channel_tx_allowed = false;
}

bool radio_aes_enc_only(const channel_t *ch, bool monitor)
{
	return ch->kind == CODEPLUG_KIND_DMR_AES && (ch->aes_opts & CODEPLUG_AES_ENC_ONLY) != 0 && !monitor;
}

bool radio_aes_data_config(const channel_t *ch, bool monitor, dmrDataPrivacy_t *p)
{
	if (ch->kind != CODEPLUG_KIND_DMR_AES)
		return false;
	// AES-256 OFB, a new MI from the radio's sequence for every packet. Without the key no data packet goes, and none
	// is sent in the clear
	memset(p, 0, sizeof *p);
	// Encrypted only: clear packets dropped even without the key (13.3); digital monitor turns it off
	p->rxClearDrop = radio_aes_enc_only(ch, monitor);
	uint8_t alg, kid;
	// Packet data has an AES-256 form only: on an AES-128 or ARC4 channel it is held back, never sent in the clear
	if (!dmrAesTxKey(&channel_keys, &alg, &kid) || alg != DMR_AES_ALG_AES256) {
		p->mode = DMR_DATA_PRIVACY_BLOCK;
		return true;
	}
	p->mode = DMR_DATA_PRIVACY_ENCRYPT;
	p->alg = DMR_AES_DATA_ALG;
	p->keyId = kid;
	p->crypt = dmrAesDataCrypt;
	p->newMi = dmrAesDataMi;
	p->ctx = &channel_keys;
	return true;
}

bool radio_aes_poll(const channel_t *ch, uint32_t own_id, uint32_t now_ms)
{
	bool keys = radio_aes_otar_poll(ch, now_ms);
	dmrAesSeqSettle(&aes_seq);
	uint32_t stored = SETTINGS_FIELD(aes_mi_res);

	if (aes_seq.pending != 0) {
		if (stored != aes_seq.pending) {
			dmrAesSeqDropPending(&aes_seq);		// overwritten by a restore: ask again
		} else if (settings_u32_is_saved(offsetof(settings_t, aes_mi_res), stored)) {
			dmrAesSeqReserved(&aes_seq, stored);
		}
		return keys;
	}
	// Repair a restored reservation even off AES channels, without rewinding or allocating positions.
	if (aes_seq.end != 0 && stored != aes_seq.end) {
		settings_t *st = settings_begin();
		st->aes_mi_res = aes_seq.end;
		settings_end(now_ms);
		return keys;
	}
	if (ch->kind != CODEPLUG_KIND_DMR_AES)
		return keys;
	if (aes_seq.next == 0) {
		if (channel_key_ref == 0)
			return keys;
		hal_chip_t chip;
		memset(&chip, 0, sizeof(chip));
		if (board.system == NULL || board.system->chip == NULL || !board.system->chip(&chip))
			memset(chip.uid, 0, sizeof(chip.uid));
		aes_seq.next = dmrAesSeqSeed(channel_keys.keys[0].key, chip.uid, own_id, now_ms);	// the TX key
	}
	uint32_t r = dmrAesSeqReserve(&aes_seq);
	if (r != 0) {
		settings_t *st = settings_begin();
		st->aes_mi_res = r;
		settings_end(now_ms);
	}
	return keys;
}
#endif
