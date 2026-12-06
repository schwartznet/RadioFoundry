// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's rows of Settings > Power (survival mode), at the end of ui_menus.c's s_power[] table, which includes
// this file inside the table. Not a header of its own

#if CONFIG_SURVIVAL
	// The screen dim and soon dark, the GPS off unless the net needs it, scan and dual watch stopped
	// (docs/spec/survival-mode.md)
	LIST(TRN(SET_LABEL_SURVIVAL, "Survival mode"), "battery save last longer power low dim gps off emergency",
		UI_SET_SURVIVAL, v_surv, n_surv),
#endif
