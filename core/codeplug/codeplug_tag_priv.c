// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Per-channel DMR privacy tags (docs/spec/channel-modes.md 4, kinds 6/7): decode and encode the channel's traffic-key
// selection. Part of codeplug_tag.c, which #includes this file after its own statics, so it shares rd16/wr16,
// rewrite_checked and codeplug_tag_write; compiled on its own (the build compiles every .c here) it is empty.
// codeplug_tag.c's hooks: codeplug_tag_apply_priv (in codeplug_tag_apply), codeplug_tag_priv_after_write (in
// codeplug_tag_after_write).
#ifdef CODEPLUG_TAG_PRIV_PART

#include "dmr/dmrPrivacy.h"

// A kind 6/7 tag into the channel's cached selection: priv_alg is the scheme (dmrPrivacyType_t 1-4) or 0 for no
// key, priv_id the key ID. The block is the parameter block after the tag header (channel-modes.md 4)
static void codeplug_tag_apply_priv(uint16_t number, channel_t *ch, const codeplug_tag_t *t)
{
	ch->priv_id = 0;
	ch->priv_alg = 0;
	if (t->kind == CODEPLUG_KIND_DMR_KW_SCR) {
		uint8_t block[CODEPLUG_TAG_HEAD_MAX + 2];
		if (codeplug_tag_params(number, ch, block, 2) >= 2) {
			ch->priv_id = rd16(block);
			ch->priv_alg = DMR_PRIVACY_KENWOOD_SCR;
		}
	} else if (t->kind == CODEPLUG_KIND_DMR_BASIC_PRIVACY) {
		uint8_t block[CODEPLUG_TAG_HEAD_MAX + 3];
		int n = codeplug_tag_params(number, ch, block, 3);
		if (n >= 3 && (block[2] == DMR_PRIVACY_MOTOROLA_BP || block[2] == DMR_PRIVACY_ANYTONE_BP ||
			       block[2] == DMR_PRIVACY_HYTERA_BP)) {
			ch->priv_id = rd16(block);
			ch->priv_alg = block[2];
		}
	}
}

// The channel's selection into its kind 6/7 tag (after the record is written). Returns false for another kind (the
// generic path handles it); otherwise *ok is the write result. A kind 6/7 channel always keeps its tag, with a key
// or without one (an empty block), so the whole value is rewritten: this truncates a block when a key is dropped and
// never carries a fallback (these kinds use none)
static bool codeplug_tag_priv_after_write(uint16_t number, const channel_t *ch, uint8_t action,
					  const codeplug_tag_t *t, bool *ok)
{
	uint8_t params[3];
	uint16_t len;
	(void)action;
	(void)t;
	if (ch->kind == CODEPLUG_KIND_DMR_KW_SCR) {
		len = ch->priv_alg == DMR_PRIVACY_KENWOOD_SCR ? 2u : 0u;
		if (len != 0)
			wr16(params, ch->priv_id);
	} else if (ch->kind == CODEPLUG_KIND_DMR_BASIC_PRIVACY) {
		bool keyed = ch->priv_alg == DMR_PRIVACY_MOTOROLA_BP || ch->priv_alg == DMR_PRIVACY_ANYTONE_BP ||
			     ch->priv_alg == DMR_PRIVACY_HYTERA_BP;
		len = keyed ? 3u : 0u;
		if (keyed) {
			wr16(params, ch->priv_id);
			params[2] = ch->priv_alg;
		}
	} else {
		return false;
	}
	codeplug_tag_t tag = { .kind = ch->kind, .system = ch->system, .flags = ch->rx_only ? 0u : CODEPLUG_TAG_TX };
	*ok = codeplug_tag_write(number, ch->name, &tag, params, len);
	return true;
}

#endif
