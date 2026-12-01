// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's value lists for Settings > Privacy rows (emergency wipe, key PIN), included by
// ui_menus.c before the settings tables. Not a header of its own

#if CONFIG_ZEROIZE && CONFIG_DMR && CONFIG_DMR_PRIVACY	// as s_privacy, the only list that names them
// The emergency wipe (docs/spec/zeroize.md 3.1): what it erases, and after how many wrong codes typed while locked
static const int16_t v_wipe_scope[] = { 0, 1 };
static const tr_id_t n_wipe_scope[] = { TRN(SET_VALUE_WIPE_KEYS_CODEPLUG, "Everything"),
	TRN(SET_VALUE_WIPE_KEYS_ONLY, "Keys only") };
static const int16_t v_wipe_tries[] = { 0, 3, 5, 10 };
static const tr_id_t n_wipe_tries[] = { TRN(VALUE_OFF, "Off"), TRN(SET_VALUE_WIPE_3_WRONG, "3 wrong"),
	TRN(SET_VALUE_WIPE_5_WRONG, "5 wrong"), TRN(SET_VALUE_WIPE_10_WRONG, "10 wrong") };
#if CONFIG_KEY_PIN
static const int16_t v_kp_wipe[] = { 0, 5, 10 };
static const tr_id_t n_kp_wipe[] = { TRN(VALUE_OFF, "Off"), TRN(SET_VALUE_WIPE_5_WRONG, "5 wrong"),
	TRN(SET_VALUE_WIPE_10_WRONG, "10 wrong") };
#endif
#endif
