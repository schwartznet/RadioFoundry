// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's flows under DMR privacy: key check, stored keys, key fill, group key, OTAR, wipe. Included by uiFlowTest.c in place, inside the flows[] table, under its #if CONFIG_DMR && CONFIG_DMR_PRIVACY;
// not a header of its own

	// The key check value (docs/spec/key-check.md): Motorola key 1's, then every stored key's on the Keys screen
	{ "S privacy key check", "", "ok 7 4 ok down ok 1 ok down", "shows=9507A7", 9, false },
	{ "S key check needs a type", "ok 7 4 down down", "ok", "toast=Pick_a_key", 1, false },
	{ "S keys list", "", "ok 7 4 down down down ok", "screen=keys shows=51588D", 7, false },
	{ "S keys list with a slot", "ok 7 4 ok down ok 1 ok", "down down ok", "screen=keys shows=9507A7 shows=51588D", 3, false },
	// Key details (key-check.md 6): OK on a stored key opens them: its name (else its label), type, system, key ID and
	// check value; Name renames a traffic key on the text screen, and Stored keys then lists it by its name
#define KD_NXDN	"ok 7 4 down down down ok ok"
	{ "S OK on a stored key opens its details", "ok 7 4 down down down ok", "ok",
	  "screen=key-detail shows=Key_details shows=NXDN_Ops_#5 shows=Scrambler", 1, false },
	{ "S key details: its check value", KD_NXDN, "down down down down", "focus=Check shows=51588D", 4, false },
	{ "S key details: its key ID", KD_NXDN, "down down down", "focus=Key_ID shows=Key_ID", 3, false },
	{ "S key details: a privacy slot's", "ok 7 4 ok down ok 1 ok down down ok", "ok",
	  "screen=key-detail shows=Basic_privacy_8-bit hides=Key_ID", 1, false },
	{ "S key details: a privacy slot isn't named", "ok 7 4 ok down ok 1 ok down down ok ok", "ok",
	  "screen=key-detail toast=Only_traffic_keys_take_a_name", 1, false },
	{ "S key details: Name is the text screen", KD_NXDN, "ok", "screen=text", 1, false },
	{ "S key details: a key named", KD_NXDN, "ok 2 3 4 ok", "screen=key-detail toast=Name_saved shows=ADG", 5, false },
	{ "S key details: Stored keys lists it by its name", KD_NXDN " ok 2 3 4 ok", "back",
	  "screen=keys shows=ADG shows=51588D hides=NXDN_Ops_#5", 1, false },
	{ "S key details: Name starts from its name", KD_NXDN " ok 2 3 4 ok", "ok", "screen=text shows=ADG", 1, false },
	{ "S key details: an empty name clears it", KD_NXDN " ok 2 3 4 ok", "ok back back back ok",
	  "screen=key-detail toast=Name_cleared shows=NXDN_Ops_#5 hides=ADG", 5, false },
	{ "S key details: punctuation isn't a name", KD_NXDN, "ok 2 1 ok",
	  "screen=key-detail toast=Letters,_digits,_space_only shows=NXDN_Ops_#5", 4, false },
	{ "S key details: Send key", KD_NXDN, "down down down down down ok", "screen=key-send shows=To_ID", 6, false },
	{ "S key details: Back is Stored keys", KD_NXDN, "back", "screen=keys", 1, false },
	// Key fill (docs/spec/key-fill.md 9; the session is the simulator's, kf_sim): Tools > Keys (0 in Tools),
	// receive, the steps, every way out
	// gives the power level back. Low power only on a direct mode channel (2.1)
#define KF_RECEIVE	KEYS_OPEN " 1"
#define KF_SEND		KEYS_OPEN " 2 ok 9 9 9 1 2 3 4 ok"
	{ "S Key fill is Net's last row", "", KEYS_OPEN, "screen=key-fill-menu shows=Key_fill", 5, false },
	{ "S key fill menu", "", KEYS_OPEN, "screen=key-fill-menu shows=Receive_a_key shows=Send_a_key", 6, false },
	{ "S key fill: Send a key lists the stored keys", KEYS_OPEN, "2", "screen=keys shows=51588D", 1, false },
	{ "S key fill left Privacy", "", "ok 7 4 down down down down down", "hides=Receive_a_key", 8, false },
	{ "S receive a key opens", "", KF_RECEIVE, "screen=key-fill shows=Press_keys_at_random:_12 shows=Low_power txlow=1", 8,
	  false },
	{ "S receive a key: random presses fill the pool", KF_RECEIVE, "1 2 3 4 5 6 7 8 9 0 1 2",
	  "screen=key-fill shows=Ready._This_radio: shows=9996543", 12, false },
	{ "S receive a key: compare", KF_RECEIVE " kf:full", "kf:peer", "shows=Code_482_913 shows=Other_radio_9991234", 0,
	  false },
	{ "S receive a key: stored", KF_RECEIVE " kf:full kf:peer", "ok kf:peer",
	  "screen=key-fill shows=Key_stored shows=Check_9507A7 txlow=0", 1, false },
	{ "S receive a key: Back leaves", KF_RECEIVE, "back", "screen=key-fill-menu txlow=0", 1, false },
	{ "S receive a key: Back after Done", KF_RECEIVE " kf:full kf:peer ok kf:peer", "back",
	  "screen=key-fill-menu txlow=0", 1, false },
	{ "S receive a key: codes differ", KF_RECEIVE " kf:full kf:peer", "back",
	  "screen=key-fill shows=codes_didn txlow=0", 1, false },
	{ "S receive a key: Back after Failed", KF_RECEIVE " kf:full kf:peer back", "back", "screen=key-fill-menu txlow=0",
	  1, false },
	{ "S receive a key: the other radio aborts", KF_RECEIVE " kf:full", "kf:abort",
	  "shows=other_radio shows=canceled txlow=0", 0, false },
	{ "S receive a key through a repeater: no low power", "kf:rpt", KF_RECEIVE,
	  "screen=key-fill txlow=0 hides=Low_power", 8, false },
	{ "S receive a key through a repeater: never low", "kf:rpt " KF_RECEIVE " kf:full kf:peer", "ok kf:peer back",
	  "screen=key-fill-menu txlow=0", 2, false },
	{ "S receive a key needs DMR", "up", KF_RECEIVE, "screen=key-fill-menu toast=Key_fill:_DMR", 8, false },
	// Send: OK on a stored key, the receiver's ID, OK
	{ "S send a key opens", "", KEYS_OPEN " 2 ok", "screen=key-send shows=To_ID shows=51588D", 10, false },
	{ "S send a key starts", KEYS_OPEN " 2 ok", "9 9 9 1 2 3 4 ok",
	  "screen=key-fill shows=Press_keys txlow=1", 8, false },
	{ "S send a key: no ID typed", KEYS_OPEN " 2 ok", "ok", "screen=key-send toast=Type_the_other", 1, false },
	{ "S send a key: not to itself", KEYS_OPEN " 2 ok", "9 9 9 6 5 4 3 ok",
	  "screen=key-send toast=Type_another", 8, false },
	{ "S send a key: compare", KF_SEND " kf:full", "kf:peer", "shows=Code_482_913 shows=Other_radio_9991234", 0, false },
	{ "S send a key: sent", KF_SEND " kf:full kf:peer ok", "kf:peer",
	  "screen=key-fill shows=Key_sent shows=Check_9507A7 txlow=0", 0, false },
	{ "S send a key: Back leaves", KF_SEND, "back", "screen=keys txlow=0", 1, false },
	{ "S send a key: Back leaves the ID screen", KEYS_OPEN " 2 ok", "back", "screen=keys", 1, false },
	#if CONFIG_ZEROIZE
	// The emergency wipe (docs/spec/zeroize.md): Settings > Privacy rows 5-8 (after Stored keys), the code typed
	// twice; the code and # on Home or while locked, OK confirms (the default), any other key goes back. wipes = wipes
	// started
	{ "Z wipe rows and their defaults", "ok 7 4", "down down down down down",
	  "focus=Zeroize_code shows=Off", 6, false },
	{ "Z wipe code opens", "", "ok 7 4 down down down down down ok", "screen=wipe-code shows=New_code shows=----", 10, false },
	{ "Z wipe code typed twice is set", "ok 7 4 down down down down down ok", "2 4 6 8 2 4 6 8",
	  "wipecode=1 toast=Zeroize_code_set screen=group focus=Zeroize_code", 8, false },
	{ "Z wipe code: the digits show as stars", "ok 7 4 down down down down down ok", "2 4", "shows=**-- hides=24", 2, false },
	{ "Z wipe code: then again", "ok 7 4 down down down down down ok", "2 4 6 8", "focus=Again shows=---- wipecode=0", 4,
	  false },
	{ "Z wipe codes that differ", "ok 7 4 down down down down down ok", "2 4 6 8 1 3 5 7",
	  "wipecode=0 toast=Not_the_same screen=wipe-code focus=New_code", 8, false },
	{ "Z wipe code: BACK takes a digit back", "ok 7 4 down down down down down ok", "2 4 9 back 6 8 2 4 6 8",
	  "wipecode=1 toast=Zeroize_code_set", 10, false },
	{ "Z wipe code: BACK with none typed leaves", "ok 7 4 down down down down down ok", "back", "screen=group wipecode=0", 1,
	  false },
	{ "Z wipe code cleared", "wipecode:2468 ok 7 4 down down down down down ok", "down ok",
	  "wipecode=0 toast=Zeroize_code_cleared screen=group", 2, false },
	{ "Z wipe code row says Set", "wipecode:2468 ok 7 4", "down down down down down", "focus=Zeroize_code shows=Set", 6, false },
	{ "Z wipe asks first", "wipecode:2468", "2 4 6 8 ctx", "screen=wipe wipes=0 shows=Sanitize_now?",
	  5, false },
	{ "Z wipe: OK wipes", "wipecode:2468 2 4 6 8 ctx", "ok", "screen=wipe wipes=1 shows=Sanitized", 1, false },
	{ "Z wipe: another key goes back", "wipecode:2468 2 4 6 8 ctx", "down", "screen=home wipes=0", 1, false },
	{ "Z wipe of the keys only asks so", "wipecode:2468 ok 7 4 down down down down down down ok long:back", "2 4 6 8 ctx",
	  "screen=wipe shows=Zeroize_now", 5, false },
	{ "Z wipe without the confirmation", "wipecode:2468 ok 7 4 down down down down down down down ok long:back",
	  "2 4 6 8 ctx", "screen=wipe wipes=1", 5, false },
	{ "Z wipe while locked", "wipecode:2468 long:quick", "2 4 6 8 ctx ok", "screen=wipe wipes=1 locked=1", 6, false },
	{ "Z wipe while locked: going back keeps the lock", "wipecode:2468 long:quick", "2 4 6 8 ctx back",
	  "screen=home wipes=0 locked=1", 6, false },
	{ "Z wipe that fails says what", "wipecode:2468 wipefail:6", "2 4 6 8 ctx ok",
	  "screen=wipe shows=Not_finished: shows=settings,", 6, false },
	{ "Z failed wipe: OK tries again", "wipecode:2468 wipefail:6 2 4 6 8 ctx ok", "ok", "wipes=2 screen=wipe", 1, false },
	{ "Z failed wipe: BACK leaves", "wipecode:2468 wipefail:6 2 4 6 8 ctx ok", "back", "screen=home", 1, false },
	// A wipe that didn't finish and has no screen of its own (zeroize.md 4.5, 4.6): one the start owed, and one the
	// PIN screen started, are said on the next tick (ui_svc_wipe_poll, which also posts a wipe waiting for its slot)
	{ "Z a wipe the start left unfinished is said", "wipeunfinished", "wait:200",
	  "screen=home toast=Zeroize_unfinished:_service_the_radio", 0, false },
#if CONFIG_KEY_PIN
	{ "Z settings lost: a wipe that fails is said", "kplost wipefail:1 ok 7 4", "long:ok wait:200",
	  "screen=home toast=Zeroize_unfinished:_service_the_radio keyclears=1 kpopen=0", 1, false },
#endif
	// Settings > Privacy > Clear all keys (zeroize.md 3.2): always asks, no wipe code needed, the keys only whatever
	// Wipe what says. keyclears = key clears started
	{ "Z clear all keys asks first", "ok 7 4", "down down down down down down down down down ok", "screen=wipe shows=Zeroize_every_key keyclears=0", 11, false },
	{ "Z clear all keys: OK held clears the keys only", "ok 7 4 down down down down down down down down down ok", "long:ok",
	  "screen=wipe keyclears=1 wipes=0 shows=Zeroized", 1, false },
	// ... and a press of OK after the one that opened it doesn't (ui.md 2.6): "OK, OK" erased every key
	{ "Z clear all keys: a press of OK doesn't", "ok 7 4 down down down down down down down down down ok", "ok ok",
	  "screen=wipe keyclears=0 wipes=0 toast=Hold_OK_zeroizes", 2, false },
	{ "Z clear all keys: another key goes back", "ok 7 4 down down down down down down down down down ok", "down", "screen=group keyclears=0", 1, false },
	{ "Z clear all keys that fails: OK tries the keys again", "wipefail:6 ok 7 4 down down down down down down down down down ok long:ok", "ok",
	  "keyclears=2 wipes=0 screen=wipe", 1, false },
	// Group key fill (docs/spec/group-key-fill.md 7): Tools > Keys > Receive group key (3), Send a key > OK > Send
	// to group. gk:aes makes the channel an AES one with its key; gksaved = the key ID a save stored under
	{ "G receive group key needs an AES channel", KEYS_OPEN, "3",
	  "toast=Group_key_fill_needs_an_AES_channel screen=key-fill-menu", 6, false },
	{ "G receive group key listens", "gk:aes " KEYS_OPEN, "3",
	  "screen=group-key shows=Listening_for_a_group_key shows=30:00", 6, false },
	{ "G a group key shows its sender and check", "gk:aes " KEYS_OPEN " 3", "gk:got",
	  "shows=Key_from_4670502 shows=Key_ID_5 shows=9507A7 shows=Save_as_key:_5", 0, false },
	{ "G a group key saved under its own ID", "gk:aes " KEYS_OPEN " 3 gk:got", "ok",
	  "shows=Saved_as_key_5 gksaved=5", 1, false },
	{ "G a group key saved under another ID", "gk:aes " KEYS_OPEN " 3 gk:got", "1 2 ok",
	  "shows=Saved_as_key_12 gksaved=12", 3, false },
	{ "G a typed key ID: Back takes a digit back", "gk:aes " KEYS_OPEN " 3 gk:got", "1 2 back ok",
	  "gksaved=1", 4, false },
	{ "G key IDs go up to 255", "gk:aes " KEYS_OPEN " 3 gk:got", "2 5 6 ok", "gksaved=25", 4, false },
	{ "G Back drops a group key and listens on", "gk:aes " KEYS_OPEN " 3 gk:got", "back",
	  "shows=Listening_for_a_group_key gksaved=0 screen=group-key", 1, false },
	{ "G the window runs out", "gk:aes " KEYS_OPEN " 3", "gk:timeout", "shows=No_key_came", 0, false },
	{ "G Back ends listening", "gk:aes " KEYS_OPEN " 3", "back", "screen=key-fill-menu", 1, false },
	{ "G send to group needs an AES channel", KEYS_OPEN " 2 ok", "down ok",
	  "toast=Group_key_fill_needs_an_AES_channel screen=key-send", 2, false },
	{ "G send to group", "gk:aes " KEYS_OPEN " 2 ok", "down ok",
	  "screen=group-key shows=Sending_to_group_1/4", 2, false },
	{ "G sent to group: four copies, then its check", "gk:aes " KEYS_OPEN " 2 ok down ok",
	  "gk:copy gk:copy gk:copy gk:copy", "shows=Sent_to_group shows=9507A7", 0, false },
	// Generate a key (group-key-fill.md 8): Tools > Keys > 4, the new key's check value, saved under an ID
	{ "G generate is on the key fill menu", "", KEYS_OPEN, "screen=key-fill-menu shows=Generate_a_key", 6, false },
	{ "G generate needs a stored DMR channel", "dlpos:2 " KEYS_OPEN, "4",
	  "toast=Generate_a_key_on_a_stored_DMR_channel screen=key-fill-menu", 1, false },
	// On a plain DMR channel the save makes it an AES channel on a new system (8.1), starting at key ID 1
	{ "G generate on a plain DMR channel", KEYS_OPEN, "4",
	  "screen=key-gen shows=New_key_+_AES_channel shows=Save_as_key:_1", 1, false },
	{ "G generate shows a new key", "gk:aes " KEYS_OPEN, "4",
	  "screen=key-gen shows=New_AES-256_key shows=3C1A7E shows=Save_as_key:_3 hides=Replace_key", 1, false },
	{ "G a generated key saved", "gk:aes " KEYS_OPEN " 4", "ok", "shows=Saved_as_key_3 shows=3C1A7E gksaved=3", 1, false },
	{ "G a generated key saved under another ID", "gk:aes " KEYS_OPEN " 4", "1 2 ok", "shows=Saved_as_key_12 gksaved=12", 3,
	  false },
	{ "G a generated key over a stored one says so", "gk:aes " KEYS_OPEN " 4", "5",
	  "shows=Replace_key:_5 gksaved=0", 1, false },
	{ "G Back leaves a generated key unsaved", "gk:aes " KEYS_OPEN " 4", "back", "screen=key-fill-menu gksaved=0", 1,
	  false },
	{ "G Back takes a typed digit back first", "gk:aes " KEYS_OPEN " 4", "1 2 back ok", "gksaved=1", 4, false },
	// Settings > Privacy > Generate a key (group-key-fill.md 8.2), after Stored keys: a type picked, not tied to a
	// channel; its system's (the simulator's: none, so the save makes one; kg2sys: two AES ones to pick from). Saved,
	// the key's details open to name it
#define KG_OPEN	"ok 7 4 down down down down ok"
	{ "G Privacy has Generate a key after Stored keys", "ok 7 4", "down down down down", "focus=Generate_a_key", 4,
	  false },
	{ "G Privacy generate lists the types", "", KG_OPEN,
	  "screen=key-gen-pick shows=DMR_AES-256 shows=DMR_AES-128 shows=DMR_ARC4", 8, false },
#if CONFIG_P25	// the list's last type is P25 ADP only where P25 is built in (uiFlowTestSatellite has no P25)
	{ "G Privacy generate: P25 needs a system made in the editor", KG_OPEN, "up ok",
	  "screen=key-gen-pick toast=Needs_a_P25_system:_make_one_in_the_editor gksaved=0", 2, false },
#endif
	{ "G Privacy generate: a new AES-256 key", KG_OPEN, "ok",
	  "screen=key-gen shows=New_key:_DMR_AES-256 shows=5D2E91 shows=Save_as_key:_1", 1, false },
	{ "G Privacy generate: saved, its details open", KG_OPEN " ok", "ok",
	  "screen=key-detail toast=Key_saved shows=AES_#1 shows=AES-256 gksaved=1", 1, false },
	{ "G Privacy generate: a Kenwood key", KG_OPEN, "down down down down down ok ok",
	  "screen=key-detail shows=Privacy_#1 shows=Kenwood_SCR", 7, false },
	{ "G Privacy generate: under a key ID typed", KG_OPEN " ok", "1 2 ok", "screen=key-detail shows=AES_#12 gksaved=12",
	  3, false },
	{ "G Privacy generate: named at once", KG_OPEN " ok ok", "ok 2 3 4 ok",
	  "screen=key-detail toast=Name_saved shows=ADG", 5, false },
	{ "G Privacy generate: Back leaves it unsaved", KG_OPEN " ok", "back", "screen=key-gen-pick gksaved=0", 1, false },
	{ "G Privacy generate: two systems ask which", "kg2sys " KG_OPEN, "ok",
	  "screen=key-gen-pick shows=Which_system? shows=Sys_3 shows=Sys_4", 1, false },
	{ "G Privacy generate: the system picked", "kg2sys " KG_OPEN " ok", "down ok ok", "screen=key-detail gksaved=1", 3,
	  false },
#if CONFIG_OTAR
	// This radio (otar.md 8, 58.1): Tools > Net (Tools' 0) > 3 in no net. The simulator's codeplug holds AES keys 1, 7,
	// 77 and 78; aeschan is a channel with key 1 (aes_ref 2)
#define NET_OPEN	"ok 6 0"
#define NK_OPEN_AT	NET_OPEN " 3"
#define NK_OPEN		"aeschan " NK_OPEN_AT
#define NK_ON		NK_OPEN " ok"
#define NK_NEXT77	NK_ON " 1 7 7 ok"
	{ "O the net is Tools' 0", "", NET_OPEN, "screen=net shows=This_radio", 3, false },
	{ "O this radio off", NET_OPEN, "3", "screen=net-keys shows=OTAR_off shows=Turn_on_OTAR", 1, false },
	{ "O managing needs an AES channel", NK_OPEN_AT, "ok", "toast=Needs_an_AES_channel_with_its_key", 1, false },
	{ "O managing an AES channel's keys", NK_OPEN, "ok",
	  "toast=OTAR_on shows=In_use:_key_1,_keyset_1 shows=No_next_key shows=No_clock", 1, false },
	{ "O the next key typed", NK_ON, "1 7 7 ok", "shows=Next:_key_77,_by_hand", 4, false },
	{ "O a next key the codeplug doesn't hold", NK_ON " 1", "5 ok", "toast=No_key_with_that_ID", 2, false },
	{ "O the key in use isn't the next one", NK_ON " 1", "1 ok", "toast=That_key_is_in_use_now", 2, false },
	// Settings > Privacy > Stored keys: OK held on a key a keyset names is refused, and says so (it said nothing on the
	// bench); one no keyset names asks first
	// Turn on OTAR on an AES channel whose key is gone (a sanitize, then a codeplug restored): said by a toast and under
	// "OTAR off" (it said nothing on the bench); a member's request says its outcome the same way
	{ "O turn on OTAR: the channel's key is gone", "aeschanlost " NK_OPEN_AT, "ok",
	  "screen=net-keys toast=Channel_has_no_key shows=OTAR_off shows=Channel_has_no_key", 1, false },
	{ "O ... said until the screen is left", "aeschanlost " NK_OPEN_AT " ok wait:5000", "",
	  "screen=net-keys shows=Channel_has_no_key", 0, false },
	{ "O a stored key in use isn't zeroized", NK_ON " otarkey long:back ok 7 4 down down down ok", "long:ok",
	  "screen=keys toast=Key_in_use shows=Key_in_use hides=Zeroize_", 1, false },
	{ "O ... said until the next key", NK_ON " otarkey long:back ok 7 4 down down down ok long:ok wait:5000",
	  "", "screen=keys shows=Key_in_use", 0, false },
	{ "O ... until the next key", NK_ON " otarkey long:back ok 7 4 down down down ok long:ok wait:5000", "down",
	  "screen=keys hides=Key_in_use", 1, false },
	{ "O a stored key not in use asks first", NK_ON " long:back ok 7 4 down down down ok", "long:ok",
	  "screen=keys shows=Zeroize_NXDN_Ops_#5? toast=none", 1, false },
	// ... and its details' last row, Zeroize key, the same: OK asks, a held OK says yes and goes back to the list
#define KD_ZZ	" long:back ok 7 4 down down down ok ok down down down down down down"
	{ "O key details: Zeroize key asks first", NK_ON KD_ZZ, "ok",
	  "screen=key-detail shows=Zeroize_NXDN_Ops_#5? toast=none", 1, false },
	{ "O key details: Zeroize key, a held OK", NK_ON KD_ZZ " ok", "long:ok", "screen=keys toast=Key_zeroized", 1, false },
	{ "O key details: Back says no", NK_ON KD_ZZ " ok", "back",
	  "screen=key-detail hides=Zeroize_NXDN_Ops_#5? toast=none", 1, false },
	{ "O key details: a key in use isn't zeroized", NK_ON " otarkey" KD_ZZ, "ok",
	  "screen=key-detail toast=Key_in_use shows=Key_in_use", 1, false },
#undef KD_ZZ
	{ "O a typed digit taken back, then the entry left", NK_ON " 1 7", "back back",
	  "screen=net-keys hides=Next_key_ID shows=No_next_key", 2, false },
	{ "O change over needs a next key", NK_ON, "3", "toast=No_next_key", 1, false },
	// Change over now, Drop the next key and Stop managing keys ask first: OK says yes, Back no, a digit never does
	{ "O change over now asks first", NK_NEXT77, "3",
	  "shows=Change_this_radio_over hides=Changed_over hides=,_keyset_2", 1, false },
	{ "O change over now", NK_NEXT77, "3 ok",
	  "toast=Changed_over shows=In_use:_key_77,_keyset_2 shows=Old_key_heard:_1 shows=No_next_key", 2, false },
	{ "O a digit doesn't say yes to change over now", NK_NEXT77, "3 3 1",
	  "shows=Change_this_radio_over hides=Changed_over hides=,_keyset_2", 3, false },
	{ "O back keeps the key in use", NK_NEXT77, "3 back",
	  "shows=In_use:_key_1,_keyset_1 shows=Next:_key_77 hides=Changed_over hides=Change_over_to_key", 2, false },
	{ "O drop the next key asks first", NK_NEXT77, "4", "shows=Drop_next_key_77? hides=No_next_key", 1, false },
	{ "O drop the next key", NK_NEXT77, "4 ok", "shows=No_next_key hides=Drop_next_key", 2, false },
	{ "O back keeps the next key", NK_NEXT77, "4 back", "shows=Next:_key_77 hides=Drop_next_key", 2, false },
	{ "O no next key to drop", NK_ON, "4", "toast=No_next_key", 1, false },
	{ "O by the clock needs a clock", NK_ON, "2", "toast=No_clock", 1, false },
	{ "O the clock typed", NK_ON " 5", "2 6 1 1 2 3 1 4 0 5 ok", "toast=Clock_set shows=UTC_2026-11-23_14:05", 11,
	  false },
	{ "O a time that isn't one", NK_ON " 5", "2 6 1 3 0 1 0 0 0 0 ok", "toast=Not_a_time", 11, false },
	{ "O change over in 5 min by the clock", "utc:2611231405 " NK_NEXT77, "2",
	  "shows=Next:_key_77_at_14:10", 1, false },
	{ "O change over in 1 h by the clock", "utc:2611231405 " NK_NEXT77, "2 2",
	  "shows=Next:_key_77_at_15:05", 2, false },
	{ "O the choices wrap back to by hand", "utc:2611231405 " NK_NEXT77, "2 2 2 2 2",
	  "shows=Next:_key_77,_by_hand", 5, false },
	{ "O stop managing asks first", NK_ON, "6", "shows=Turn_off_OTAR? hides=OTAR_off", 1, false },
	{ "O stop managing", NK_ON, "6 ok", "toast=OTAR_off shows=OTAR_off", 2, false },
	{ "O back keeps the keys managed", NK_ON, "6 back",
	  "shows=In_use:_key_1,_keyset_1 hides=OTAR_off hides=Turn_off_OTAR?", 2, false },
	// Net (otar.md 58.1): Tools > Net, Tools' 0. The simulator's Start a net counts random presses down and ends with
	// the net:full token, then asks for the net PIN, typed twice; its key's fingerprint is AB12CD; a join that ends
	// Stored makes this radio (9996543) a member of net 1A2B under net control 9991234
#define PIN8		"1 2 3 4 5 6 7 8"
#define PIN_TWICE	PIN8 " ok " PIN8 " ok"
#define NET_STARTED	NET_OPEN " 1 net:full " PIN_TWICE
#define NET_JOINED	NET_OPEN " 2 kf:full kf:peer ok kf:peer back"
// Net control 1 managing the keys of the sim's AES channels (5 and 7 made AES: chkind), for Move the net
#define MV_NC		"chkind:5,aes chkind:7,aes aeschan " NK_OPEN_AT " ok back 1 net:full " PIN_TWICE
	{ "O net: not in one", "", NET_OPEN,
	  "screen=net shows=Not_in_a_net shows=No_key_pair_yet shows=Start_a_net shows=Join_a_net", 3, false },
	{ "O start a net asks for random presses", NET_OPEN, "1", "screen=net shows=Press_keys_at_random:_12", 1, false },
	{ "O start a net: random presses count down", NET_OPEN " 1", "1 2 3 4 5",
	  "screen=net shows=Press_keys_at_random", 5, false },
	// Then its PIN (otar.md 58.3): 8 digits, typed twice
	{ "O start a net asks for its PIN", NET_OPEN " 1 1 2 3", "net:full", "screen=net-pin shows=New_PIN shows=8_digits",
	  0, false },
	{ "O start a net", NET_OPEN " 1 net:full", PIN_TWICE,
	  "screen=net toast=Net_PIN_set shows=Net_1A2B:_net_control_1 shows=This_radio:_AB12CD shows=Roster", 18, false },
	{ "O a PIN typed differently twice isn't set", NET_OPEN " 1 net:full", PIN8 " ok 1 2 3 4 5 6 7 9 ok",
	  "screen=net-pin toast=Not_the_same", 18, false },
	{ "O 7 digits are no net PIN", NET_OPEN " 1 net:full", "1 2 3 4 5 6 7 ok",
	  "screen=net-pin toast=The_net_PIN_has_8_digits", 8, false },
	{ "O back on the PIN leaves the net without one", NET_OPEN " 1 net:full", "back", "screen=net shows=Net_1A2B", 1,
	  false },
	{ "O the net control is its roster's first", NET_STARTED, "1",
	  "screen=net-members shows=Add_to_roster shows=9996543_NC1", 1, false },
	// The roster's hint on a net control: OK opens a member (Edit name and the rest); on a member OK does nothing
	{ "O a net control's roster says OK edits", NET_STARTED, "1", "screen=net-members shows=OK_edit", 1, false },
	{ "O a member's roster says Back alone", NET_JOINED, "1",
	  "screen=net-members hides=OK_edit hides=Add_to_roster shows=Back", 1, false },
	{ "O join a net is key fill's receiver", NET_OPEN, "2", "screen=key-fill shows=Press_keys_at_random", 1, false },
	{ "O joined: a member, the net control in the roster", NET_JOINED, "1",
	  "screen=net-members shows=9991234_NC1 shows=9996543", 1, false },
	{ "O a member's net: Roster, Request rekey", NET_JOINED, "1 back",
	  "screen=net shows=Roster shows=Request_rekey hides=Add_to_roster hides=Rekey_status", 2, false },
	// A member with key updates off (the sim's view) is told it has no key and what helps (otar.md 39)
	{ "O a member without its key is told", NET_JOINED, "1 back", "screen=net shows=No_key:_request_rekey", 2, false },
	// ... and This radio > Turn on OTAR on a channel whose key is gone: the request's outcome, by a toast and in the body
	{ "O a member's turn on OTAR says what came of it", NET_JOINED " aeschanlost 4", "ok",
	  "screen=net-keys toast=Requesting_rekey shows=Requesting_rekey", 1, false },
	// Leave the net wipes the key pair: it asks first, and only a held OK says yes (ui.md 2.6). Up from the first row
	// is Leave the net, and "up, OK, OK" left a net twice (after a join the focus is on row 2: up twice)
	{ "O leaving the net asks first", NET_JOINED, "5", "toast=none screen=net shows=Leave_the_net?",
	  1, false },
	{ "O a press of OK doesn't leave the net", NET_JOINED, "5 ok",
	  "toast=Hold_OK_yes screen=net shows=Leave_the_net? hides=Not_in_a_net", 2, false },
	{ "O up, OK, OK doesn't leave the net", NET_JOINED " up", "up up up up ok ok ok",
	  "toast=Hold_OK_yes screen=net shows=Leave_the_net? hides=Not_in_a_net", 7, false },
	{ "O a digit doesn't leave the net", NET_JOINED, "5 5 1", "toast=none shows=Leave_the_net? hides=Not_in_a_net", 3,
	  false },
	{ "O a member leaves the net", NET_JOINED, "5 long:ok", "toast=Left_the_net shows=Not_in_a_net", 2, false },
	{ "O back keeps the net", NET_JOINED, "5 back", "toast=none shows=Net_1A2B:_member hides=Leave_the_net?", 2, false },
	{ "O back after a press of OK keeps the net", NET_JOINED, "5 ok back",
	  "shows=Net_1A2B:_member hides=Leave_the_net?", 3, false },
	// A take over to answer (otar.md 10, 58.1): a screen of its own over whatever is open, when it comes. Accept revokes
	// a net control for good: a held OK. Back refuses. Keys in its first second answer nothing
#define NET_PEND	NET_JOINED " netpend wait:1500"
	{ "O a take over shows itself", NET_JOINED, "netpend",
	  "screen=net-takeover shows=NC_2_says_NC_1_is_lost shows=NC_2_takes_over?", 0, false },
	{ "O ... over another screen", NET_JOINED " 1", "netpend", "screen=net-takeover", 0, false },
	{ "O ... and over Home", NET_JOINED " long:back", "netpend", "screen=net-takeover", 0, false },
	{ "O a key in its first second answers nothing", NET_JOINED " netpend", "back", "screen=net-takeover toast=none",
	  1, false },
	{ "O a press of OK doesn't accept the take over", NET_PEND, "ok",
	  "toast=Hold_OK_accept screen=net-takeover", 1, false },
	{ "O a digit doesn't accept the take over", NET_PEND, "8 1", "toast=none screen=net-takeover", 2, false },
	{ "O the take over accepted", NET_PEND, "long:ok", "toast=Take_over_accepted screen=net", 1, false },
	{ "O ... and the lost net control revoked", NET_PEND " long:ok", "1", "screen=net-members shows=revoked", 1,
	  false },
	// A roster write under way: nothing is accepted, the toast says so and the take over still waits
	{ "O the take over not accepted while the roster is written", NET_PEND " netbusy", "long:ok",
	  "toast=Busy_saving screen=net-takeover", 1, false },
	{ "O ... accepted once the write is done", NET_PEND " netbusy long:ok netidle", "long:ok",
	  "toast=Take_over_accepted", 1, false },
	{ "O back refuses the take over", NET_PEND, "back", "toast=Take_over_refused screen=net", 1, false },
	{ "O ... and the net control stays after a refusal", NET_PEND " back", "1", "screen=net-members hides=revoked",
	  1, false },
	{ "O a take over left by long Back comes back", NET_PEND, "long:back wait:500", "screen=net-takeover", 1, false },
	// Take over on net control 2 (netnc2: this radio, joined, made net control 2): row 8. It names the net control it
	// revokes and takes a held OK
#define NET_NC2		NET_JOINED " netnc2"
	{ "O take over asks first", NET_NC2, "8", "toast=none screen=net shows=Take_over?_NC_1", 1, false },
	{ "O a press of OK doesn't take over", NET_NC2, "8 ok", "toast=Hold_OK_yes shows=Take_over?_NC_1", 2, false },
	{ "O ... and net control 1 stays", NET_NC2 " 8 ok back", "1", "screen=net-members hides=revoked", 1, false },
	{ "O a digit doesn't take over", NET_NC2, "8 8 1", "toast=none shows=Take_over?_NC_1", 3, false },
	{ "O take over", NET_NC2, "8 long:ok", "toast=Take_over_sent hides=Take_over?", 2, false },
	{ "O ... and net control 1 revoked", NET_NC2 " 8 long:ok", "1", "screen=net-members shows=revoked", 1, false },
	{ "O back keeps net control 1", NET_NC2 " 8 back", "1", "screen=net-members hides=revoked", 1, false },
	{ "O no higher net control left to take over from", NET_NC2 " 8 long:ok", "8",
	  "toast=No_higher_net_control hides=Take_over?", 1, false },
	{ "O the senior net control has no one to take over from", NET_STARTED, "8", "toast=No_higher_net_control", 1,
	  false },
	// Ranks are set by the best-ranked net control not removed (otar.md 10): net control 2 only after its take over,
	// and then the ranks below its own (found in review: after a take over nobody could set a rank)
	{ "O net control 2 doesn't set ranks under net control 1", NET_NC2 " 1 down ok", "2",
	  "toast=Only_the_senior_net_control hides=Rank:_NC", 1, false },
	{ "O net control 2 sets ranks after its take over", NET_NC2 " 8 long:ok 1 down ok", "2",
	  "toast=none shows=Rank:_NC_3?", 1, false },
	{ "O ... and never its own rank", NET_NC2 " 8 long:ok 1 down ok 2", "up up",
	  "toast=none shows=Rank:_member?", 2, false },
	// The net's channel (otar.md 7.8): the one the radio joined on (the simulator's NET CH) until net control 1 sets
	// another, in Policy (58.2); a member's Net policy shows it. Tuned away from it, the Net screen says where the net is
	{ "O a member's net channel", NET_JOINED, "3", "screen=net-policy shows=Net_channel shows=NET_CH", 1, false },
	{ "O a member doesn't set the net channel", NET_JOINED " 3", "1", "toast=Set_by_the_net_control", 1, false },
	{ "O away from the net channel", NET_JOINED, "netaway", "shows=The_net_is_on_NET_CH", 0, false },
	{ "O asking for keys away from the net channel", NET_JOINED " nethello", "netaway",
	  "shows=The_net_is_on_NET_CH", 0, false },
	// Off it for long (otar.md 35): nothing on Home, no banner and no mark (the radio hops back to it on schedule for
	// rekeys, otar.md 44; both dropped 2026-12-12)
	{ "O off the net channel: Home shows nothing", NET_JOINED " long:back", "netaway wait:20000",
	  "screen=home hides=OFF_NET hides=NET? hides=Off_the_net_channel", 0, false },
	{ "O on the net channel: no mark", NET_JOINED, "long:back", "screen=home hides=OFF_NET", 1, false },
	{ "O asking for keys on the net channel", NET_JOINED, "nethello",
	  "shows=Requesting_rekey hides=The_net_is_on", 0, false },
	// Policy (otar.md 58.2, 58.3): the net PIN first, once per visit
	{ "O policy asks for the net PIN", "aeschan " NET_STARTED " 6", "1", "screen=net-pin shows=Type_the_net_PIN", 1,
	  false },
	{ "O net channel asks first", "aeschan " NET_STARTED " 6", "1 " PIN8 " ok",
	  "toast=none screen=net-policy shows=Make_COUNTY_DMR_the", 10, false },
	{ "O net channel set", "aeschan " NET_STARTED " 6", "1 " PIN8 " ok ok",
	  "toast=Telling_every_member shows=Channel:_sending,_0_sent", 11, false },
	{ "O back keeps the net channel", "aeschan " NET_STARTED " 6 1 " PIN8 " ok", "back",
	  "toast=none hides=Make_COUNTY_DMR_the shows=NET_CH", 1, false },
	{ "O the PIN is asked once per visit", "aeschan " NET_STARTED " 6 1 " PIN8 " ok back", "2",
	  "screen=net-policy shows=Rekey_every:", 1, false },
	{ "O ... and again after leaving Policy", "aeschan " NET_STARTED " 6 1 " PIN8 " ok back back 6", "1",
	  "screen=net-pin", 1, false },
	{ "O a wrong net PIN changes nothing", NET_STARTED " 6 1", "8 7 6 5 4 3 2 1 ok",
	  "screen=net-pin toast=Wrong_PIN", 9, false },
	{ "O after 5 wrong PINs a wait", NET_STARTED " 6 1 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok "
	  "8 7 6 5 4 3 2 1 ok", "8 7 6 5 4 3 2 1 ok", "screen=net-pin toast=Wrong_PIN._Wait_30_s", 9, false },
	{ "O ... and the right one waits too", NET_STARTED " 6 1 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok "
	  "8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok", PIN8 " ok", "screen=net-pin toast=Wait_", 9, false },
	{ "O back on the net PIN changes nothing", NET_STARTED " 6 1", "back", "screen=net-policy toast=none", 1, false },
	{ "O net channel needs DMR", "dlmode:p25 " NET_STARTED " 6", "1 " PIN8 " ok", "toast=Needs_a_DMR_channel", 10,
	  false },
	{ "O a switch flips with OK", NET_STARTED " 6", "4 " PIN8 " ok",
	  "toast=Telling_every_member shows=Policy:_sending", 10, false },
	{ "O the changeover asks with Up/Down", NET_STARTED " 6", "3 " PIN8 " ok",
	  "toast=none shows=Changeover:_in_1_h?", 10, false },
	{ "O a backup's policy is read only", NET_NC2 " 6", "2", "screen=net-policy toast=Only_the_senior_net_control", 1,
	  false },
	{ "O change PIN asks the old one first", NET_STARTED " 6", "8", "screen=net-pin shows=Old_PIN", 1, false },
	{ "O change PIN", NET_STARTED " 6", "8 " PIN8 " ok 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok",
	  "screen=net-policy toast=Net_PIN_set", 28, false },
	{ "O ... the new PIN opens Policy", NET_STARTED " 6 8 " PIN8 " ok 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok back 6",
	  "2 8 7 6 5 4 3 2 1 ok", "screen=net-policy shows=Rekey_every:", 10, false },
	{ "O ... and the old one no longer", NET_STARTED " 6 8 " PIN8 " ok 8 7 6 5 4 3 2 1 ok 8 7 6 5 4 3 2 1 ok back 6",
	  "2 " PIN8 " ok", "screen=net-pin toast=Wrong_PIN", 10, false },
	// A net an older build started has no PIN: its senior net control sets one the first time it opens Policy
	{ "O a net without a PIN asks for one at Policy", NET_OPEN " 1 net:full back", "6",
	  "screen=net-pin shows=New_PIN", 1, false },
	{ "O ... and Policy opens once it is set", NET_OPEN " 1 net:full back", "6 " PIN_TWICE,
	  "screen=net-policy toast=Net_PIN_set", 19, false },
	// A member's Net policy (58.2): the net's rules, read only
	{ "O a member's net policy shows the net's rules", NET_JOINED " netpolicy:5", "3",
	  "screen=net-policy shows=Remote_zeroize shows=Off shows=Remote_silence", 1, false },
	// Lone worker and survival mode for the whole net (58.6): the senior net control's rows 0 and the last
	{ "O lone worker asks with Up/Down", NET_STARTED " 6", "0 " PIN8 " ok", "toast=none shows=Lone_worker:_5_min?", 10,
	  false },
	{ "O lone worker set for the net", NET_STARTED " 6", "0 " PIN8 " ok up ok",
	  "toast=Telling_every_member shows=Policy:_sending", 12, false },
	{ "O survival mode asks with Up/Down", "utc:2611231405 " NET_STARTED " 6 2 " PIN8 " ok down down ok up up up up", "ok", "toast=none shows=Survival_mode:_On?", 1, false },
	{ "O survival mode set for the net", "utc:2611231405 " NET_STARTED " 6 2 " PIN8 " ok down down ok up up up up", "ok up ok", "toast=Telling_every_member", 3, false },
	{ "O a backup can't set lone worker", NET_NC2 " 6", "0", "toast=Only_the_senior_net_control", 1, false },
	{ "O a member sees the net's lone worker", NET_JOINED " netopts:3,2 3", "up up up up",
	  "screen=net-policy focus=Lone_worker shows=15_min", 4, false },
	{ "O a member sees the net's survival mode", NET_JOINED " netopts:3,2 3", "up up up",
	  "focus=Survival_mode shows=Low_batt", 3, false },
	{ "O a member's lone worker row is read only", NET_JOINED " netopts:3,2 3 up up up up", "ok",
	  "toast=Set_by_the_net_control", 1, false },
	{ "O the radio's own, by default", NET_JOINED " 3", "up up up", "focus=Survival_mode shows=Own", 3, false },
	// Net data on a repeater's other slot (otar.md 60): the senior net control's last row, off by default; on only once
	// every member's build can take it
	{ "W net data is on the voice slot by default", NET_STARTED " 6", "up up", "focus=Net_data shows=Voice_slot", 2,
	  false },
	{ "W net data refused while a member's build can't", "dslotmiss:2 " NET_STARTED " 6", "up up ok " PIN8 " ok",
	  "toast=2_members_need_a_newer_build focus=Net_data hides=Other_slot", 12, false },
	{ "W net data to the other slot", NET_STARTED " 6", "up up ok " PIN8 " ok",
	  "toast=Telling_every_member shows=Other_slot shows=Policy:_sending", 12, false },
	{ "W net data back to the voice slot", NET_STARTED " 6 up up ok " PIN8 " ok", "ok",
	  "toast=Telling_every_member shows=Voice_slot", 1, false },
	{ "W a member sees the net's data slot", NET_JOINED " netpolicy:16 3", "up up",
	  "focus=Net_data shows=Other_slot", 2, false },
	{ "W a member's net data row is read only", NET_JOINED " 3 up up", "ok", "toast=Set_by_the_net_control", 1, false },
	// Remote stun (otar.md 65.5): the last row, on by default; the senior net control turns it off for the net, a
	// member sees it read only (before 65 Remote silence decided a stun too)
	{ "O remote stun is on by default", NET_STARTED " 6", "up", "focus=Remote_stun shows=On", 1, false },
	{ "O remote stun turned off for the net", NET_STARTED " 6", "up ok " PIN8 " ok",
	  "toast=Telling_every_member focus=Remote_stun shows=Off shows=Policy:_sending", 11, false },
	{ "O a member sees the net's remote stun", NET_JOINED " netpolicy:32 3", "up", "focus=Remote_stun shows=Off", 1,
	  false },
	{ "O a member's remote stun row is read only", NET_JOINED " 3 up", "ok", "toast=Set_by_the_net", 1, false },
	// Move the net (otar.md 7.13): net control 1 picks an AES channel on the net's keys (the sim's chkind:n,aes ones),
	// OK asks first; a member's radio goes there and says so, or says it has none
	{ "O move the net lists the AES channels", MV_NC, "5",
	  "screen=net-go shows=Metro_DMR shows=North_link hides=COUNTY_DMR", 1, false },
	{ "O move the net asks first", MV_NC, "5 ok",
	  "toast=none screen=net shows=Move_the_net_to_Metro", 2, false },
	{ "O move the net goes", MV_NC, "5 ok ok", "toast=Moving_the_net shows=Move:_telling,_0_moved", 3, false },
	{ "O the net's channel after a move", MV_NC " 5 ok ok", "6", "screen=net-policy shows=Metro_DMR", 1, false },
	{ "O the net's channel isn't offered", MV_NC " 5 ok ok", "5",
	  "screen=net-go hides=Metro_DMR shows=North_link", 1, false },
	{ "O back keeps the net where it is", MV_NC " 5 ok", "back", "toast=none hides=Move_the_net_to", 1, false },
	{ "O move the net needs managed keys", NET_STARTED, "5", "toast=Turn_on_OTAR_first screen=net", 1, false },
	{ "O a member can't move the net", NET_JOINED, "", "screen=net hides=Move_net", 0, false },
	{ "O a member goes where the net moved", "chkind:5,aes " NET_JOINED, "netmoved:5",
	  "shows=Net_moved_to_Net_there shows=Metro_DMR", 0, false },
	{ "O a member with no channel there stays", NET_JOINED, "netmoved:0",
	  "shows=Net_moved_to_Net_there shows=No_AES_channel_here", 0, false },
	// The banner stays until Back (a channel changed from afar is not to miss: found on the bench, 8 s went unseen)
	{ "O the net moved banner stays", NET_JOINED " netmoved:0", "wait:30000",
	  "shows=Net_moved_to_Net_there shows=No_AES_channel_here", 0, false },
	{ "O back hides the net moved banner", NET_JOINED " netmoved:0", "back", "hides=Net_moved_to", 1, false },
	// A member asks its net control for keys (HELLO, otar.md 9); the sim's net control answers at once
	{ "O a member requests keys", NET_JOINED, "2", "screen=net shows=Key_up_to_date", 1, false },
	// Add to roster, the roster's first row (58.1): the member's DMR ID typed there, then key fill
	{ "O add a member", NET_STARTED, "1 ok 4 6 7 5 8 1 0 ok", "screen=key-fill shows=Press_keys", 10, false },
	{ "O the added member in the roster", NET_STARTED " 1 ok 4 6 7 5 8 1 0 ok kf:full kf:peer ok kf:peer back", "",
	  "screen=net-members shows=4675810", 0, false },
	{ "O add a member: Back takes a digit, then leaves the entry", NET_STARTED " 1 ok 4 6", "back back back",
	  "screen=net-members hides=Member's_DMR_ID", 3, false },
	{ "O leave the net", NET_STARTED, "up up up up up ok long:ok", "toast=Left_the_net shows=Not_in_a_net", 7, false },
	{ "O up, OK, OK doesn't leave the net control's net", NET_STARTED, "up up up up up ok ok ok",
	  "toast=Hold_OK_yes shows=Leave_the_net? hides=Not_in_a_net", 8, false },
	// The rest of otar.md 9 and 7.4: the rekey schedule, TIME, INVENTORY
	// Rekey every asks first, with the choice OK sets: Up or Down steps it (each press of the row used to set the next
	// choice, so a stray digit changed the schedule). In Policy, after the PIN
#define NC_SCHED	"utc:2611231405 " NET_STARTED " 6 2 " PIN8 " ok"
	{ "O rekey every asks first", "utc:2611231405 " NET_STARTED " 6", "2 " PIN8 " ok",
	  "toast=none screen=net-policy shows=Rekey_every:_1_hour?", 10, false },
	{ "O a digit doesn't set the schedule", NC_SCHED, "2 2 1", "toast=none shows=Rekey_every:_1_hour?", 3, false },
	{ "O back keeps the schedule", NC_SCHED, "up back", "toast=none screen=net-policy hides=Rekey_every: hides=6_hours",
	  2, false },
	{ "O rekey every needs a clock", NET_STARTED " 6 2 " PIN8 " ok", "ok", "toast=No_clock", 1, false },
	{ "O rekey every hour", NC_SCHED, "ok back", "screen=net shows=Next_rekey:", 2, false },
	{ "O rekey every 6 hours", NC_SCHED, "up", "shows=Rekey_every:_6_hours?", 1, false },
	{ "O ... set with OK", NC_SCHED, "up ok", "shows=6_hours hides=Rekey_every:", 2, false },
	{ "O rekey every 12 hours", NC_SCHED, "down down ok", "shows=12_hours", 3, false },
	{ "O rekey every: the choices wrap back to off", NC_SCHED, "up up up up up up", "shows=Rekey_every:_Off?", 6,
	  false },
	{ "O rekey every 30 days", NC_SCHED, "up up up up up ok back", "shows=2026-12-23", 7, false },
	{ "O the schedule turned off again", NC_SCHED " ok", "2 up up up up up ok back", "hides=Next_rekey:", 8, false },
	// A schedule that is due and held back by a next key not changed over (otar.md 32) says so, in place of the date
	{ "O a due rekey that waits for the change over", NC_SCHED " ok back", "netheld",
	  "shows=Rekey_due: hides=Next_rekey:", 0, false },
	// Send (58.1): the roster, the time
	{ "O send is a net control's row 4", NET_STARTED, "4", "screen=net-send shows=Send_roster shows=Send_the_time", 1,
	  false },
	{ "O send the time needs GPS", "aeschan " NET_STARTED, "4 2", "toast=No_GPS_time_to_send", 2, false },
	{ "O send the time", "utc:2611231405 aeschan " NET_STARTED, "4 2", "toast=Sending_the_time", 2, false },
	{ "O send the roster", NET_STARTED, "4 1", "toast=Sending_the_roster shows=Roster:_sending,_0_sent", 2, false },
	{ "O send the time: how many took it", "utc:2611231405 " NET_STARTED, "4 2",
	  "toast=Sending_the_time shows=Time:_1_delivered", 2, false },
	{ "O a member's This radio: change over now, the clock, stop", "aeschan " NET_JOINED " 4", "ok down down",
	  "screen=net-keys hides=Drop_the_next_key hides=Next_key:", 3, false },
	// ... and no Turn off OTAR while in a net: the net decides, and key updates would start again on its channel
	{ "O a member's This radio: two rows, Change over now first", "aeschan " NET_JOINED " 4 ok", "",
	  "shows=Change_over_now hides=Turn_off_OTAR", 0, false },
	// Rekeying (otar.md 9): the net control's Rekey screen. NET_ADDED: this radio manages the AES channel's keys (key 1),
	// runs net 1A2B and added 4675810; the simulator's rekey sends key 2, rk:ack is the next member's ACK
#define NET_ADDED	"aeschan " NK_OPEN_AT " ok back 1 net:full " PIN_TWICE " 1 ok 4 6 7 5 8 1 0 ok kf:full kf:peer ok " \
			"kf:peer back back"
	// A net control in a net has no Turn off OTAR either: turned on again its keysets would start under the members'
	{ "O a net control's This radio: no Turn off OTAR", NET_ADDED " 7 ok", "", "shows=Next_key hides=Turn_off_OTAR", 0,
	  false },
	{ "O the changeover: in 5 min first", NET_STARTED, "3", "screen=net-rekey shows=Changeover:_in_5_min", 1,
	  false },
	{ "O the changeover is the policy's", "utc:2611231405 " NET_STARTED " 6 3 " PIN8 " ok ok back", "3",
	  "screen=net-rekey shows=Changeover:_in_1_h", 1, false },
	{ "O rekey: the change over by the clock", "utc:2611231405 " NET_ADDED, "3 1",
	  "screen=net-status shows=Changeover_at_14:10", 2, false },
	{ "O rekey: the change over by hand", "utc:2611231405 " NET_ADDED " 6 3 " PIN8 " ok up up up ok back", "3 1",
	  "screen=net-status shows=Changeover_by_hand", 2, false },
	{ "O rekey needs the keys managed", NET_STARTED, "3 1", "toast=Turn_on_OTAR_first", 2, false },
	{ "O rekey runs", NET_ADDED, "3 1", "screen=net-status shows=Key_2:_0_of_1_have_it shows=4675810 shows=waiting", 2,
	  false },
	{ "O a member's ACK", NET_ADDED " 3 1", "rk:ack", "shows=Key_2:_1_of_1_have_it shows=OK", 0, false },
	{ "O a member that doesn't answer", NET_ADDED " 3 1", "rk:fail", "shows=no_answer shows=0_of_1", 0, false },
	{ "O a member that refuses the key", NET_ADDED " 3 1", "rk:refuse", "shows=refused shows=0_of_1", 0, false },
	{ "O a second rekey waits for the first", NET_ADDED " 3 1 back", "1", "toast=Rekey_in_progress", 1, false },
	{ "O net status with no rekey", NET_STARTED, "3 2", "screen=net-status shows=No_rekey_in_progress", 2, false },
	// Change over now asks first, with how many members have the key (a stray press changed a net over on air)
	{ "O change over the net asks first", NET_ADDED " 3 1 rk:ack back", "3",
	  "toast=none shows=Change_over_to_key_2? shows=1_of_1_have_it hides=Others_can't_hear", 1, false },
	{ "O change over before every member has it", NET_ADDED " 3 1 back", "3",
	  "toast=none shows=0_of_1_have_it shows=Others_can't_hear_the", 1, false },
	{ "O change over the net", NET_ADDED " 3 1 rk:ack back", "3 long:ok", "toast=Changing_over", 2, false },
	{ "O a press of OK doesn't change the net over", NET_ADDED " 3 1 rk:ack back", "3 ok ok",
	  "toast=Hold_OK_yes shows=Change_over_to_key_2?", 3, false },
	{ "O a digit doesn't say yes to a change over", NET_ADDED " 3 1 rk:ack back", "3 3 1",
	  "toast=none shows=Change_over_to_key_2?", 3, false },
	{ "O back cancels a change over", NET_ADDED " 3 1 rk:ack back", "3 back",
	  "toast=none screen=net-rekey hides=Change_over_to_key", 2, false },
	{ "O change over needs a next key", NET_ADDED " 3", "3", "toast=No_new_key_to_change_over_to", 1, false },
	// Move or cancel the planned change (otar.md 7.9): Rekey's rows 4 and 5 while a rekey runs, its last rows, so no
	// other row moves when a run starts or ends by itself; each asks first
#define RK_OUT		NET_ADDED " 3 1 rk:ack back"
#define RK_OUT_1H	"utc:2611231405 " NET_ADDED " 6 3 " PIN8 " ok ok back 3 1 rk:ack back"
	{ "O move and cancel are listed while a rekey runs", RK_OUT, "up", "screen=net-rekey shows=Cancel_rekey", 1, false },
	{ "O ... and not without one", NET_ADDED " 3", "", "screen=net-rekey hides=Move_changeover hides=Cancel_rekey", 0,
	  false },
	{ "O move the change asks first", RK_OUT_1H, "4", "toast=none shows=Key_2:_changeover_in_1 shows=is_told", 1,
	  false },
	{ "O move the change", RK_OUT_1H, "4 ok 2", "screen=net-status shows=Key_2:_0_of_1_have_it shows=Changeover_at_15:05",
	  3, false },
	{ "O move the change by the clock needs one", RK_OUT, "4 ok", "toast=No_clock", 2, false },
	// The key switch by the clock and the clock gone (a restart without GPS): the Net screen says it waits (the
	// review of 2026-11-29, O1); with the clock it doesn't
	{ "O a switch by the clock without a clock is said", "utc:2611231405 " RK_OUT " back noutc", "",
	  "screen=net shows=Waiting_for_a_clock", 0, false },
	{ "O ... not with a clock", "utc:2611231405 " RK_OUT " back", "", "screen=net hides=Waiting_for_a_clock", 0, false },
	{ "O back keeps the change", RK_OUT, "4 back", "toast=none screen=net-rekey hides=changeover_in", 2, false },
	{ "O cancel the change asks first", RK_OUT, "5", "toast=none shows=Key_2:_cancel_it?", 1, false },
	{ "O a digit doesn't say yes to a cancel", RK_OUT, "5 9 1", "toast=none shows=cancel_it?", 3, false },
	{ "O cancel the change", RK_OUT, "5 ok", "toast=Telling_every_member", 2, false },
	{ "O a cancelled change in net status", RK_OUT " 5 ok", "2", "screen=net-status shows=Key_2_cancelled:_0_of_1", 1,
	  false },
	{ "O a member drops it", RK_OUT " 5 ok 2", "rk:ack", "shows=cancelled:_1_of_1", 0, false },
	{ "O a cancelled change can't be changed over", RK_OUT " 5 ok", "3", "toast=No_new_key_to_change_over_to", 1,
	  false },
	// A new key going out moves no row of Net: Roll call is row 2 with it and without it
	{ "O rows stay when a new key goes out", RK_OUT " back", "2", "screen=net-rollcall", 1, false },
	// Roll call (otar.md 30): a net control's row 2; the Roll call screen, each member's answer; rc:ok and the others
	// are the answer of the member asked
	{ "O roll call is a net control's row 2", NET_STARTED, "down", "screen=net shows=Roll_call", 1, false },
	{ "O a member has no roll call", NET_JOINED, "", "screen=net hides=Roll_call", 0, false },
	{ "O roll call with no member", NET_STARTED, "2", "toast=No_members screen=net", 1, false },
	{ "O roll call", NET_ADDED, "2",
	  "screen=net-rollcall shows=Roll_call shows=4675810 shows=asking... shows=0_of_1_OK,_checking", 1, false },
	{ "O a member OK", NET_ADDED " 2", "rc:ok", "shows=4675810 shows=1_of_1_OK hides=checking hides=key_1", 0, false },
	{ "O a member OK with the next key", NET_ADDED " 2", "rc:next", "shows=OK,_next_2 shows=1_of_1_OK", 0, false },
	{ "O a member behind", NET_ADDED " 2", "rc:behind", "shows=behind:_0 shows=4675810 shows=0_of_1_OK", 0, false },
	{ "O a member with another key", NET_ADDED " 2", "rc:other", "shows=other_key:_1 shows=4675810", 0, false },
	{ "O a member with no keys", NET_ADDED " 2", "rc:nokeys", "shows=no_keys", 0, false },
	{ "O a member far behind", NET_ADDED " 2", "rc:rejoin", "shows=must_join_again shows=4675810", 0, false },
	{ "O a member that doesn't answer the check", NET_ADDED " 2", "rc:none", "shows=no_answer shows=0_of_1_OK", 0,
	  false },
	{ "O back leaves the check running", NET_ADDED " 2 back", "2", "screen=net-rollcall shows=asking...", 1, false },
	{ "O a finished check starts again", NET_ADDED " 2 rc:ok back", "2",
	  "screen=net-rollcall shows=asking... shows=0_of_1_OK", 1, false },
	{ "O roll call during a rekey", NET_ADDED " 3 1 back back", "2", "screen=net-rollcall shows=4675810", 1, false },
	// A member's page (otar.md 58.1, 29): Roster > the member (row 3: Add to roster, this radio, then it)
#define NET_MEM		NET_ADDED " 1 down down ok"
// The member page's rows (otar.md 58.1): with key expiry (46) its two rows follow Role and the rest move down two;
// past row 9 a row has no digit (row 10 is 0), so the last rows are reached by Up from the first
#if CONFIG_OTAR_EXPIRY
#define NM_LOC_D	"5"
#define NM_SIL_D	"6"
#define NM_ZZ_D		"7"
#define NM_REM_D	"8"
#define NM_INV_D	"9"
#define NM_SAN_D	"0"
#define NM_SREV_D	"up up up up up up ok"
#define NM_STUN_D	"up up up up up ok"
#define NM_KILL_D	"up up up up ok"	// Kill (otar.md 65.3): fourth from the end
#define NM_DOWN_LOC	"down down down down"	// from Name to Locate
#else
#define NM_LOC_D	"3"
#define NM_SIL_D	"4"
#define NM_ZZ_D		"5"
#define NM_REM_D	"6"
#define NM_INV_D	"7"
#define NM_SAN_D	"8"
#define NM_SREV_D	"9"
#define NM_STUN_D	"0"
#define NM_KILL_D	"up up up up ok"
#define NM_DOWN_LOC	"down down"
#endif
	{ "O a member's page", NET_ADDED " 1", "down down ok", "screen=net-member shows=Name shows=Role shows=member", 3,
	  false },
	// Role asks first, with the rank OK sends: Up or Down steps it (each press of the row used to send the next rank)
	{ "O rank asks first", NET_MEM, "2", "toast=none shows=Rank:_NC_2? shows=member", 1, false },
	{ "O a member made net control 2", NET_MEM, "2 ok", "toast=Rank_sent_to_the_net shows=NC_2", 2, false },
	{ "O the rank stepped before OK", NET_MEM, "2 up", "toast=none shows=Rank:_NC_3? shows=member", 2, false },
	{ "O a member made net control 3", NET_MEM, "2 down ok", "toast=Rank_sent_to_the_net shows=NC_3 hides=Rank:_NC", 3,
	  false },
	{ "O a digit doesn't send a rank", NET_MEM, "2 2 2", "toast=none shows=Rank:_NC_2? shows=member", 3, false },
	{ "O back keeps the rank", NET_MEM, "2 back", "toast=none shows=member hides=Rank:_NC", 2, false },
	{ "O a net control made a member again", NET_MEM " 2 ok", "2 up up ok",
	  "toast=Rank_sent_to_the_net shows=member hides=NC_2", 4, false },
	// Back from a member returns to the roster (the screens were deeper than the screen stack, and Back from a member
	// skipped it: found on the bench)
	{ "O back from a member is the roster", NET_MEM, "back", "screen=net-members", 1, false },
	// Members' names (otar.md 45): a member is its DMR ID until named. Name, the first row, on the text screen; OK sends
	// it to the net, and every list names it. An empty name is the DMR ID again; Back on an empty field keeps the name.
	// The senior net control alone names, from the roster, Rekey status or Roll call
	{ "O a member's first row is Name", NET_ADDED " 1 down down", "ok",
	  "screen=net-member shows=Name shows=4675810 shows=Role", 1, false },
	// ... seen with the answers above the rows (its key, silence, location): a last row went below a radio's screen on the bench
	{ "O name stays on screen under the answers", NET_MEM " " NM_INV_D " " NM_SIL_D " " NM_LOC_D " loc:pos back back", "ok",
	  "screen=net-member shows=Silence:_On shows=Name", 1, false },
	{ "O name is the text screen", NET_MEM, "1", "screen=text", 1, false },
	{ "O a member named", NET_MEM, "1 2 3 4 ok", "screen=net-member toast=Name_sent_to_the_net shows=ADG", 5, false },
	{ "O a space typed last isn't kept", NET_MEM, "1 2 3 0 ok", "screen=net-member toast=Name_sent_to_the_net shows=AD",
	  5, false },
	{ "O the location screen names it", NET_MEM " 1 2 3 4 ok", NM_LOC_D, "screen=net-location shows=ADG hides=4675810", 1,
	  false },
	{ "O punctuation isn't a name", NET_MEM, "1 2 1 ok",
	  "screen=net-member toast=Letters,_digits,_space_only shows=4675810", 4, false },
	{ "O the roster names it", NET_MEM " 1 2 3 4 ok", "back", "screen=net-members shows=ADG hides=4675810", 1, false },
	{ "O name starts from its name", NET_MEM " 1 2 3 4 ok", "1", "screen=text shows=ADG", 1, false },
	{ "O an empty name is its DMR ID again", NET_MEM " 1 2 3 4 ok", "1 back back back ok back",
	  "screen=net-members shows=4675810 hides=ADG", 6, false },
	{ "O back on an empty name keeps it", NET_MEM, "1 back", "screen=net-member toast=none shows=4675810", 2, false },
	{ "O the net control names itself", NET_ADDED " 1", "down ok 1 6 3 8 ok back",
	  "screen=net-members shows=MDT_NC1 hides=9996543", 8, false },
	{ "O a backup net control doesn't name", NET_NC2 " 1", "down ok 1",
	  "screen=net-member toast=Only_the_senior_net_control", 3, false },
	{ "O a name edited from Rekey status", NET_ADDED " 3 1", "ok 1 2 3 4 ok back",
	  "screen=net-status shows=ADG hides=4675810", 7, false },
	{ "O a name edited from Roll call", NET_ADDED " 2", "ok 1 2 3 4 ok back",
	  "screen=net-rollcall shows=ADG hides=4675810", 7, false },
	// Remove from roster (a revoke), Zeroize, Sanitize and Silent revoke: a held OK says yes (ui.md 2.6). A revoked radio
	// is sent no wipe, so Remove's question says to zeroize a lost radio first
	{ "O remove asks first", NET_MEM, NM_REM_D, "toast=none shows=Revoke_for_good? hides=revoked", 1, false },
	{ "O remove says to zeroize a lost radio first", NET_MEM, NM_REM_D, "shows=zeroize_first", 1, false },
	{ "O a press of OK doesn't remove", NET_MEM, NM_REM_D " ok ok", "toast=Hold_OK_yes shows=Revoke_for_good? hides=revoked", 3,
	  false },
	{ "O a member removed", NET_MEM, NM_REM_D " long:ok", "toast=Revoked:_rekey shows=revoked", 2, false },
	// ... and its screen says it stays out until it joins again, also once the toast has gone
	{ "O a removed member must join again", NET_MEM " " NM_REM_D " long:ok", "wait:6000", "toast=none shows=Must_join_again", 0,
	  false },
	{ "O a member not removed: no such line", NET_ADDED " 1 down down", "ok", "hides=Must_join", 1, false },
	{ "O a member removed during a rekey", NET_ADDED " 3 1 back back 1 down down ok", NM_REM_D " long:ok",
	  "toast=Revoked:_cancel_the_rekey shows=revoked", 2, false },
	{ "O back keeps the member", NET_MEM, NM_REM_D " back", "toast=none hides=Revoke_for hides=revoked", 2, false },
	{ "O zeroize asks first", NET_MEM, NM_ZZ_D, "toast=none shows=Zeroize_its_keys? hides=Zeroize:", 1, false },
	{ "O a digit never says yes to a zeroize", NET_MEM, NM_ZZ_D " " NM_ZZ_D, "toast=none shows=Zeroize_its_keys? hides=Zeroize:", 2,
	  false },
	{ "O a press of OK doesn't send a zeroize", NET_MEM, NM_ZZ_D " ok ok",
	  "toast=Hold_OK_yes shows=Zeroize_its_keys? hides=Zeroize:", 3, false },
	{ "O a zeroize sent", NET_MEM, NM_ZZ_D " long:ok", "toast=Zeroize_sent", 2, false },
	{ "O back sends no zeroize", NET_MEM, NM_ZZ_D " back", "toast=none hides=Zeroize_its_keys? hides=Zeroize:", 2, false },
	// Its own page: Name alone, on the senior net control (otar.md 45); nothing on a backup's
	{ "O this radio's own page has Name alone", NET_ADDED " 1 down", "ok",
	  "screen=net-member shows=Name hides=Remove hides=Role", 1, false },
	{ "O a backup net control's own page has no actions", NET_NC2 " 1 down down", "ok",
	  "screen=net-member shows=Nothing_to_do", 1, false },
	{ "O remote zeroize on", NET_JOINED " 3", "", "screen=net-policy shows=Remote_zeroize shows=On", 0, false },
	{ "O ask a member's keys", NET_MEM, NM_INV_D, "shows=Key_inventory shows=Its_key:_keyset_1_OK", 1, false },
	// Locate (otar.md 7.7): asking, then the member's answer below the other lines; the sim's member is 1.2 km
	// north-east, its fix 40 s old
	{ "O locate is a member's row after Role", NET_MEM, NM_DOWN_LOC, "screen=net-member shows=Locate", 4, false },
	// Everything the net does to one radio (otar.md 7.10-7.12, 29): Sanitize, Silence, Silent revoke
	{ "O a member's last row is Get status", NET_MEM, "up", "screen=net-member shows=Get_status", 1, false },
	{ "O sanitize asks first", NET_MEM, NM_SAN_D, "toast=none shows=Sanitize_(factory hides=Sanitize:", 1, false },
	{ "O a press of OK doesn't sanitize the radio", NET_MEM, NM_SAN_D " ok ok", "toast=Hold_OK_yes shows=Sanitize_(factory hides=Sanitize:",
	  3, false },
	{ "O a sanitize sent", NET_MEM, NM_SAN_D " long:ok", "toast=Sanitize_sent shows=Sanitized", 2, false },
	{ "O back keeps the radio", NET_MEM, NM_SAN_D " back", "toast=none hides=Sanitize_(factory hides=Sanitize:", 2, false },
	{ "O a member's radio silence on", NET_MEM, NM_SIL_D, "toast=Silence_on_sent shows=Silence:_On", 1, false },
	{ "O ... and off again", NET_MEM " " NM_SIL_D, NM_SIL_D, "toast=Silence_off_sent shows=Silence:_Off", 1, false },
	{ "O silent revoke asks first", NET_MEM, NM_SREV_D, "toast=none shows=Silent_revoke_for hides=revoked", 7, false },
	{ "O a press of OK doesn't revoke in silence", NET_MEM, NM_SREV_D " ok ok",
	  "toast=Hold_OK_yes shows=Silent_revoke_for hides=revoked", 9, false },
	{ "O a member revoked in silence", NET_MEM, NM_SREV_D " long:ok", "toast=Revoking_it_silently shows=Revoked_silently", 8,
	  false },
	{ "O back keeps the member from a silent revoke", NET_MEM, NM_SREV_D " back",
	  "toast=none hides=Silent_revoke_for hides=revoked", 8, false },
	// Key expiry (otar.md 46): rows 3 and 4, after Role (58.1). The limit asks first, as Rank: Up and Down step it; a
	// held member says so on the roster, its page and Rekey status, and a held OK approves it
#if CONFIG_OTAR_EXPIRY
	{ "O key expiry asks first", NET_MEM, "3", "toast=none screen=net-member shows=Key_expiry:_2_h?", 1, false },
	{ "O key expiry stepped before OK", NET_MEM, "3 up up", "toast=none shows=Key_expiry:_6_h?", 3, false },
	{ "O key expiry stepped down to off", NET_MEM, "3 down", "shows=Key_expiry:_Off?", 2, false },
	{ "O key expiry set", NET_MEM, "3 up up ok", "toast=Key_expiry_sent_to_the_net hides=Key_expiry:_", 4, false },
	{ "O the limit is the row's value", NET_MEM " 3 up up ok", "wait:6000", "toast=none shows=Key_expiry shows=6_h", 0,
	  false },
	{ "O back keeps the limit", NET_MEM, "3 back", "toast=none hides=Key_expiry:_", 2, false },
	{ "O a held member on the roster", NET_ADDED " netxpheld 1", "", "screen=net-members shows=4675810_held", 0, false },
	{ "O a held member's page", NET_ADDED " netxpheld 1 down down ok", "", "screen=net-member shows=Held:_needs_approval",
	  0, false },
	{ "O approve is a held member's row 4", NET_ADDED " netxpheld 1 down down ok", "down down down",
	  "shows=Approve_keys shows=needed", 3, false },
	{ "O approve asks first", NET_ADDED " netxpheld 1 down down ok", "4", "toast=none shows=Approve?", 1, false },
	{ "O a press of OK doesn't approve", NET_ADDED " netxpheld 1 down down ok", "4 ok", "toast=Hold_OK_yes shows=Approve?",
	  2, false },
	{ "O a held member approved", NET_ADDED " netxpheld 1 down down ok", "4 long:ok",
	  "toast=Approved:_sending_the_key hides=Held: shows=Approved,_sending_key", 2, false },
	{ "O approve on a member not held", NET_MEM, "4", "toast=Not_held", 1, false },
	{ "O rekey status shows a held member", NET_ADDED " netxpheld", "3 1",
	  "screen=net-status shows=4675810 shows=held:_approve", 2, false },
	{ "O rekey status counts the held", NET_ADDED " netxpheld", "3 2",
	  "screen=net-status shows=No_rekey_in_progress shows=1_held_for_approval", 2, false },
	{ "O a member's keys expired", NET_JOINED, "netexpired", "shows=Net_keys_expired shows=Ask_your_NC", 0, false },
#endif
	// Stun (otar.md 52): asks first, a held OK sends it; Down turns it to revive
	// Its row and question carry the other makers' word too (65.2): inhibit, uninhibit
	{ "O stun asks first", NET_MEM, NM_STUN_D, "toast=none shows=Stun_(inhibit)? shows=still_found", 6, false },
	{ "O stun sent", NET_MEM, NM_STUN_D " long:ok", "toast=Stun_sent", 7, false },
	{ "O stun turns to revive with Down", NET_MEM, NM_STUN_D " down", "toast=none shows=Revive_(uninhibit)?", 7, false },
	{ "O revive sent", NET_MEM, NM_STUN_D " down long:ok", "toast=Revive_sent", 8, false },
	// Kill (otar.md 65.3): Stun's next row; asks first, a press of OK doesn't, a held OK sends it (one net control:
	// nobody else to agree), the page then says Killed
	{ "O kill asks first", NET_MEM, NM_KILL_D, "toast=none shows=Kill_for_good? shows=PC", 5, false },
	{ "O a press of OK doesn't kill the radio", NET_MEM, NM_KILL_D " ok ok", "toast=Hold_OK_yes shows=Kill_for_good?",
	  7, false },
	{ "O a kill sent", NET_MEM, NM_KILL_D " long:ok", "toast=Kill_sent shows=Killed", 6, false },
	{ "O back keeps the radio from a kill", NET_MEM, NM_KILL_D " back", "toast=none hides=Kill_for_good? hides=Killed",
	  6, false },
	// Listen (otar.md 55): the third row from the end; 30 s first, Up 60, held OK sends
	{ "O listen asks first", NET_MEM, "up up up ok", "toast=none shows=Listen_30_s?", 4, false },
	{ "O listen 60 s sent", NET_MEM, "up up up ok up long:ok", "toast=Asking_it_to_transmit", 6, false },
	// Send a zone (otar.md 47.1): the row before Get status, the zone, then to that member alone
	{ "O a net control sends a zone to one member", NET_MEM, "up up ok ok",
	  "toast=Sending_to_the_member screen=net-member", 4, false },
	// Get status (otar.md 57): the member's last row, one Up from the first; asking, then the answer on its own screen
	{ "O get status asks", NET_MEM, "up ok", "screen=net-mstat shows=asking", 2, false },
	{ "O a member's status", NET_MEM " up ok", "gs:got", "screen=net-mstat shows=answered shows=78%_8.04_V", 0, false },
	{ "O status: last PTT", NET_MEM " up ok gs:got", "down down down", "shows=Last_PTT shows=5m_ago", 3, false },
	{ "O status: build", NET_MEM " up ok gs:got", "up", "shows=Build shows=2eb59142", 1, false },
	{ "O status: allow wiping", NET_MEM " up ok gs:got", "up up", "shows=Allow_wiping shows=On", 2, false },
	{ "O status: the key", NET_MEM " up ok gs:got", "down down down down down down down", "shows=41_/_117", 7, false },
	{ "O status: the next key", NET_MEM " up ok gs:got", "down down down down down down down down",
	  "shows=Next_key shows=held", 8, false },
	{ "O status: falling battery says no charger", NET_MEM " up ok gs:got", "down", "shows=Charging? shows=no hides=likely",
	  1, false },
	{ "O status: the battery's trend", NET_MEM " up ok gs:got", "down down", "shows=-20_mV", 2, false },
	{ "O status: rising battery says charging likely", NET_MEM " up ok gs:charging", "down", "shows=likely", 1, false },
	{ "O status: no answer", NET_MEM " up ok", "gs:none", "shows=no_answer hides=Battery", 0, false },
	{ "O status: a second ask while asking", NET_MEM " up ok", "ok", "toast=Still_asking", 1, false },
	{ "O status: OK asks again", NET_MEM " up ok gs:got", "ok", "shows=asking", 1, false },
	{ "O status: back to its row", NET_MEM " up ok gs:got", "back", "screen=net-member shows=Get_status shows=78%", 1,
	  false },
	// Zones over the air (otar.md 47.1): Send a zone, row 6 on a member, Send's row 3 on a net control; the zone, then
	// to whom; a member's goes under the net's key at once, a net control's is a run its screens follow
	{ "O send a zone lists the zones", NET_JOINED, "6", "screen=net-zone-zones shows=Send_a_zone", 1, false },
	{ "O ... then to whom", NET_JOINED " 6", "ok", "screen=net-zone-to shows=Every_member shows=One_member", 1, false },
	{ "O a member sends a zone to the net", NET_JOINED " 6 ok", "1", "toast=Sent_to_the_net,_encrypted screen=net", 1,
	  false },
	{ "O ... or to one member from the roster", NET_JOINED " 6 ok", "2", "screen=net-zone-pick", 1, false },
	{ "O ... or in the clear to a contact", NET_JOINED " 6 ok", "3", "shows=Share_To", 1, false },
	// On a net control the roster lists Add to roster first: its last member is still one (bench 2026-12-09: the row
	// was taken as the member's index, so the last one was "Not for this radio" and the others got the next one's)
	{ "O a net control sends a zone to its last member", NET_ADDED " 4 3 ok 2", "up ok",
	  "toast=Sending_to_the_member", 2, false },
	{ "O ... not to Add to roster", NET_ADDED " 4 3 ok 2", "ok", "toast=Not_for_this_radio", 1, false },
	{ "O a net control sends a zone to every member", NET_STARTED " 4 3 ok", "1",
	  "toast=Sending_to_every_member shows=Sending_zone_OPS:_1_of_3", 1, false },
	// Net log (otar.md 50) and Positions (53), moved from Tools > Keys (58.1): a net control's rows 10 and 11 (Up from the
	// first row reaches them, now past Fleet status and Key fill), a member's row 7, row 4 in no net. New key pair (56):
	// This radio's row 3 on a member
	{ "O net log is Up four times on a net control", NET_STARTED, "up up up up ok", "screen=net-log", 5, false },
	{ "O positions are Up three times on a net control (Key fill last)", NET_STARTED, "up up up ok", "screen=net-positions", 4,
	  false },
	{ "O a member's net log is row 7", NET_JOINED, "7", "screen=net-log", 1, false },
	{ "O the net log in no net is row 4", NET_OPEN, "4", "screen=net-log", 1, false },
	{ "O a member's new key pair is This radio's row 3", "aeschan " NET_JOINED " 4 ok", "3",
	  "screen=net-keys toast=Telling_net_control", 1, false },
	// In a net the net decides (otar.md 40, 58.2): a member's three rows show the net's rules and say why
	{ "O remote silence is the net's", NET_JOINED " 3", "4", "screen=net-policy shows=Remote_silence toast=Set_by_the_net",
	  1, false },
	{ "O get a member's location", NET_MEM, NM_LOC_D, "toast=none screen=net-location shows=4675810 shows=Location:_asking", 1,
	  false },
	{ "O a member's location", NET_MEM " " NM_LOC_D, "loc:pos",
	  "screen=net-location shows=Location:_-33.86885, shows=-151.20930 shows=1.2_km_NE_-_40s_ago hides=asking", 0,
	  false },
	{ "O the age goes on", NET_MEM " " NM_LOC_D " loc:pos", "wait:60000", "shows=1.2_km_NE_-_1m_ago", 0, false },
	{ "O a member's location under its keys", NET_MEM " " NM_INV_D " " NM_LOC_D " loc:pos", "back",
	  "screen=net-member shows=Its_key:_keyset_1_OK shows=Location:_-33.86885", 1, false },
	{ "O a member without a fix", NET_MEM " " NM_LOC_D, "loc:nofix", "shows=Location:_no_fix", 0, false },
	{ "O a member that doesn't share it", NET_MEM " " NM_LOC_D, "loc:refused", "shows=Location:_refused", 0, false },
	{ "O a member that doesn't answer", NET_MEM " " NM_LOC_D, "loc:none", "shows=Location:_no_answer", 0, false },
	{ "O one location at a time", NET_MEM " " NM_LOC_D " back", NM_LOC_D, "toast=Still_asking screen=net-location shows=Location:_asking",
	  1, false },
	{ "O remote locate stays on", NET_JOINED " 3", "5 5", "screen=net-policy shows=Remote_locate shows=On", 2, false },
	{ "O remote locate is the net's", NET_JOINED " 3", "5", "screen=net-policy toast=Set_by_the_net", 1, false },
	{ "O remote zeroize is the net's", NET_JOINED " 3", "3", "screen=net-policy toast=Set_by_the_net", 1, false },
	// Sanitize the net (otar.md 40, 58.2): Policy's last row, the authority's; the net PIN asked every time, then keys
	// only first, Up picks everything; a held OK
#define NET_SAN		NET_STARTED " 6 9 " PIN8 " ok"
	{ "O sanitize the net asks for the net PIN", NET_STARTED " 6", "9", "screen=net-pin", 1, false },
	{ "O ... also with Policy open", NET_STARTED " 6 1 " PIN8 " ok back", "9", "screen=net-pin", 1, false },
	{ "O sanitize: keys only first", NET_STARTED " 6 9", PIN8 " ok",
	  "toast=none screen=net-policy shows=Zeroize_net: hides=Sanitizing", 9, false },
	{ "O sanitize: everything by Up", NET_SAN, "up", "shows=Sanitize_net: hides=Zeroize_net:", 1, false },
	{ "O a press of OK doesn't sanitize", NET_SAN, "ok", "toast=Hold_OK_yes hides=Sanitizing", 1, false },
	{ "O sanitize the net", NET_SAN, "long:ok back", "screen=net shows=Sanitizing:_0_of_0_done", 2, false },
	{ "O sanitizing says so", NET_SAN " long:ok", "9 " PIN8 " ok", "toast=Sanitizing_the_net", 10, false },
	{ "O who didn't answer, then this radio's own wipe", NET_ADDED " 6 9 " PIN8 " ok long:ok wn:done back", "",
	  "screen=net shows=Sanitizing:_0_of_1 hides=no_answer", 0, false },
	{ "O ... its row says so", NET_ADDED " 6 9 " PIN8 " ok long:ok wn:done", "up", "shows=Zeroize_this_radio", 1,
	  false },
	{ "O this radio's own wipe says who may keep keys", NET_ADDED " 6 9 " PIN8 " ok long:ok wn:done", "9 " PIN8 " ok",
	  "shows=1_unconfirmed shows=they_may", 10, false },
	{ "O a backup's sanitize is the senior's alone", NET_NC2 " 6", "9", "toast=Only_the_senior_net_control", 1, false },
	{ "O a member sees no sanitize row", NET_JOINED " 3", "", "hides=Sanitize_the_net", 0, false },
	// With a key PIN set, Leave the net takes it too, typed fresh (otar.md 40)
	// (the Net screen unlocked first: the PIN asked again all the same)
	{ "O leaving with a key PIN asks it", NET_JOINED " keypin:1234 5 1 2 3 4 ok", "5 long:ok",
	  "screen=key-pin hides=Not_in_a_net", 2, false },
	{ "O ... and leaves once it is right", NET_JOINED " keypin:1234 5 1 2 3 4 ok", "5 long:ok 1 2 3 4 ok",
	  "toast=Left_the_net shows=Not_in_a_net", 7, false },
	{ "O ... a wrong one doesn't leave", NET_JOINED " keypin:1234 5 1 2 3 4 ok", "5 long:ok 9 9 9 9 ok",
	  "screen=key-pin toast=Wrong_PIN", 7, false },
#endif
	// Every label of the key and net menus is drawn whole on every display, with its longest value beside it (a
	// shortened label fails its shows=): the focused row is on the screen, so each flow walks to its row
#define NC_AT(n)	"utc:2611231405 " NET_STARTED n
#define NC_POL(n)	"utc:2611231405 " NET_STARTED " 6 2 " PIN8 " ok down down ok" n
	{ "O label: Net", "", "ok 6 up", "shows=Net", 3, false },
	{ "O label: This radio", NET_OPEN, "down down", "shows=This_radio", 2, false },
	{ "O label: Turn on OTAR", NET_OPEN, "3", "shows=Turn_on_OTAR shows=OTAR_off", 1, false },
	{ "O label: Next key", "utc:2611231405 " NK_NEXT77, "", "shows=Next_key:_77", 0, false },
	{ "O label: Changeover by the clock", "utc:2611231405 " NK_NEXT77 " 2 2 2 2", "", "shows=Changeover:_in_24_h", 0,
	  false },
	{ "O label: Change over now", NK_NEXT77 " down down", "", "shows=Change_over_now", 0, false },
	{ "O label: Drop the next key", NK_NEXT77 " down down down", "", "shows=Drop_the_next_key", 0, false },
	{ "O label: Set the clock", NK_NEXT77 " down down down down", "", "shows=Set_the_clock_(UTC)", 0, false },
	{ "O label: Turn off OTAR", NK_NEXT77 " up", "", "shows=Turn_off_OTAR", 0, false },
	{ "O label: Roster, Roll call", NC_AT(""), "", "shows=Roster shows=Roll_call", 0, false },
	{ "O label: Rekey, Send", NC_AT(" down down down"), "", "shows=Rekey shows=Send", 0, false },
	{ "O label: Move net, Policy", NC_AT(" down down down down down"), "", "shows=Move_net shows=Policy", 0, false },
	{ "O label: This radio, Take over", NC_AT(" up up up up up up"), "", "shows=This_radio shows=Take_over", 0, false },
	{ "O label: Leave the net", NC_AT(" up up up up up"), "", "shows=Leave_the_net", 0, false },
	{ "O label: Net log, Positions, Fleet status", NC_AT(" up up up up"), "", "shows=Net_log shows=Positions shows=Fleet_status", 0,
	  false },
	{ "O label: Rekey now, Rekey status", NC_AT(" 3"), "", "shows=Rekey_now shows=Rekey_status", 0, false },
	{ "O label: Change over now (Rekey)", NC_AT(" 3 down down"), "", "shows=Change_over_now", 0, false },
	{ "O label: Move changeover, Cancel rekey", "utc:2611231405 " RK_OUT, "up",
	  "shows=Move_changeover shows=Cancel_rekey", 1, false },
	{ "O label: Send roster, Send the time", NC_AT(" 4"), "", "shows=Send_roster shows=Send_the_time", 0, false },
	// (NC_POL leaves the focus on row 2, Rekey every)
	{ "O label: Net channel", NC_POL(" up"), "", "shows=Net_channel shows=NET_CH", 0, false },
	{ "O label: Rekey every", NC_POL(""), "", "shows=Rekey_every shows=12_hours", 0, false },
	{ "O label: Changeover", NC_POL(" 3 up up up ok"), "", "shows=Changeover shows=by_hand", 0, false },
	{ "O label: Remote zeroize", NC_POL(" down down"), "", "shows=Remote_zeroize", 0, false },
	{ "O label: Remote silence", NC_POL(" down down down"), "", "shows=Remote_silence", 0, false },
	{ "O label: Remote locate", NC_POL(" down down down down"), "", "shows=Remote_locate", 0, false },
	{ "O label: Send GPS time", NC_POL(" up up up up up up up up"), "", "shows=Send_GPS_time", 0, false },
	{ "O label: Change PIN", NC_POL(" up up up up up up up"), "", "shows=Change_PIN", 0, false },
	{ "O label: Sanitize the net", NC_POL(" up up up up up up"), "", "shows=Sanitize_the_net", 0, false },
	{ "O label: Lone worker", NC_POL(" up up up up up"), "", "shows=Lone_worker", 0, false },
	{ "O label: Survival mode", NC_POL(" up up up up"), "", "shows=Survival_mode", 0, false },
	{ "O label: Remote stun", NC_POL(" up up"), "", "shows=Remote_stun", 0, false },
	{ "W label: Net data", NC_POL(" up up"), "", "shows=Net_data shows=Voice_slot", 0, false },
	{ "O label: a member's Request rekey", NET_JOINED, "", "shows=Request_rekey", 0, false },
	{ "O label: a member's Net policy", NET_JOINED " down down", "", "shows=Net_policy", 0, false },
	{ "O label: a member's Remote zeroize", NET_JOINED " 3 down down", "", "shows=Remote_zeroize", 0, false },
	{ "O label: a member's Remote silence", NET_JOINED " 3 down down down", "", "shows=Remote_silence", 0, false },
	{ "O label: a member's Remote locate", NET_JOINED " 3 down down down down", "", "shows=Remote_locate", 0, false },
	{ "O label: Name, Role", NET_MEM, "", "shows=Name shows=Role", 0, false },
	{ "O label: Locate, Silence", NET_MEM " " NM_DOWN_LOC " down", "", "shows=Locate shows=Silence", 0, false },
	{ "O label: Zeroize", NET_MEM " " NM_DOWN_LOC " down down", "", "shows=Zeroize", 0, false },
	{ "O label: Remove from roster", NET_MEM " " NM_DOWN_LOC " down down down", "", "shows=Remove_from_roster", 0, false },
	{ "O label: Key inventory", NET_MEM " " NM_DOWN_LOC " down down down down", "", "shows=Key_inventory", 0, false },
	{ "O label: Sanitize", NET_MEM " up up up up up up up", "", "shows=Sanitize", 0, false },
	{ "O label: Stun (inhibit)", NET_MEM " up up up up up", "", "shows=Stun_(inhibit)", 0, false },
	{ "O label: Kill (permanent)", NET_MEM " up up up up", "", "shows=Kill_(permanent)", 0, false },
	{ "O label: Silence, On", NET_MEM " " NM_SIL_D, "", "shows=Silence shows=On", 0, false },
	// The row's label whole on every display (its value "removed" left "Remove ...lently" on a 160x128 display: the body says it)
	{ "O label: Silent revoke, removed", NET_MEM " " NM_SREV_D " long:ok", "", "shows=Silent_revoke shows=Revoked_silently", 0,
	  false },
	{ "O label: Net PIN", NET_STARTED " 6 1", "", "shows=PIN shows=Type_the_net_PIN", 0, false },
	{ "G a copy that fails says so", "gk:aes " KEYS_OPEN " 2 ok down ok", "gk:fail",
	  "shows=Couldn't_send", 0, false },
	// Other digits do what they did: channel entry, the VFO's frequency; # after them too, and the code isn't either
	{ "Z channel entry with a code set", "wipecode:2468", "1 2 ok", "pos=12 screen=home wipes=0", 3, false },
	{ "Z a wrong code: # does what it does", "wipecode:2468 vfokey", "1 4 6 2 ctx",
	  "freq=146200000 wipes=0 screen=home", 5, false },
	{ "Z the code is no frequency", "wipecode:1462 vfokey", "1 4 6 2 ctx", "screen=wipe entry=none", 5, false },
	{ "Z the code is no frequency, after going back", "wipecode:1462 vfokey 1 4 6 2 ctx", "back",
	  "screen=home entry=none hides=146.2", 1, false },
	{ "Z five digits are no code", "wipecode:2468", "1 2 4 6 8 ctx", "wipes=0 hides=Emergency", 6, false },
	{ "Z a key between is no code", "wipecode:2468", "2 4 down 6 8 ctx", "wipes=0 hides=Emergency", 6, false },
	{ "Z no code set: # does what it does", "vfokey", "1 4 6 2 ctx", "freq=146200000 hides=Emergency", 5, false },
	// PTT held: the digits are the radio's (DTMF on FM), never the UI's, so the code can't be matched from them
	{ "Z PTT held: no wipe", "wipecode:2468 down", "pttdown 2 4 6 8 ctx pttup", "wipes=0 hides=Emergency", 7, false },
	// Wipe after 3 wrong codes (row 8), counted only while locked; an unlock starts the count again
	{ "Z wrong codes while locked wipe", "wipecode:2468 ok 7 4 down down down down down down down down ok long:back long:quick",
	  "1 1 1 1 ctx 1 1 1 1 ctx 1 1 1 1 ctx", "screen=wipe wipes=1 locked=1", 15, false },
	{ "Z two wrong codes while locked don't", "wipecode:2468 ok 7 4 down down down down down down down down ok long:back long:quick",
	  "1 1 1 1 ctx 1 1 1 1 ctx", "screen=home wipes=0", 10, false },
	{ "Z wrong codes unlocked aren't counted", "wipecode:2468 ok 7 4 down down down down down down down down ok long:back",
	  "1 1 1 1 ctx long:back 1 1 1 1 ctx long:back 1 1 1 1 ctx long:back", "wipes=0", 18, false },
	{ "Z unlocking starts the count again",
	  "wipecode:2468 ok 7 4 down down down down down down down down ok long:back long:quick",
	  "1 1 1 1 ctx 1 1 1 1 ctx long:quick long:quick 1 1 1 1 ctx", "wipes=0 locked=1", 17, false },
#endif
#if CONFIG_LONE_WORKER
	// Lone worker (docs/spec/lone-worker.md): Settings > Talk's last row; no key for its minutes asks "Are you OK?" for
	// 30 s, beeping; any key answers and the time starts again; no answer sends the emergency. Off by default, and
	// paused under radio silence
	{ "W lone worker is Talk's last row, off", "", "ok 7 3 up", "focus=Lone_worker shows=Off", 4, false },
	{ "W lone worker off: never asks", "", "wait:4000000", "emergency=0 hides=Are_you_OK?", 0, false },
	{ "W lone worker asks after its minutes", "lone:5", "wait:300500", "screen=lone-worker shows=Are_you_OK? emergency=0",
	  0, false },
	{ "W lone worker not before its minutes", "lone:5", "wait:290000", "screen=home emergency=0", 0, false },
	{ "W lone worker: keys keep it quiet", "lone:5", "wait:200000 up wait:200000", "hides=Are_you_OK? emergency=0", 1,
	  false },
	{ "W lone worker: a key answers", "lone:5 wait:300500", "ok", "screen=home toast=OK:_lone_worker emergency=0", 1, false },
	{ "W lone worker: answered, it asks again later", "lone:5 wait:300500 ok", "wait:300500",
	  "screen=lone-worker emergency=0", 0, false },
	{ "W lone worker: no answer sends the emergency", "lone:5 wait:300500", "wait:31000",
	  "emergency=1 hides=Are_you_OK? toast=Lone_worker:_EMERGENCY_sent", 0, false },
	{ "W lone worker: the emergency on, no new question", "lone:5 wait:300500 wait:31000", "wait:400000",
	  "emergency=1 hides=Are_you_OK?", 0, false },
	{ "W lone worker: turned on, its minutes count from then", "wait:600000 lone:5", "wait:200000",
	  "hides=Are_you_OK? emergency=0", 0, false },
	{ "W lone worker: turned on, it asks after its minutes", "wait:600000 lone:5", "wait:310000",
	  "shows=Are_you_OK? emergency=0", 0, false },
	// The question under another screen (an emergency heard) and sent meanwhile: not left behind at 0 s
	{ "W lone worker: no question left under another screen", "lone:5 wait:300500 emergency:1234567", "wait:31000 back",
	  "emergency=1 hides=Are_you_OK?", 1, false },
	// Nothing could be sent (an FM channel): it goes on alarming every 10 s until a key, not silent
	{ "W lone worker: nothing sent, it keeps alarming", "emfail:1 lone:5 wait:300500 wait:31000", "wait:35000",
	  "emergency=0 vibes=19", 0, false },
	{ "W lone worker: nothing sent, a key ends the alarm", "emfail:1 lone:5 wait:300500 wait:31000", "up wait:35000",
	  "emergency=0 vibes=16", 1, false },
	{ "W lone worker paused by radio silence", "lone:5 silencekey", "wait:400000", "emergency=0 hides=Are_you_OK?", 0,
	  false },
#if CONFIG_OTAR
	// Set by the net (otar.md 58.6): its minutes over the radio's own, the Talk row dimmed and read only
	{ "W lone worker set by the net asks", NET_JOINED " netopts:1,0 long:back", "wait:300500",
	  "screen=lone-worker shows=Are_you_OK?", 0, false },
	{ "W the net's minutes over the radio's own", NET_JOINED " lone:30 netopts:1,0 long:back", "wait:300500",
	  "screen=lone-worker", 0, false },
	{ "W the net back to the radio's own", NET_JOINED " lone:30 netopts:1,0 long:back netopts:0,0", "wait:300500",
	  "screen=home emergency=0", 0, false },
	{ "W the Talk row shows the net's", NET_JOINED " netopts:1,0 long:back", "ok 7 3 up",
	  "focus=Lone_worker shows=5_min", 4, false },
	{ "W the net's row offers no change", NET_JOINED " netopts:1,0 long:back", "ok 7 3 up",
	  "focus=Lone_worker shows=OK_why hides=OK_change", 4, false },
	{ "W a row of the radio's own offers a change", NET_JOINED " long:back", "ok 7 3 up",
	  "focus=Lone_worker shows=OK_change hides=OK_why", 4, false },
	{ "W the Talk row is the net's", NET_JOINED " netopts:1,0 long:back ok 7 3 up", "ok",
	  "toast=Set_by_the_net", 1, false },
	{ "W lone:<min> refused while the net sets it", NET_JOINED " netopts:2,0 long:back lone:60", "wait:600500",
	  "screen=lone-worker", 0, false },
#endif
#endif
#if CONFIG_SURVIVAL
	// Survival mode (docs/spec/survival-mode.md): Settings > Power's last row; on, SAVE on the strip and the GPS off
	// for now (unless the net needs it); off, the GPS back; auto at the low battery warning (15% here), off again
	// 15% above it
	{ "V survival mode is Power's last row, off", "", "ok 7 7 up", "focus=Survival_mode shows=Off", 4, false },
	{ "V survival on: SAVE and the GPS off", "gpsset:1", "surv:1", "toast=Survival_mode_on shows=SAVE gpspower=0", 0, false },
	{ "V survival off: the GPS back", "gpsset:1 surv:1", "surv:0", "toast=Survival_mode_off hides=SAVE gpspower=1", 0, false },
	{ "V survival keeps the GPS the net needs", "gpsset:1 netgps:on", "surv:1", "shows=SAVE gpspower=1", 0, false },
	{ "V survival: the net's need ends, the GPS goes off", "gpsset:1 netgps:on surv:1", "netgps:off", "shows=SAVE gpspower=0", 0,
	  false },
	{ "V survival auto: at the low battery warning", "gpsset:1 surv:2", "battery:10", "shows=SAVE gpspower=0", 0, false },
	{ "V survival auto: not above it", "gpsset:1 surv:2", "battery:40", "hides=SAVE gpspower=1", 0, false },
	{ "V survival auto: just above it stays on", "gpsset:1 surv:2 battery:10", "battery:25", "shows=SAVE", 0, false },
	{ "V survival auto: empty, it stays on", "gpsset:1 surv:2 battery:10", "battery:0", "shows=SAVE gpspower=0", 0, false },
	{ "V survival auto: 0 % with it off, not turned on", "gpsset:1 surv:2", "battery:0", "hides=SAVE gpspower=1", 0, false },
	{ "V survival auto: charged, off again", "gpsset:1 surv:2 battery:10", "battery:35", "hides=SAVE gpspower=1", 0, false },
	{ "V survival stops a scan", "gpsset:1 ok 6 1", "surv:1", "scanning=0 shows=SAVE", 0, false },
#if CONFIG_OTAR
	// Set by the net (otar.md 58.6)
	{ "V survival set by the net", "gpsset:1 " NET_JOINED, "netopts:0,1", "toast=Survival_mode_on gpspower=0", 0,
	  false },
	{ "V survival: the net back to the radio's own", "gpsset:1 " NET_JOINED " netopts:0,1", "netopts:0,0",
	  "toast=Survival_mode_off gpspower=1", 0, false },
	{ "V survival at low battery set by the net", "gpsset:1 " NET_JOINED " netopts:0,2", "battery:10",
	  "gpspower=0", 0, false },
	{ "V the Power row is the net's", "gpsset:1 " NET_JOINED " netopts:0,1 long:back ok 7 7 up", "ok",
	  "focus=Survival_mode shows=On toast=Set_by_the_net", 1, false },
#endif
#endif
#if CONFIG_OTAR
	// Fleet status (otar.md 59): a net control's row after Positions (no digit), now second-to-last with Key fill below it;
	// every member's battery and key, how many answered; OK opens the member
	{ "O fleet status is after Positions on a net control", NET_ADDED, "up up", "focus=Fleet_status", 2, false },
	{ "O fleet status: each member's battery and key", NET_ADDED, "up up ok",
	  "screen=net-fleet shows=Fleet_status shows=4675810 shows=78%_key_161 shows=1_of_1_answered", 3, false },
	{ "O fleet status: OK opens the member", NET_ADDED " up up ok", "ok", "screen=net-member", 1, false },
#endif
