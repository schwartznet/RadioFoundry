// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// OTAR key management messages: see otar_msg.h
#include <string.h>
#include "otar/otar_msg.h"
#include "support/hkdf.h"

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void header(uint8_t *out, uint8_t type, const otar_msg_t *m)
{
	out[0] = 'O';
	out[1] = OTAR_VERSION;
	out[2] = type;
	out[3] = (uint8_t)(m->net_id >> 8);
	out[4] = (uint8_t)m->net_id;
	put32(&out[5], m->msgnum);
	out[9] = m->rank;
}

// CMAC over src (3) | dst (3) | msg[0 .. n-1], truncated. Never inlined: in otar_open its buffer and the CMAC's stayed
// on the stack under crypt_body's HKDF, 344 B more on the UI task (MD-380 2026-12-05: 224 B over)
static __attribute__((noinline)) void mac(const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const uint8_t *msg, int n, uint8_t out[OTAR_MAC])
{
	uint8_t buf[6 + OTAR_MSG_MAX], tag[OTAR_CMAC_LEN];
	buf[0] = (uint8_t)(a->src >> 16);
	buf[1] = (uint8_t)(a->src >> 8);
	buf[2] = (uint8_t)a->src;
	buf[3] = (uint8_t)(a->dst >> 16);
	buf[4] = (uint8_t)(a->dst >> 8);
	buf[5] = (uint8_t)a->dst;
	memcpy(&buf[6], msg, (size_t)n);
	otar_cmac(k_mac, buf, (size_t)(6 + n), tag);
	memcpy(out, tag, OTAR_MAC);
	crypto_wipe(buf, sizeof buf);
	crypto_wipe(tag, sizeof tag);
}

// The body's encryption key: HKDF-Expand with the message's MAC key as the PRK (RFC 5869 2.3; it is 32 uniform octets)
static __attribute__((noinline)) void enc_key(const uint8_t k_mac[OTAR_KEY_LEN], uint8_t k_enc[OTAR_KEY_LEN])
{
	(void)hkdf_expand(k_mac, OTAR_ENC_LABEL, sizeof OTAR_ENC_LABEL - 1u, k_enc, OTAR_KEY_LEN);
}

// AES-256-CTR (NIST SP 800-38A 6.5) over n octets of body, in place (otar.md 7): the counter block is the sender's and
// receiver's DMR IDs (3 + 3), the type, the message number (4) and the rank from the header hdr, then a 32-bit block
// counter from 0. A sender's message numbers never repeat (otar.md 7.6), so no counter block does under one key
static __attribute__((noinline)) void crypt_body(const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN],
						 const uint8_t *hdr, uint8_t *body, int n)
{
	static aes256_ctx_t ctx;	// off the stack (one caller at a time: the UI task's OTAR engine, docs/spec/otar.md 4)
	uint8_t k[OTAR_KEY_LEN], ctr[16], ks[16];
	enc_key(k_mac, k);
	aes256Init(&ctx, k);
	crypto_wipe(k, sizeof k);
	ctr[0] = (uint8_t)(a->src >> 16);
	ctr[1] = (uint8_t)(a->src >> 8);
	ctr[2] = (uint8_t)a->src;
	ctr[3] = (uint8_t)(a->dst >> 16);
	ctr[4] = (uint8_t)(a->dst >> 8);
	ctr[5] = (uint8_t)a->dst;
	ctr[6] = hdr[2];
	memcpy(&ctr[7], &hdr[5], 5);	// message number, rank
	for (int i = 0; i < n; i += 16) {
		put32(&ctr[12], (uint32_t)(i / 16));
		aes256Encrypt(&ctx, ctr, ks);
		for (int j = 0; j < 16 && i + j < n; j++)
			body[i + j] ^= ks[j];
	}
	crypto_wipe(&ctx, sizeof ctx);
	crypto_wipe(ks, sizeof ks);
}

void otar_body_crypt(const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const uint8_t *hdr, uint8_t *body,
		     int n)
{
	crypt_body(a, k_mac, hdr, body, n);
}

// Encrypt then MAC: the body encrypted, then the MAC over the header and the encrypted body
static int seal(uint8_t *out, int n, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN])
{
	crypt_body(a, k_mac, out, &out[OTAR_HDR], n - (int)OTAR_HDR);
	mac(a, k_mac, out, n, &out[n]);
	return n + (int)OTAR_MAC;
}

int otar_rekey_build(uint8_t *out, const otar_addr_t *a, const uint8_t ukek[OTAR_KEY_LEN],
		     const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_REKEY, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->keyset);
	p[4] = m->ckr;
	p[5] = m->kid;
	put32(&p[6], m->changeover);
	p[10] = m->flags;
	if (!otar_kw_wrap(ukek, m->tek, OTAR_KEY_LEN, &p[11]))
		return 0;
	return seal(out, (int)(OTAR_REKEY_LEN - OTAR_MAC), a, k_mac);
}

int otar_ack_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_ACK, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->keyset);
	p[4] = m->ckr;
	p[5] = m->result;
	memcpy(&p[6], m->kcv, 3);
	put32(&p[9], m->echo);
	return seal(out, (int)(OTAR_ACK_LEN - OTAR_MAC), a, k_mac);
}

int otar_hello_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_HELLO, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->keyset);
	put32(&p[4], m->next_keyset);
	if ((m->flags & (OTAR_HELLO_NEXT | OTAR_HELLO_KCV)) == OTAR_HELLO_KCV) {
		p[4] = 0;
		memcpy(&p[5], m->kcv, 3);
	}
	p[8] = m->flags;
	return seal(out, (int)(OTAR_HELLO_LEN - OTAR_MAC), a, k_mac);
}

// CHANGEOVER and WITHDRAW: a keyset and its key ID
static int ks_kid_build(uint8_t type, uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN],
			const otar_msg_t *m)
{
	header(out, type, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->keyset);
	p[4] = m->kid;
	return seal(out, (int)(OTAR_CHANGEOVER_LEN - OTAR_MAC), a, k_mac);
}

int otar_changeover_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return ks_kid_build(OTAR_CHANGEOVER, out, a, k_mac, m);
}

int otar_withdraw_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return ks_kid_build(OTAR_WITHDRAW, out, a, k_mac, m);
}

int otar_roster_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_ROSTER, m);
	memcpy(&out[OTAR_HDR], m->rec, OTAR_ROSTER_REC);
	if (!m->has_name)
		return seal(out, (int)(OTAR_ROSTER_LEN - OTAR_MAC), a, k_mac);
	// The entry's name after it (otar.md 45), zero-padded: all zeros, named back to its DMR ID
	size_t n = 0;
	while (n < OTAR_NAME_LEN && m->name[n] != 0)
		n++;
	memset(&out[OTAR_HDR + OTAR_ROSTER_REC], 0, OTAR_NAME_LEN);
	memcpy(&out[OTAR_HDR + OTAR_ROSTER_REC], m->name, n);
	return seal(out, (int)(OTAR_ROSTER_N_LEN - OTAR_MAC), a, k_mac);
}

static int wipe_build(uint8_t type, uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN],
		      const otar_msg_t *m)
{
	header(out, type, m);
	out[OTAR_HDR] = (uint8_t)(m->target >> 16);
	out[OTAR_HDR + 1] = (uint8_t)(m->target >> 8);
	out[OTAR_HDR + 2] = (uint8_t)m->target;
	return seal(out, (int)(OTAR_ZEROIZE_LEN - OTAR_MAC), a, k_mac);
}

int otar_zeroize_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return wipe_build(OTAR_ZEROIZE, out, a, k_mac, m);
}

int otar_wipe_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return wipe_build(OTAR_WIPE, out, a, k_mac, m);
}

int otar_kill_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return wipe_build(OTAR_KILL, out, a, k_mac, m);
}

int otar_silence_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_SILENCE, m);
	out[OTAR_HDR] = m->on > OTAR_SIL_STUN ? 1u : m->on;
	return seal(out, (int)(OTAR_SILENCE_LEN - OTAR_MAC), a, k_mac);
}

int otar_consent_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_CONSENT, m);
	out[OTAR_HDR] = m->on;
	out[OTAR_HDR + 1] = (uint8_t)(m->target >> 16);
	out[OTAR_HDR + 2] = (uint8_t)(m->target >> 8);
	out[OTAR_HDR + 3] = (uint8_t)m->target;
	return seal(out, (int)(OTAR_CONSENT_LEN - OTAR_MAC), a, k_mac);
}

int otar_inventory_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_INVENTORY, m);
	return seal(out, (int)OTAR_HDR, a, k_mac);
}

int otar_time_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_TIME, m);
	put32(&out[OTAR_HDR], m->time_s);
	out[OTAR_HDR + 4u] = m->flags;
	return seal(out, (int)(OTAR_TIME_LEN - OTAR_MAC), a, k_mac);
}

int otar_locate_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_LOCATE, m);
	return seal(out, (int)OTAR_HDR, a, k_mac);
}

int otar_track_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_TRACK, m);
	out[OTAR_HDR] = m->on;
	return seal(out, (int)(OTAR_TRACK_LEN - OTAR_MAC), a, k_mac);
}

int otar_fence_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_FENCE, m);
	put32(&out[OTAR_HDR], (uint32_t)m->lat);
	put32(&out[OTAR_HDR + 4], (uint32_t)m->lon);
	out[OTAR_HDR + 8] = (uint8_t)(m->keyset >> 8);
	out[OTAR_HDR + 9] = (uint8_t)m->keyset;
	out[OTAR_HDR + 10] = m->on;
	return seal(out, (int)(OTAR_FENCE_LEN - OTAR_MAC), a, k_mac);
}

int otar_emergency_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_EMERGENCY, m);
	out[OTAR_HDR] = m->on;
	put32(&out[OTAR_HDR + 1], (uint32_t)m->lat);
	put32(&out[OTAR_HDR + 5], (uint32_t)m->lon);
	return seal(out, (int)(OTAR_EMERGENCY_LEN - OTAR_MAC), a, k_mac);
}

int otar_listen_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_LISTEN, m);
	out[OTAR_HDR] = m->on;
	return seal(out, (int)(OTAR_LISTEN_LEN - OTAR_MAC), a, k_mac);
}

int otar_keypair_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_KEYPAIR, m);
	memcpy(&out[OTAR_HDR], m->rec, 32);
	return seal(out, (int)(OTAR_KEYPAIR_LEN - OTAR_MAC), a, k_mac);
}

int otar_sayhello_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_SAYHELLO, m);
	return seal(out, (int)OTAR_HDR, a, k_mac);
}

int otar_left_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_LEFT, m);
	return seal(out, (int)OTAR_HDR, a, k_mac);
}

int otar_position_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_POSITION, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->echo);
	p[4] = m->result;
	put32(&p[5], (uint32_t)m->lat);
	put32(&p[9], (uint32_t)m->lon);
	p[13] = (uint8_t)((uint16_t)m->alt_m >> 8);
	p[14] = (uint8_t)m->alt_m;
	p[15] = (uint8_t)(m->age_s >> 8);
	p[16] = (uint8_t)m->age_s;
	return seal(out, (int)(OTAR_POSITION_LEN - OTAR_MAC), a, k_mac);
}

int otar_status_q_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_STATUS_Q, m);
	return seal(out, (int)OTAR_HDR, a, k_mac);
}

int otar_status_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_STATUS, m);
	put32(&out[OTAR_HDR], m->echo);
	memcpy(&out[OTAR_HDR + 4u], m->stat, OTAR_STAT_BODY);
	return seal(out, (int)(OTAR_STATUS_LEN - OTAR_MAC), a, k_mac);
}

// STATUS's body after the echo (otar.md 57.1)
void otar_status_pack(const otar_status_t *s, uint8_t out[OTAR_STAT_BODY])
{
	out[0] = s->flags;
	out[1] = (uint8_t)(s->bat_mv >> 8);
	out[2] = (uint8_t)s->bat_mv;
	out[3] = s->bat_pct;
	out[4] = (uint8_t)s->trend_10mv;
	put32(&out[5], s->ptt_s);
	put32(&out[9], s->rx_s);
	out[13] = (uint8_t)s->rssi_dbm;
	put32(&out[14], s->up_s);
	put32(&out[18], s->build);
	put32(&out[22], s->keyset);
	out[26] = s->kid;
	out[27] = (uint8_t)((s->clock_src & 0x0Fu) | (s->pos_src << 4));
	out[28] = (uint8_t)(s->fix_age_s >> 8);
	out[29] = (uint8_t)s->fix_age_s;
}

bool otar_status_unpack(const uint8_t in[OTAR_STAT_BODY], otar_status_t *s)
{
	s->flags = in[0];
	s->bat_mv = (uint16_t)((in[1] << 8) | in[2]);
	s->bat_pct = in[3];
	s->trend_10mv = (int8_t)in[4];
	s->ptt_s = get32(&in[5]);
	s->rx_s = get32(&in[9]);
	s->rssi_dbm = (int8_t)in[13];
	s->up_s = get32(&in[14]);
	s->build = get32(&in[18]);
	s->keyset = get32(&in[22]);
	s->kid = in[26];
	s->clock_src = in[27] & 0x0Fu;
	s->pos_src = in[27] >> 4;
	s->fix_age_s = (uint16_t)((in[28] << 8) | in[29]);
	return s->bat_pct <= 100u || s->bat_pct == OTAR_STS_PCT_NONE;
}

uint32_t otar_build_id(bool *dirty)
{
#ifdef RFOUNDRY_GIT_ID
	*dirty = RFOUNDRY_GIT_DIRTY;
	return RFOUNDRY_GIT_ID;
#else
	*dirty = false;
	return 0;
#endif
}

static int chan_build(uint8_t type, uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN],
		      const otar_msg_t *m)
{
	header(out, type, m);
	uint8_t *p = &out[OTAR_HDR];
	put32(p, m->chan.rx_hz);
	put32(&p[4], m->chan.tx_hz);
	p[8] = m->chan.cc_ts;
	memcpy(&p[9], m->chan.name, OTAR_CHAN_NAME);
	p[25] = m->sched;
	p[26] = (uint8_t)(m->sched_at >> 16);
	p[27] = (uint8_t)(m->sched_at >> 8);
	p[28] = (uint8_t)m->sched_at;
	return seal(out, (int)(OTAR_NETCHAN_LEN - OTAR_MAC), a, k_mac);
}

int otar_netchan_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return chan_build(OTAR_NETCHAN, out, a, k_mac, m);
}

int otar_move_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	return chan_build(OTAR_MOVE, out, a, k_mac, m);
}

int otar_policy_build(uint8_t *out, const otar_addr_t *a, const uint8_t k_mac[OTAR_KEY_LEN], const otar_msg_t *m)
{
	header(out, OTAR_POLICY, m);
	uint8_t *p = &out[OTAR_HDR];
	p[0] = (uint8_t)(m->flags & OTAR_POL_FLAGS);
	p[1] = (uint8_t)(m->pol.co_min >> 8);
	p[2] = (uint8_t)m->pol.co_min;
	p[3] = m->pol.xp;
	if (!m->has_pin)
		return seal(out, (int)(OTAR_POLICY_LEN - OTAR_MAC), a, k_mac);
	memcpy(&p[4], m->pol.salt, OTAR_PIN_SALT_LEN);
	memcpy(&p[4 + OTAR_PIN_SALT_LEN], m->pol.hash, OTAR_PIN_HASH_LEN);
	return seal(out, (int)(OTAR_POLICY_PIN_LEN - OTAR_MAC), a, k_mac);
}

static int len_of(uint8_t type)
{
	switch (type) {
	case OTAR_REKEY: return (int)OTAR_REKEY_LEN;
	case OTAR_ACK: return (int)OTAR_ACK_LEN;
	case OTAR_HELLO: return (int)OTAR_HELLO_LEN;
	case OTAR_CHANGEOVER: return (int)OTAR_CHANGEOVER_LEN;
	case OTAR_ROSTER: return (int)OTAR_ROSTER_LEN;
	case OTAR_ZEROIZE: return (int)OTAR_ZEROIZE_LEN;
	case OTAR_INVENTORY: return (int)OTAR_INVENTORY_LEN;
	case OTAR_TIME: return (int)OTAR_TIME_LEN;
	case OTAR_LOCATE: return (int)OTAR_LOCATE_LEN;
	case OTAR_SAYHELLO: return (int)OTAR_SAYHELLO_LEN;
	case OTAR_LEFT: return (int)OTAR_LEFT_LEN;
	case OTAR_POSITION: return (int)OTAR_POSITION_LEN;
	case OTAR_NETCHAN: return (int)OTAR_NETCHAN_LEN;
	case OTAR_MOVE: return (int)OTAR_MOVE_LEN;
	case OTAR_WITHDRAW: return (int)OTAR_WITHDRAW_LEN;
	case OTAR_SILENCE: return (int)OTAR_SILENCE_LEN;
	case OTAR_CONSENT: return (int)OTAR_CONSENT_LEN;
	case OTAR_TRACK: return (int)OTAR_TRACK_LEN;
	case OTAR_FENCE: return (int)OTAR_FENCE_LEN;
	case OTAR_EMERGENCY: return (int)OTAR_EMERGENCY_LEN;
	case OTAR_LISTEN: return (int)OTAR_LISTEN_LEN;
	case OTAR_KEYPAIR: return (int)OTAR_KEYPAIR_LEN;
	case OTAR_WIPE: return (int)OTAR_WIPE_LEN;
	case OTAR_KILL: return (int)OTAR_KILL_LEN;
	case OTAR_POLICY: return (int)OTAR_POLICY_LEN;
	case OTAR_STATUS_Q: return (int)OTAR_STATUS_Q_LEN;
	case OTAR_STATUS: return (int)OTAR_STATUS_LEN;
	default: return -1;
	}
}

// NETCHAN and MOVE also in an older net control's length, without the schedule (otar.md 44); TIME without its flags
// (47); ROSTER also with the entry's name (45); POLICY also with the PIN (58.4)
static bool len_ok(uint8_t type, int len)
{
	return len == len_of(type) || ((type == OTAR_NETCHAN || type == OTAR_MOVE) && len == (int)OTAR_NETCHAN_V1_LEN) ||
	       (type == OTAR_TIME && len == (int)OTAR_TIME_V1_LEN) ||
	       (type == OTAR_ROSTER && len == (int)OTAR_ROSTER_N_LEN) ||
	       (type == OTAR_POLICY && len == (int)OTAR_POLICY_PIN_LEN);
}

bool otar_peek(const uint8_t *msg, int len, otar_msg_t *m)
{
	memset(m, 0, sizeof *m);
	if (msg == NULL || len < (int)OTAR_HDR || msg[0] != 'O' || msg[1] != OTAR_VERSION || !len_ok(msg[2], len))
		return false;
	m->type = msg[2];
	m->net_id = (uint16_t)((msg[3] << 8) | msg[4]);
	m->msgnum = get32(&msg[5]);
	m->rank = msg[9];
	return m->net_id != 0 && m->rank <= 4u;
}

// Never inlined: the REKEY's key unwrap (an AES key schedule) would sit in otar_open's frame under crypt_body
static __attribute__((noinline)) bool parse(otar_msg_t *m, const uint8_t *p, const uint8_t *ukek);

bool otar_open(const uint8_t *msg, int len, const otar_addr_t *a, const uint8_t *ukek,
	       const uint8_t k_mac[OTAR_KEY_LEN], otar_msg_t *m)
{
	if (!otar_peek(msg, len, m))
		return false;
	uint8_t want[OTAR_MAC];
	mac(a, k_mac, msg, len - (int)OTAR_MAC, want);
	bool ok = crypto_equal(want, &msg[len - (int)OTAR_MAC], OTAR_MAC);
	crypto_wipe(want, sizeof want);
	if (!ok)
		return false;
	// The MAC checked: the body decrypted into a copy (msg stays as it came)
	uint8_t p[OTAR_MSG_MAX - OTAR_HDR - OTAR_MAC];
	int bn = len - (int)OTAR_HDR - (int)OTAR_MAC;
	memcpy(p, &msg[OTAR_HDR], (size_t)bn);
	crypt_body(a, k_mac, msg, p, bn);
	ok = parse(m, p, ukek);
	if (ok && (m->type == OTAR_NETCHAN || m->type == OTAR_MOVE) && len == (int)OTAR_NETCHAN_LEN) {
		// The schedule (44): none is all zeros; a schedule (a count, bit 7 hours) names when its next rekey is due
		m->sched = p[25];
		m->sched_at = ((uint32_t)p[26] << 16) | ((uint32_t)p[27] << 8) | p[28];
		ok = m->sched == 0 ? m->sched_at == 0 : (m->sched & 0x7Fu) != 0 && m->sched_at != 0;
		m->has_sched = ok;
	}
	if (ok && m->type == OTAR_POLICY && len == (int)OTAR_POLICY_PIN_LEN) {
		memcpy(m->pol.salt, &p[4], OTAR_PIN_SALT_LEN);
		memcpy(m->pol.hash, &p[4 + OTAR_PIN_SALT_LEN], OTAR_PIN_HASH_LEN);
		m->has_pin = true;
	}
	if (ok && m->type == OTAR_TIME && len == (int)OTAR_TIME_LEN)
		m->flags = p[4];	// bits it doesn't know are left for later builds: only OTAR_TIME_GPS is read
	if (ok && m->type == OTAR_ROSTER && len == (int)OTAR_ROSTER_N_LEN) {
		// The name (45): letters, digits and spaces, then zeros; none at all is named back to the DMR ID
		const uint8_t *q = &p[OTAR_ROSTER_REC];
		for (unsigned i = 0, end = 0; i < OTAR_NAME_LEN && ok; i++) {
			if (q[i] == 0)
				end = 1;
			else if (end || !otar_name_char(q[i]))
				ok = false;
		}
		memcpy(m->name, q, OTAR_NAME_LEN);
		m->name[OTAR_NAME_LEN] = 0;
		m->has_name = ok;
	}
	crypto_wipe(p, sizeof p);
	if (!ok)
		crypto_wipe(m->tek, sizeof m->tek);
	return ok;
}

static bool parse(otar_msg_t *m, const uint8_t *p, const uint8_t *ukek)
{
	switch (m->type) {
	case OTAR_REKEY:
		m->keyset = get32(p);
		m->ckr = p[4];
		m->kid = p[5];
		m->changeover = get32(&p[6]);
		m->flags = p[10];
		return ukek != NULL && otar_kw_unwrap(ukek, &p[11], 40, m->tek) && m->ckr >= 1 && m->ckr <= 4;
	case OTAR_ACK:
		m->keyset = get32(p);
		m->ckr = p[4];
		m->result = p[5];
		memcpy(m->kcv, &p[6], 3);
		m->echo = get32(&p[9]);
		return true;
	case OTAR_HELLO:
		m->keyset = get32(p);
		m->next_keyset = get32(&p[4]);
		m->flags = p[8];
		// The active key's check value in the place of a next keyset's number (OTAR_HELLO_KCV); with NEXT it is a
		// number and the flag counts for nothing
		if ((m->flags & (OTAR_HELLO_NEXT | OTAR_HELLO_KCV)) == OTAR_HELLO_KCV) {
			memcpy(m->kcv, &p[5], 3);
			m->next_keyset = 0;
		} else {
			m->flags &= (uint8_t)~OTAR_HELLO_KCV;
		}
		return true;
	case OTAR_CHANGEOVER:
	case OTAR_WITHDRAW:
		m->keyset = get32(p);
		m->kid = p[4];
		return true;
	case OTAR_ROSTER:
		memcpy(m->rec, p, OTAR_ROSTER_REC);
		return true;
	case OTAR_ZEROIZE:
	case OTAR_WIPE:
	case OTAR_KILL:
		m->target = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
		return true;
	case OTAR_SILENCE:
		m->on = p[0];
		return p[0] <= OTAR_SIL_STUN;	// 2: stun (otar.md 52)
	case OTAR_TRACK:
		m->on = p[0];
		return p[0] <= 60u;
	case OTAR_KEYPAIR:
		memcpy(m->rec, p, 32);
		return true;
	case OTAR_LISTEN:
		m->on = p[0];
		return p[0] >= 1u && p[0] <= 60u;
	case OTAR_EMERGENCY:
		m->on = p[0];
		m->lat = (int32_t)get32(&p[1]);
		m->lon = (int32_t)get32(&p[5]);
		return (p[0] & ~(OTAR_EM_SILENT | OTAR_EM_CANCEL | OTAR_EM_FIX)) == 0;
	case OTAR_FENCE:
		m->lat = (int32_t)get32(p);
		m->lon = (int32_t)get32(&p[4]);
		m->keyset = (uint32_t)((p[8] << 8) | p[9]);
		m->on = p[10];
		return p[10] <= 1u;
	case OTAR_CONSENT:
		m->on = p[0];
		m->target = ((uint32_t)p[0 + 1] << 16) | ((uint32_t)p[2] << 8) | p[3];
		return p[0] != OTAR_TP_NONE && p[0] < OTAR_TP_ACTIONS;
	case OTAR_INVENTORY:
		return true;
	case OTAR_TIME:
		m->time_s = get32(p);
		return true;
	case OTAR_LOCATE:
	case OTAR_SAYHELLO:
	case OTAR_LEFT:
	case OTAR_STATUS_Q:
		return true;
	case OTAR_STATUS: {
		m->echo = get32(p);
		memcpy(m->stat, &p[4], OTAR_STAT_BODY);
		otar_status_t s;
		return otar_status_unpack(m->stat, &s);
	}
	case OTAR_POSITION:
		m->echo = get32(p);
		m->result = p[4];
		m->lat = (int32_t)get32(&p[5]);
		m->lon = (int32_t)get32(&p[9]);
		m->alt_m = (int16_t)(uint16_t)((p[13] << 8) | p[14]);
		m->age_s = (uint16_t)((p[15] << 8) | p[16]);
		// A known result, and a position on the globe (another result carries none)
		if (m->result > OTAR_POS_OUTSIDE)
			return false;
		return (m->result != OTAR_POS_OK && m->result != OTAR_POS_OUTSIDE) ||
		       (m->lat >= -900000000 && m->lat <= 900000000 && m->lon >= -1800000000 && m->lon <= 1800000000);
	case OTAR_POLICY:
		// The flags it knows; a later build's others are left unread (58.4)
		m->flags = (uint8_t)(p[0] & OTAR_POL_FLAGS);
		m->pol.co_min = (uint16_t)((p[1] << 8) | p[2]);
		m->pol.xp = p[3];
		return true;
	case OTAR_NETCHAN:
	case OTAR_MOVE:
		m->chan.rx_hz = get32(p);
		m->chan.tx_hz = get32(&p[4]);
		m->chan.cc_ts = p[8];
		memcpy(m->chan.name, &p[9], OTAR_CHAN_NAME);
		// A color code and a timeslot, nothing else in that octet; none (rx 0) is all zeros. A name: no control
		// characters, then zeros
		if ((m->chan.cc_ts & (uint8_t)~(0x0Fu | OTAR_CHAN_TS2)) != 0 || (m->chan.rx_hz == 0 && (m->chan.tx_hz | m->chan.cc_ts) != 0))
			return false;
		if (m->type == OTAR_MOVE && m->chan.rx_hz == 0)
			return false;	// a move goes somewhere
		for (unsigned i = 0, end = 0; i < OTAR_CHAN_NAME; i++) {
			uint8_t c = (uint8_t)m->chan.name[i];
			if (c == 0)
				end = 1;
			else if (end || c < 0x20u || c == 0x7Fu)
				return false;
		}
		return true;
	default:
		return false;
	}
}

void otar_group_mac_key(const uint8_t tek[OTAR_KEY_LEN], const char *label, uint8_t k_mac[OTAR_KEY_LEN])
{
	uint8_t prk[SHA256_LEN];
	hkdf_extract((const uint8_t *)"RFOTAR1 group", 13, tek, OTAR_KEY_LEN, prk);
	(void)hkdf_expand(prk, label, strlen(label), k_mac, OTAR_KEY_LEN);
	crypto_wipe(prk, sizeof prk);
}
