// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's board hooks. 220 MHz transmit (CONFIG_TX_220, docs/spec/tx-220.md): a board that can puts 220-225 MHz in
// its band table as a transmit band while Settings > Advanced > TX 220 MHz is on, and keeps it out otherwise
#ifndef BOARD_FORK_H
#define BOARD_FORK_H

#include <stdbool.h>
#include <stdint.h>

#ifndef CONFIG_TX_220
#define CONFIG_TX_220	0
#endif

#define TX220_LO_HZ	220000000u
#define TX220_HI_HZ	225000000u

// The board has the 220 MHz transmit band (false: the setting is hidden)
bool board_tx220_have(void);
// The band in the table (on) or not; the radio core reloads its channels after (radio_req_reload)
void board_tx220_set(bool on);

static inline bool tx220_in(uint32_t hz)
{
	return CONFIG_TX_220 && hz >= TX220_LO_HZ && hz <= TX220_HI_HZ;
}

#endif
