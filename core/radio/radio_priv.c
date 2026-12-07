// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Per-channel DMR voice privacy (docs/spec/channel-modes.md 4, kinds 6/7): pick the key a channel names from its type 6
// system. Globbed with core/radio; empty when the feature is off.
#include "config.h"
#if CONFIG_DMR_CHAN_PRIVACY
#include "radio/radio_priv.h"
#include <string.h>
#include "codeplug/codeplug_records.h"

// The last lookup and what it found. A lookup reads and checks the codeplug's whole key area in flash; the data layer
// asks every radio tick (data_tick), which kept the radio task busy most of the time on a kind 6/7 channel and let a
// call starve the idle task into the watchdog
static struct {
	bool valid, ok;
	uint8_t system, alg;
	uint16_t id;
	dmrPrivacyKey_t key;
} last;

static bool lookup(const channel_t *ch, dmrPrivacyKey_t *key)
{
	dmrPrivacyType_t type = (dmrPrivacyType_t)ch->priv_alg;
	memset(key, 0, sizeof *key);
	key->type = type;
	if (dmrPrivacyKeyIsWide(type)) {
		// Hytera BP: the traffic key's octets as they are (5, 16 or 32), first octet first
		int n = codeplug_traffic_key(ch->system, ch->priv_alg, ch->priv_id, key->wide, sizeof key->wide);
		key->wide_len = n > 0 ? (uint8_t)n : 0;
	} else {
		// The key is the two little-endian octets of the traffic key the channel names in its system
		uint8_t v[2];
		if (codeplug_traffic_key(ch->system, ch->priv_alg, ch->priv_id, v, sizeof v) != (int)sizeof v) {
			return false;	// not provisioned: the channel runs clear, PTT is not inhibited
		}
		key->key = (uint16_t)(v[0] | (v[1] << 8));
	}
	if (!dmrPrivacyKeyOk(key)) {
		memset(key, 0, sizeof *key);	// no part of a refused key left in the caller's copy
		return false;
	}
	return true;
}

static bool resolve(const channel_t *ch, dmrPrivacyKey_t *key, bool fresh)
{
	// Only a kind 6/7 channel that has chosen a scheme (priv_alg 1 Motorola, 2 Anytone, 3 Kenwood, 4 Hytera)
	if (!radio_priv_channel(ch) || ch->priv_alg == 0) {
		return false;
	}
	if (fresh || !last.valid || last.system != ch->system || last.alg != ch->priv_alg || last.id != ch->priv_id) {
		last.ok = lookup(ch, &last.key);
		last.system = ch->system;
		last.alg = ch->priv_alg;
		last.id = ch->priv_id;
		last.valid = true;
	}
	if (last.ok) {
		*key = last.key;
	}
	return last.ok;
}

bool radio_priv_configure(const channel_t *ch, dmrPrivacyKey_t *key)
{
	return resolve(ch, key, true);
}

bool radio_priv_configured(const channel_t *ch, dmrPrivacyKey_t *key)
{
	return resolve(ch, key, false);
}
#endif
