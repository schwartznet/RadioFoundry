// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Survival mode (docs/spec/survival-mode.md), included by ui_menus.c: Settings > Power > Survival mode, Off, On or Auto
// (on at the low battery warning's level, off again SURV_HYST_PCT above it). While on: the screen at most SURV_BRIGHT
// percent and dark after SURV_DARK_MS without a key (ui.c asks ui_surv_backlight), the GPS off unless the net needs
// this radio's position (its tracking or its area), APRS beacons a quarter as often, a scan or dual watch stopped as
// it starts, SAVE on the status strip. Nothing stored changes: the GPS and the beacons come back as their settings
// say when it ends. Part of ui_menus.c, which #includes this file, so it shares that file's static helpers; compiled
// on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART
#if CONFIG_SURVIVAL

#define SURV_BRIGHT	20u		// the screen's brightness at most, percent
#define SURV_DARK_MS	10000u		// dark this long after the last key
#define SURV_HYST_PCT	15u		// Auto: off again this far above the low battery warning (a charger)

static struct {
	bool on;
	bool gps_off;		// survival turned the GPS off (the net didn't need it)
} sv;

bool ui_surv_active(void) { return sv.on; }

uint8_t ui_surv_backlight(uint8_t pct, uint32_t idle_ms)
{
	if (!sv.on)
		return pct;
	if (idle_ms >= SURV_DARK_MS)
		return 0;
	return pct > SURV_BRIGHT ? (uint8_t)SURV_BRIGHT : pct;
}

// The net needs this radio's position: its tracking, or its area (otar.md 53)
static bool surv_gps_needed(void)
{
#if CONFIG_OTAR
	return ui_svc_net_needs_gps();
#else
	return false;
#endif
}

static void surv_gps(void)
{
	if (!sv.on && !sv.gps_off)
		return;		// nothing to do: no settings read on every pass
	bool want_off = sv.on && !surv_gps_needed() && ui_svc_setting_get(UI_SET_GPS) != 0;
	if (want_off == sv.gps_off)
		return;
	sv.gps_off = want_off;
	ui_svc_apply(UI_SET_GPS, want_off ? 0 : ui_svc_setting_get(UI_SET_GPS));	// now only, never stored
}

static bool surv_wanted(void)
{
	int32_t mode = ui_svc_setting_get(UI_SET_SURVIVAL);
	if (mode == 1)
		return true;
	if (mode != 2 || ui_st.no_battery)
		return false;	// Off, or Auto on a radio with no battery
	if (ui_st.battery_pct == 0)
		return sv.on;	// empty, or no reading yet: on stays on (found in review: it went off at 0 %), off stays off
	uint32_t low = (uint32_t)ui_svc_setting_get(UI_SET_LOW_BATTERY);
	return sv.on ? ui_st.battery_pct < low + SURV_HYST_PCT : ui_st.battery_pct <= low;
}

uint8_t ui_surv_tick(void)
{
	bool want = surv_wanted();
	uint8_t r = 0;
	if (want != sv.on) {
		sv.on = want;
		ui_st.survival = want;
#if CONFIG_APRS
		ui_svc_aprs_slow(want);	// automatic beacons a quarter as often, none after PTT
#endif
		r = UI_SURV_DRAW;
		if (want) {
			if (ui_st.scanning)
				(void)ui_svc_scan(false);	// a scan or dual watch keeps the receiver busy
#if CONFIG_DUAL_WATCH
			ui_dual_stop();
#endif
			ui_toast(TR(SURV_TOAST_ON, "Survival mode on: screen dim, GPS off"));
		} else {
			ui_toast(TR(SURV_TOAST_OFF, "Survival mode off"));
		}
	}
	surv_gps();	// every pass: the net's needs can change while it is on
	return r;
}
#endif

#endif
