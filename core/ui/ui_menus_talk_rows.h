// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's rows of Settings > Talk (lone worker), at the end of ui_menus.c's s_talk[] table, which includes this
// file inside the table. Not a header of its own

#if CONFIG_LONE_WORKER
	// No key for this long: "Are you OK?", then the emergency (docs/spec/lone-worker.md)
	LIST(TRN(SET_LABEL_LONE, "Lone worker"), "man down alone safety check emergency inactivity timer", UI_SET_LONE,
		v_lone, n_lone),
#endif
