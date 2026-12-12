// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// app_tick's OTAR step: a key pressed during a key check-in. Included by ui_app.c in place, inside app_tick;
// not a header of its own

#if CONFIG_OTAR
	// A key pressed during a key check-in (otar.md 44): back to the user's channel at once
	uint32_t hop_since;
	if (ui_svc_net_hopping(&hop_since) && input_idle_ms() < (uint32_t)(hal_millis() - hop_since))
		ui_svc_net_hop_user();
#endif
