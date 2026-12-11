// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's rows of Settings > Talk (the scan's speed, then lone worker, Talk's last row), at the end of ui_menus.c's
// s_talk[] table, which includes this file inside the table. Not a header of its own

#if CONFIG_SCAN
	// How long the scan listens on a quiet channel before the next one (shorter: a faster sweep, a weak or slow-keying
	// signal can be missed), and how long it stays after a signal ends before moving on. The codeplug can set both
	NUMBER(TRN(SET_LABEL_SCAN_SPEED, "Scan listen time"), "scan speed dwell fast slow channel", UI_SET_SCAN_DWELL, 50,
		1000, 25, " ms"),
	NUMBER(TRN(SET_LABEL_SCAN_RESUME_DELAY, "Scan resume delay"), "scan hang time wait carrier resume",
		UI_SET_SCAN_DELAY, 0, 10000, 250, " ms"),
#endif

#if CONFIG_LONE_WORKER
	// No key for this long: "Are you OK?", then the emergency (docs/spec/lone-worker.md)
	LIST(TRN(SET_LABEL_LONE, "Lone worker"), "man down alone safety check emergency inactivity timer", UI_SET_LONE,
		v_lone, n_lone),
#endif
