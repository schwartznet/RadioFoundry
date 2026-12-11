// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's keys of the codeplug settings area (docs/spec/fork-codeplug-keys.md): a block of their own, 0x7E00-0x7EFF,
// far from upstream's numbers (0x0001 up, families 0x0100-0x1DFF) and below the development range. 0x7E00-0x7E67 are
// the fork's own records (member and key names, the net's records, options: fork-codeplug-keys.md 3); the settings
// keys start at 0x7E68. Included at the end of codeplug_kv.h, not on its own
#ifndef RFOUNDRY_CODEPLUG_KV_FORK_H
#define RFOUNDRY_CODEPLUG_KV_FORK_H

#define CODEPLUG_KEY_SCAN_DWELL		0x7E68u	// u16: the scan's listen time per channel with nothing heard, ms (50-1000)
#define CODEPLUG_KEY_SCAN_DELAY		0x7E69u	// u16: the scan's wait after a signal ends before it moves on, ms (0-10000)

#endif
