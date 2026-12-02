// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's board hooks. TX past bands (CONFIG_TX_EXT, docs/spec/tx-ext.md): a board that can puts the ranges below in
// its band table as transmit bands while Settings > Advanced > TX past bands is on, and keeps them out otherwise
#ifndef BOARD_FORK_H
#define BOARD_FORK_H

#include <stdbool.h>
#include <stdint.h>

#ifndef CONFIG_TX_EXT
#define CONFIG_TX_EXT	0
#endif

// The ranges, both ends in. Never the broadcast band (65-108 MHz, the broadcast receiver's) nor the air band (108-137
// MHz: aircraft listen in AM and this radio transmits FM only, so a carrier there blocks the frequency and carries no
// usable call; refused as before, TXDENY_AM): everything else the DM-32's FD6818 tunes, 16 MHz to the codeplug's 1 GHz
// limit. The rated bands are 136-174 and 400-480 MHz
#define TX_EXT_ROWS	3
#define TX_EXT_LO0	16000000u	// 16-65 MHz: 15 m up, CB, 10 m, 6 m
#define TX_EXT_HI0	65000000u
#define TX_EXT_LO1	174000001u	// 174-400 MHz: 1.25 m and the rest between the bands
#define TX_EXT_HI1	399999999u
#define TX_EXT_LO2	480000001u	// 480 MHz-1 GHz: past the FD6818's last band row from 740 MHz, unmeasured
#define TX_EXT_HI2	999999999u

// The board has TX past bands (false: the setting is hidden)
bool board_tx_ext_have(void);
// The ranges in the table (on) or not; the radio core reloads its channels after (radio_req_reload)
void board_tx_ext_set(bool on);

static inline bool tx_ext_in(uint32_t hz)
{
	return CONFIG_TX_EXT && ((hz >= TX_EXT_LO0 && hz <= TX_EXT_HI0) || (hz >= TX_EXT_LO1 && hz <= TX_EXT_HI1) ||
				 (hz >= TX_EXT_LO2 && hz <= TX_EXT_HI2));
}

// The calibration point a frequency there takes its PA drive, FM band byte and modulation bias from: the nearest end
// of the rated band on the same PA path (VHF below 280 MHz, UHF from 280 MHz). The stock formula extrapolates upward
// past the last point, and its band byte takes 200 MHz and up as UHF
static inline uint32_t tx_ext_cal_hz(uint32_t hz)
{
	return hz < 136000000u ? 136000000u : hz < 280000000u ? 174000000u : hz < 400000000u ? 400000000u : 470000000u;
}

#endif
