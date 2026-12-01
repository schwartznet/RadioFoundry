// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// app_tick's OTAR step: the off-channel mark, a key pressed during a key check-in. Included by ui_app.c in place, inside app_tick;
// not a header of its own

#if CONFIG_OTAR
	// Off the net's channel (UI_EV_NET_AWAY set the mark): it goes when the radio is back on it, or the net's channel
	// is this one now or gone with the net. A scan, dual watch or a roaming zone started while away ends it too: the
	// channel on view moves by itself there, and the engine itself says "not away" (away_tick, otar.md 36); it says
	// away again, banner first, when that ends off the channel. Until 2026-11-29 the mark stayed through all three
	bool net_moving = v->scan != 0;
#if CONFIG_DMR_ROAMING
	net_moving = net_moving || v->roam.zone_on;
#endif
	if (ui_st.net_away && (net_moving || ui_svc_net_on_chan(v))) {
		ui_st.net_away = false;
		dirty = true;
	}
	// A key pressed during a key check-in (otar.md 44): back to the user's channel at once
	uint32_t hop_since;
	if (ui_svc_net_hopping(&hop_since) && input_idle_ms() < (uint32_t)(hal_millis() - hop_since))
		ui_svc_net_hop_user();
#endif
