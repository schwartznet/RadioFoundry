// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's rows of Settings > Privacy (key check, key fill, OTAR, emergency wipe, key PIN, radio silence),
// at the end of ui_menus.c's s_privacy[] table, which includes this file inside the table. Not a header of its own

#if CONFIG_KEY_CHECK && CONFIG_RADIO_BP
	// the radio-wide key's check value (key-check.md); every stored key's is in Stored keys, so not without the
	// radio-wide key (CONFIG_RADIO_BP): compared with another radio's, it says both hold the same key
	ACTION(TRN(SET_LABEL_PRIVACY_KEY_CHECK, "Key check"), "privacy kcv check value compare", SA_KEY_CHECK),
#endif
#if KEY_STORE
	// every stored key with its check value: the privacy slots and the systems' traffic keys
	ACTION(TRN(SET_LABEL_PRIVACY_KEYS, "Stored keys"), "privacy encryption traffic keys kcv list", SA_KEYS),
#endif
#if CONFIG_GROUP_KEY_FILL
	// a new key of a type picked, from the randomness pool, not tied to a channel (group-key-fill.md 8.2). Right after
	// Stored keys, so the rows below keep their order
	ACTION(TRN(SET_LABEL_PRIVACY_KEY_GEN, "Generate a key"), "privacy new random key aes arc4 basic privacy scrambler",
	       SA_KEY_GEN),
#endif
#if CONFIG_ZEROIZE
	// The emergency wipe (zeroize.md 3): the code typed on Home or while locked, what it erases, the confirmation
	// press, wrong codes typed while locked
	ACTION(TRN(SET_LABEL_WIPE_CODE, "Zeroize code"), "emergency zeroize wipe erase keys", SA_WIPE_CODE),
	LIST(TRN(SET_LABEL_WIPE_WHAT, "Zeroize what"), "emergency zeroize erase codeplug", UI_SET_WIPE_SCOPE, v_wipe_scope,
		n_wipe_scope),
	TOGGLE(TRN(SET_LABEL_WIPE_CONFIRM, "Zeroize confirm"), "emergency zeroize", UI_SET_WIPE_CONFIRM),
	LIST(TRN(SET_LABEL_WIPE_AFTER, "Zeroize after"), "emergency zeroize wrong codes", UI_SET_WIPE_TRIES, v_wipe_tries,
		n_wipe_tries),
	// Every key erased now, the channels kept (zeroize.md 3.2): the wipe's keys only steps, always after a confirmation
	ACTION(TRN(SET_LABEL_CLEAR_KEYS, "Zeroize all"), "erase delete wipe keys zeroize privacy aes", SA_CLEAR_KEYS),
#endif
#if CONFIG_KEY_PIN
	// The key PIN (key-pin.md 7): typed before this group or Tools > Net > Key fill opens. Before Radio silence, which stays
	// last (Up from the top)
	ACTION(TRN(SET_LABEL_KEY_PIN, "Key PIN"), "password lock protect keys code key fill", SA_KEY_PIN),
#if CONFIG_ZEROIZE
	// ... and the keys wiped after so many wrong PINs in a row (key-pin.md 4.1), as the wipe code's Wipe after
	LIST(TRN(SET_LABEL_KP_WIPE, "PIN zeroize after"), "key pin wrong tries zeroize wipe keys", UI_SET_KP_WIPE, v_kp_wipe,
		n_kp_wipe),
#endif
#endif
#if CONFIG_RADIO_SILENCE
	// radio silence (radio-silence.md): the radio transmits only what its user starts. Last, so the rows above keep
	// their places; a side key can toggle it too (Settings > Keys)
	TOGGLE(TRN(SET_LABEL_RADIO_SILENCE, "Radio silence"), "emcon stealth no transmit silent auto reply beacon",
	       UI_SET_SILENCE),
#endif
