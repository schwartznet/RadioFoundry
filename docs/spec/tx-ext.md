<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# TX past bands (fork)

`CONFIG_TX_EXT`, on by default for the DM-32 in the fork's builds (`config/fork.mk`), off everywhere else. A setting,
Settings > Advanced > TX past bands (`settings_t.tx_ext`, [settings-fork.md](settings-fork.md) 4), off by default,
puts these ranges in the radio's band table as transmit bands. Off, they aren't in the table at all.

| Range | What's there |
|---|---|
| 16-65 MHz | 15 m up, 12 m, CB (26.965-27.405 MHz), 10 m, 6 m |
| 174-400 MHz | 1.25 m (220-225 MHz) and the rest between the rated bands |
| 480 MHz-1 GHz | above the UHF band, 33 cm and 800/900 MHz; past the FD6818's last band row (740 MHz) the synthesizer may not lock, and then nothing is keyed |

The same build adds 740 MHz-1 GHz to RX past bands (receive only; 800 MHz listening), so receive covers 16 MHz-1 GHz:
16-65 MHz, the broadcast band 65-108 MHz (its own receiver), the air band 108-137 MHz in AM, the rated bands and the
rest of RX past bands.

Everything the FD6818 tunes up to the codeplug's 1 GHz limit, wider than the stock firmware mods collected at
github.com/M7OCM/DM-32UV (branch Mods: 23-136, 136-279, 280-520 MHz, transmit up to 630 MHz), less two that stay
refused:

| Never transmits | Why |
|---|---|
| 65-108 MHz | The FM broadcast band: received on the RDA5807M (TXDENY_BCAST), and transmitting there is broadcasting |
| 108-137 MHz | The air band: aircraft and ground stations receive AM, and this radio transmits FM only. An FM carrier there carries no usable call and blocks the frequency (TXDENY_AM, [airband-and-broadcast.md](airband-and-broadcast.md) 3). Worth revisiting only if AM transmit is ever made to work |

## 1. What to expect from the hardware

The DM-32's FD6818 tunes 16 MHz and up ([hardware-dm32.md](hardware-dm32.md) 8.3; its last band row starts at 740 MHz).
The PA, its output filter and the LNAs are made for 136-174 and 400-480 MHz (the VHF path below 280 MHz, the UHF path
from 280 MHz, 8.5). Away from those the output falls off and the filter no longer takes out the harmonics: at 27 MHz
expect milliwatts with harmonics strong next to the carrier, near 220 MHz less power than on 2 m, above 520 MHz less
than on 70 cm. Receive sensitivity falls off the same way. Nobody has measured any of it on this radio yet.

## 2. The limits

| Limit | Where | Why |
|---|---|---|
| The ranges above only | `hal/board_fork.h` | All the FD6818 tunes, less the broadcast and air bands |
| FM only | `radio_sm.c` tx_check (TXDENY_MODE), `radio_dm32.c` tx | DMR, P25 and NXDN need the modulation calibrated; the cal page has points only in the rated bands |
| Power levels 500 mW and 1 W only | `radio_dm32.c` tx (`TX_EXT_MAX_LEVEL`) | Past the last point the stock formula extrapolates upward (11.3). A higher level transmits at 1 W |
| Drive, FM band byte and modulation bias of the nearest rated point on the same PA path | `tx_ext_cal_hz` | 136 MHz below the VHF band, 174 MHz up to 280 MHz, 400 MHz from 280 MHz, 470 MHz above the UHF band. The stock band byte lookup takes 200 MHz and up as UHF |
| Refused unless the synthesizer locks | `radio_dm32.c` tx (`fd6818_pll_locked`, `RF_LOCK_MS`) | Unlocked, the carrier would go out off frequency; nothing is keyed and the radio goes back to receive |

The debug link's PA drive override (power calibration) still applies, so the drive can be set against a wattmeter.

## 3. To check on the bench

Into a 50 ohm dummy load through a wattmeter, FM, power 1 W, at 27.185, 50.200, 222.100, 300.000, 600.000 and 902.000 MHz: the
power, the frequency (an SDR or a counter), and the second and third harmonics against the carrier. Receive: a signal
generator or a known station at 27, 50, 222, 600 and 850 MHz. Record the results here before using it on the air.
