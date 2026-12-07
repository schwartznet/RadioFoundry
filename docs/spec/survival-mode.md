# Survival mode

One setting that makes the battery last when it matters: a long search, an outage, a radio that can't be charged.
It changes nothing stored. Everything it does lasts only while it is on, and turning it off puts the radio back as its
settings say.

## 1. What it does

| What | As built |
|---|---|
| Setting | Settings > Power > **Survival mode**: Off (the default), On, or At low battery. Kept in fork codeplug record 0x7E67, byte 1 (byte 0 is lone worker's minutes; a one-byte record from lone worker's first build reads Off here) |
| Set by the net | In a net whose senior net control sets it (otar.md 58.6): On or at low battery for every radio, the Power row dimmed ("Set by the net"); the radio's own setting again when the net hands it back or the radio leaves |
| At low battery | On when the battery reads at or below Settings > Power > Low battery warning (5-30%), off again once it reads 15 points above that (a charger). Never with no battery reading |
| The screen | At most 20% brightness, and dark 10 s after the last key or the last radio activity (the setting's own dim and off times still apply when shorter). Asked by `ui.c` (`ui_surv_backlight`), so the stored brightness and timers never change |
| The GPS | Off for now (`ui_svc_apply(UI_SET_GPS, 0)`, never stored) unless the net needs this radio's position: its net control tracks it, or it keeps an area (otar.md 53). Watched on every pass: tracking turned on later brings the GPS back, its end turns it off. Back as its setting says when survival mode ends |
| APRS beacons | Automatic ones a quarter as often (the interval, SmartBeaconing's rates, the distance and the minimum gap x4) and none after PTT, through `aprs_set_slow` in the beacon scheduler, never the stored settings. Back as set when it ends. A beacon sent by hand still goes |
| Scan, dual watch | Stopped once as it starts (they keep the receiver busy). Not blocked: the user can start them again |
| Shown | SAVE on the status strip (in the warning color, after SIL; in the mode word's place where it doesn't fit after it, as SIL does); "Survival mode on: screen dim, GPS off" and "Survival mode off" |

## 2. What it leaves alone, and why

- **Transmit power.** Range can matter more than battery in an emergency; the user's power stays the user's.
- **Receiver battery saving (Settings > Power > Battery saver).** On a board whose receiver sleeps only on FM
  channels (`save_allowed`, radio_sm.c), a DMR net gains nothing from it; and its setting is stored in the radio
  core's settings, which a temporary change could get saved over.
- **The emergency alarm, lone worker, the net's traffic.** Unchanged: survival mode must never make the radio
  less able to call for help.

## 3. Cost

DM-32 standard image: flash +728 B (893,692 -> 894,420 B of 880 KB, 6,700 B left), RAM +8 B, 0 warnings. The APRS part
added 144 B more (895,724 -> 895,868 B on feat/otar). Off-grid
bench image: 799,248 B flash, 176,784 B RAM; the UI task's least free stack unchanged (212 B).

## 4. Code

`core/ui/ui_menus_survival.c` (the state, the GPS, the toasts; included by `ui_menus.c`), `core/ui/ui_svc_opts.c`
(the record, shared with lone worker), `core/ui/ui_menus_power_rows.h` (the Power row), `ui_svc_net_needs_gps` in
`ui_svc_otar_trk.c`, the backlight's hook in `ui.c`, SAVE in `ui_screens.c` (`ui_state_t.survival`), the tick's hook
in `ui_app_tick_keys.h`, `CONFIG_SURVIVAL` in `config/fork.mk`.

## 5. Tests

uiFlowTest (`uiFlowTest_fork_flows.h`, "V survival"): the Power row, off by default; on shows SAVE and turns the GPS off
for now; off brings it back; the GPS the net needs stays on, and goes off when that need ends; At low battery turns on
at the warning, not above it, stays on just above it, and turns off once charged; a scan stops. Simulator tokens
`surv:<0|1|2>`, `netgps:on|off`, `gpsset:<0|1>` and the `gpspower=` expectation. aprsRadioTest's `test_slow`: a
60 s interval beacons every 240 s while slow, the stored interval still 60 s, and every 60 s again after.

## 6. Later, maybe

- **"About N h left".** From the battery's fall over time, marked as an estimate (the radio measures voltage only).

## 7. Bench, 2026-12-06

COM64 (4674719, member of the AES TEST net, its net control not tracking it). Survival mode On from Settings > Power:
SAVE on the strip, the GPS off (`pos.gps_on=0`), the screen dark 10 s after the last key (`ui.backlight=0`) and at 20%
after a key. Still on after a restart. Off: the GPS back on, the backlight at 100%. Found there: on the idle strip
("IDLE DMR", the GPS mark, 100%) SAVE didn't fit after the mode and wasn't shown; it now takes the mode's place, as SIL
does. Not tried on the bench: the GPS kept on for a net that tracks the radio (host-tested), and At low battery.

## 8. Review fixes, 2026-12-06

- **Auto at an empty battery:** a reading of 0 % was taken for "no reading" and turned survival mode off, then on
  again at the next reading: off, at the moment it matters most. 0 % now keeps it as it is (on stays on; off isn't
  turned on, as a radio just started may read 0 before its first sample). A radio with no battery is told by
  `no_battery`. `uiFlowTest`: "empty, it stays on", "0 % with it off, not turned on".
- A save that couldn't be posted is put back in RAM, so trying again saves (lone-worker.md 8).
