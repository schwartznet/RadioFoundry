// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Per-channel DMR voice privacy in the radio task (docs/spec/channel-modes.md 4, kinds 6/7): resolve the channel's
// chosen scheme and key from its type 6 system's traffic keys, for the voice and data privacy hooks. The schemes
// themselves are in core/dmr/dmrPrivacy.c; this only picks the key the channel names.
#ifndef RFOUNDRY_RADIO_PRIV_H
#define RFOUNDRY_RADIO_PRIV_H

#include "config.h"
#if CONFIG_DMR_CHAN_PRIVACY
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_modes.h"
#include "dmr/dmrPrivacy.h"

// A channel of kind 6 (Kenwood scrambler) or kind 7 (Basic Privacy) that has chosen a key: fill *key from the channel's
// scheme and the traffic key it names, and return true. False when the channel is another kind, has no key chosen, or
// the key isn't provisioned or valid (the channel then runs clear, never inhibited). key->type/key are untouched on
// false
bool radio_priv_configure(const channel_t *ch, dmrPrivacyKey_t *key);
// The same answer as the last radio_priv_configure for this channel's system, scheme and key, without reading the
// codeplug: for what asks every tick (the data layer). The voice setup's radio_priv_configure reads the key afresh, so
// the data key follows the voice key; another channel's key, or none asked yet, is read once
bool radio_priv_configured(const channel_t *ch, dmrPrivacyKey_t *key);
// Whether this channel defines its own privacy (kind 6/7): such a channel never takes the radio-wide setting
static inline bool radio_priv_channel(const channel_t *ch)
{
	return ch->kind == CODEPLUG_KIND_DMR_KW_SCR || ch->kind == CODEPLUG_KIND_DMR_BASIC_PRIVACY;
}
#endif

#endif
