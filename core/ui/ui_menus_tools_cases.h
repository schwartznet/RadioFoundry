// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's cases in ui_menus.c's Tools menu switch (Auto DMR ID, Keys), included inside it. Not a header of its own

#if CONFIG_AUTO_DMR_ID && CONFIG_DMR
	case T_AUTO_ID: {
		uint8_t uid[AUTO_DMR_ID_UID_LEN];
		if (!auto_dmr_id_uid(uid))
			ui_toast(TR(AUTOID_WHY_NO_UID, "This radio has no chip ID to use"));
		else
			ui_push(SCR_AUTO_ID, 0);
		break;
	}
#endif
#if CONFIG_KEY_FILL
	case T_KEYS: ui_push(SCR_KEY_FILL_MENU, 0); break;
#endif
#if CONFIG_OTAR
	case T_NET: ui_push(SCR_NET, 0); break;	// Tools > Net (otar.md 58.1)
#endif
