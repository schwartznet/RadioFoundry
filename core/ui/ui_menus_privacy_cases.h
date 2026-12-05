// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's cases in ui_menus.c's settings group switch (Settings > Privacy rows that open a
// screen), included inside it. Not a header of its own

#if CONFIG_KEY_CHECK
		case SA_KEY_CHECK:
			ui_toast(TR(SET_TOAST_KEY_CHECK_COMPARE, "Radios that show the same check value hold the same key"));
			break;
#endif
#if KEY_STORE
		case SA_KEYS: ui_push(SCR_KEYS, 0); break;
#endif
#if CONFIG_GROUP_KEY_FILL
		case SA_KEY_GEN: ui_push(SCR_KEY_GEN_PICK, 0); break;
#endif
#if CONFIG_ZEROIZE
		case SA_WIPE_CODE: ui_push(SCR_WIPE_CODE, 0); break;
		case SA_CLEAR_KEYS: ui_push(SCR_WIPE, WIPE_ASK_KEYS_ONLY); break;
#endif
#if CONFIG_KEY_PIN
		case SA_KEY_PIN: ui_push(SCR_KEY_PIN, ui_svc_keypin_is_set() ? KP_MANAGE : KP_NEW); break;
#endif
