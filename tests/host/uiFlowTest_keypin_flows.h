// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's key PIN, radio silence and Auto DMR ID flows. Included by uiFlowTest.c in place, inside the flows[] table;
// not a header of its own

#if CONFIG_KEY_PIN
	// The key PIN (docs/spec/key-pin.md): asked before Settings > Privacy and Tools > Keys open, by every way in
	// (the Settings list, Find, Tools). keypin = a PIN set, kpopen = typed and not locked again, kpwrong = wrong tries.
	// Settings > Privacy > Key PIN is the row before Radio silence, which is last
	// ... and PIN wipe after (KP_WROW) between the two
#if CONFIG_RADIO_SILENCE
#define KP_ROW		"up up up"
#define KP_WROW		"up up"
#else
#define KP_ROW		"up up"
#define KP_WROW		"up"
#endif
#define KP_IN		"keypin:1234 ok 7 4 1 2 3 4 ok"		// Privacy, open after the PIN
#define KP_WIPE5	KP_IN " " KP_WROW " ok long:back"	// PIN wipe after: 5 wrong; Home, locked again
#define KP_4WRONG	" ok 7 4 1 1 1 1 ok 1 1 1 1 ok 1 1 1 1 ok wait:31000 1 1 1 1 ok wait:61000"
	// PIN wipe after (key-pin.md 4.1): Off by default; at 5, the fifth wrong PIN in a row wipes the keys
	{ "K label: PIN wipe after", KP_IN, KP_WROW, "shows=PIN_zeroize_after focus=PIN_zeroize_after", 2, false },
	{ "K PIN wipe after: the fifth wrong PIN wipes the keys", KP_WIPE5 KP_4WRONG, "1 1 1 1 ok",
	  "keyclears=1 wipes=0 screen=home toast=Too_many_wrong_PINs kpwrong=0", 5, false },
	{ "K PIN wipe after: four wrong PINs don't", KP_WIPE5 " ok 7 4 1 1 1 1 ok 1 1 1 1 ok 1 1 1 1 ok wait:31000",
	  "1 1 1 1 ok", "keyclears=0 screen=key-pin kpwrong=4", 5, false },
	{ "K PIN wipe after is off unless set", "keypin:1234" KP_4WRONG, "1 1 1 1 ok",
	  "keyclears=0 screen=key-pin kpwrong=5", 5, false },
	{ "K no PIN set: Privacy opens at once", "", "ok 7 4", "screen=group focus=Key_type keypin=0", 3, false },
	{ "K Privacy asks for the key PIN", "keypin:1234", "ok 7 4", "screen=key-pin shows=Key_PIN keypin=1 kpopen=0", 3,
	  false },
	{ "K the right PIN opens Privacy", "keypin:1234 ok 7 4", "1 2 3 4 ok", "screen=group focus=Key_type kpopen=1", 5,
	  false },
	{ "K the PIN shows as stars", "keypin:1234 ok 7 4", "1 2", "screen=key-pin shows=**", 2, false },
	{ "K a wrong PIN toasts and stays", "keypin:1234 ok 7 4", "1 1 1 1 ok",
	  "screen=key-pin toast=Wrong_PIN kpwrong=1 kpopen=0", 5, false },
	{ "K too few digits aren't a try", "keypin:1234 ok 7 4", "1 2 3 ok", "screen=key-pin toast=The_PIN_has_4 kpwrong=0",
	  4, false },
	{ "K BACK takes a digit back", "keypin:1234 ok 7 4", "1 2 9 back 3 4 ok", "screen=group kpopen=1", 7, false },
	{ "K BACK with none typed leaves", "keypin:1234 ok 7 4", "back", "screen=settings kpopen=0", 1, false },
	{ "K a right PIN after a wrong one resets the count", "keypin:1234 ok 7 4 1 1 1 1 ok", "1 2 3 4 ok",
	  "screen=group kpwrong=0", 5, false },
	// Tools > Keys, and Find opening a Privacy setting: the same PIN, then where the user was going
	{ "K Net > Key fill asks for the PIN", "keypin:1234", KEYS_OPEN, "screen=key-pin", 6, false },
	{ "K Key fill opens after the PIN", "keypin:1234 ok 6 0", "1 2 3 4 ok up ok", "screen=key-fill-menu kpopen=1", 7,
	  false },
	{ "K no PIN set: Key fill opens at once", "", KEYS_OPEN, "screen=key-fill-menu", 6, false },
	{ "K Find into a Privacy setting asks for the PIN", "keypin:1234 9 4 7 3", "ok", "screen=key-pin", 1, false },
	{ "K Find opens the setting after the PIN", "keypin:1234 9 4 7 3 ok", "1 2 3 4 ok",
	  "screen=group focus=Zeroize_code kpopen=1", 5, false },
	// Unlocked until Home, the key lock or 5 minutes without a key; inside a key screen then, any key but Back asks
	{ "K unlocked: Privacy again without asking", KP_IN " back", "4", "screen=group", 1, false },
	{ "K unlocked: Key fill without asking", KP_IN " back back", "6 0 up ok", "screen=key-fill-menu", 4, false },
	{ "K Home locks it again", KP_IN " long:back", "ok 7 4", "screen=key-pin kpopen=0", 3, false },
	// 5 minutes without a key: locked, and the key screen left open goes (Home), so nothing of it stays on the display
	{ "K 5 minutes without a key lock it again", KP_IN, "wait:301000", "screen=home kpopen=0", 0, false },
#if CONFIG_KEY_FILL
	// A key fill waiting for the other radio counts as use (key-pin.md 3): the lock doesn't end it. Not while the
	// randomness pool still wants key presses, which waits for nobody but the user
	{ "K a key fill waiting for the other radio isn't ended by the lock",
	  "keypin:1234 ok 6 0 1 2 3 4 ok up ok 1 kf:full",
	  "wait:301000", "screen=key-fill kpopen=1 shows=Ready._This_radio:", 0, false },
	{ "K ... a key fill still asking for key presses is", "keypin:1234 ok 6 0 1 2 3 4 ok up ok 1", "wait:301000",
	  "screen=home kpopen=0", 0, false },
#endif
	{ "K locked again: Privacy asks for the PIN", KP_IN " wait:301000", "ok 7 4", "screen=key-pin kpopen=0", 3, false },
	{ "K locked again: the PIN opens Privacy", KP_IN " wait:301000", "ok 7 4 1 2 3 4 ok",
	  "screen=group kpopen=1", 8, false },
	{ "K the key lock locks it again", "autolock:30 " KP_IN, "wait:31000", "locked=1 kpopen=0", 0, false },
#if CONFIG_RADIO_SILENCE
	// The Radio silence side key (key-pin.md 6): on at once; off is a Privacy setting made weaker, so the PIN first,
	// and the right PIN ends silence with no second press. Unlocked, or with no PIN, off at once as ever
	{ "K the silence side key turns silence on without the PIN", "keypin:1234", "silencekey",
	  "set167=1 screen=home toast=Radio_silence:_only_PTT kpopen=0", 1, false },
	{ "K the silence side key asks for the PIN to turn it off", "keypin:1234 silencekey", "silencekey",
	  "set167=1 screen=key-pin shows=Type_the_key_PIN kpopen=0", 1, false },
	{ "K the right PIN ends radio silence", "keypin:1234 silencekey silencekey", "1 2 3 4 ok",
	  "set167=0 screen=home toast=Radio_silence_off hides=SIL", 5, false },
	{ "K a wrong PIN leaves radio silence on", "keypin:1234 silencekey silencekey", "1 1 1 1 ok",
	  "set167=1 screen=key-pin toast=Wrong_PIN", 5, false },
	{ "K Back from the PIN leaves radio silence on", "keypin:1234 silencekey silencekey", "back",
	  "set167=1 screen=home shows=SIL", 1, false },
	{ "K the silence side key again on the PIN screen does nothing", "keypin:1234 silencekey silencekey", "silencekey back",
	  "set167=1 screen=home", 2, false },
	{ "K a PIN typed for Privacy later doesn't end silence", "keypin:1234 silencekey silencekey back ok 7 4",
	  "1 2 3 4 ok", "set167=1 screen=group", 5, false },
	{ "K unlocked: the silence side key turns it off at once", KP_IN " silencekey", "silencekey",
	  "set167=0 toast=Radio_silence_off screen=group", 1, false },
#endif
	// The back-off (key-pin.md 4): 3 wrong tries free, then 30 s, doubling; the right PIN isn't even tried meanwhile
	{ "K three wrong PINs, then a wait", "keypin:1234 ok 7 4 1 1 1 1 ok 1 1 1 1 ok", "1 1 1 1 ok",
	  "screen=key-pin kpwrong=3 toast=Wrong_PIN._Wait_30_s shows=Wait_30_s", 5, false },
	{ "K while waiting the right PIN isn't tried", "keypin:1234 ok 7 4 1 1 1 1 ok 1 1 1 1 ok 1 1 1 1 ok", "1 2 3 4 ok",
	  "screen=key-pin toast=Wait kpwrong=3 kpopen=0", 5, false },
	{ "K the fourth wrong PIN waits a minute", "keypin:1234 ok 7 4 1 1 1 1 ok 1 1 1 1 ok 1 1 1 1 ok wait:31000",
	  "1 1 1 1 ok", "kpwrong=4 toast=Wrong_PIN._Wait_60_s", 5, false },
	{ "K after the wait the right PIN opens", "keypin:1234 ok 7 4 1 1 1 1 ok 1 1 1 1 ok 1 1 1 1 ok wait:31000",
	  "1 2 3 4 ok", "screen=group kpwrong=0 kpopen=1", 5, false },
	// A try is stored before it is compared (key-pin.md 4): when that save fails the PIN isn't looked at, the right
	// one neither, and the radio says the save failed, not "wrong"
	{ "K a PIN try that can't be stored isn't tried", "keypin:1234 kpsavefail ok 7 4", "1 2 3 4 ok",
	  "screen=key-pin toast=Couldn't_save:_try_again kpwrong=0 kpopen=0", 5, false },
	{ "K ... nor counted as wrong", "keypin:1234 kpsavefail ok 7 4", "1 1 1 1 ok",
	  "screen=key-pin toast=Couldn't_save:_try_again kpwrong=0", 5, false },
#if CONFIG_ZEROIZE
	// Settings lost with keys still stored (key-pin.md 5.1): the key screens stay shut, the PIN screen says why, no
	// PIN opens them, and OK held there wipes the keys (a press doesn't)
	{ "K settings lost: Privacy asks and says why", "kplost", "ok 7 4",
	  "screen=key-pin shows=Settings_lost: shows=zeroize kpopen=0", 3, false },
	{ "K settings lost: Key fill is shut too", "kplost", KEYS_OPEN, "screen=key-pin shows=Settings_lost:", 6,
	  false },
	{ "K settings lost: no PIN opens it, a press wipes nothing", "kplost ok 7 4", "1 2 3 4 ok",
	  "screen=key-pin toast=Hold_OK_to_zeroize kpopen=0 keyclears=0", 5, false },
	{ "K settings lost: OK held wipes the keys", "kplost ok 7 4", "long:ok",
	  "screen=home toast=Zeroizing keyclears=1 kpopen=0", 1, false },
#if CONFIG_RADIO_SILENCE
	// Radio silence behind a PIN nobody has (radio-silence.md 4, review 2026-11-29): with the settings lost there
	// is no PIN, so the side key that turned silence on turns it off too; and the two wipes the PIN screen starts
	// (settings lost; the Nth wrong PIN, which keeps the PIN) end it
	{ "K settings lost: the silence side key turns it off again", "kplost silencekey", "silencekey",
	  "set167=0 screen=home toast=Radio_silence_off hides=SIL kpopen=0", 1, false },
	{ "K settings lost: the wipe ends radio silence", "kplost silencekey ok 7 4", "long:ok",
	  "set167=0 screen=home keyclears=1 hides=SIL", 1, false },
	{ "K PIN wipe after: the wipe ends radio silence", KP_WIPE5 " silencekey" KP_4WRONG, "1 1 1 1 ok",
	  "set167=0 keyclears=1 screen=home hides=SIL", 5, false },
	{ "K a wrong PIN short of the wipe leaves radio silence on", KP_WIPE5 " silencekey ok 7 4", "1 1 1 1 ok",
	  "set167=1 keyclears=0 screen=key-pin", 5, false },
#endif
#endif
#if CONFIG_ZONE_SHARE
	// A zone offer while locked (zone-share.md 5.6): Import asks for the PIN when the offer has a channel of a kind
	// (the simulator's zone has a trunked one), and the right PIN starts the import, whole. An offer of plain channels
	// asks nothing
	{ "K a zone offer with a trunked channel: Import asks for the PIN", "keypin:1234 zoneoffer:9991234 ctx", "1",
	  "screen=key-pin shows=Type_the_key_PIN kpopen=0", 1, false },
	{ "K the right PIN imports the whole zone", "keypin:1234 zoneoffer:9991234 ctx 1", "1 2 3 4 ok",
	  "screen=home shows=Imported_Club_net shows=trunked hides=key_PIN", 5, false },
	{ "K a wrong PIN there imports nothing", "keypin:1234 zoneoffer:9991234 ctx 1", "1 1 1 1 ok",
	  "screen=key-pin toast=Wrong_PIN hides=Imported", 5, false },
	{ "K Back from the PIN leaves the offer waiting", "keypin:1234 zoneoffer:9991234 ctx 1", "back",
	  "shows=Import shows=Zone_Club_net hides=Key_PIN kpopen=0", 1, false },
	{ "K Back, then Import asks again", "keypin:1234 zoneoffer:9991234 ctx 1 back", "1", "screen=key-pin", 1, false },
	{ "K a one-channel offer, a plain channel: no PIN asked", "keypin:1234 zoneoffer:9991234,c ctx", "1 ok",
	  "screen=home shows=Imported kpopen=0", 2, false },
	{ "K no PIN set: Import at once", "zoneoffer:9991234 ctx", "1", "screen=home shows=Imported_Club_net", 1, false },
	// What the import kept back for the PIN is on its banner, and an import with nothing else in it says why
	{ "O label: need the key PIN", "zonekept:2 zoneoffer:9991234 ctx", "1",
	  "shows=Imported_Club_net shows=2_need_the_key_PIN", 1, false },
	{ "O label: needs the key PIN", "zonekept:1 zoneoffer:9991234 ctx", "1", "shows=1_needs_the_key_PIN", 1, false },
	{ "O label: Type the key PIN first", "zonekeypin zoneoffer:9991234 ctx", "1",
	  "shows=Zone_not_imported shows=Type_the_key_PIN_first", 1, false },
#endif
	// Settings > Privacy > Key PIN: Off / On; a new PIN typed twice; Change, Turn off
	{ "K the Key PIN row says Off", "ok 7 4", KP_ROW, "focus=Key_PIN shows=Off", 3, false },
	{ "K the Key PIN row says On", KP_IN, KP_ROW, "focus=Key_PIN shows=On", 3, false },
	{ "K setting a PIN", "ok 7 4 " KP_ROW " ok", "1 2 3 4 ok 1 2 3 4 ok",
	  "keypin=1 kpopen=1 toast=Key_PIN_set screen=group focus=Key_PIN", 10, false },
	{ "K a PIN of 8 digits", "ok 7 4 " KP_ROW " ok", "1 2 3 4 5 6 7 8 ok 1 2 3 4 5 6 7 8 ok", "keypin=1", 18, false },
	{ "K PINs that differ aren't set", "ok 7 4 " KP_ROW " ok", "1 2 3 4 ok 5 6 7 8 ok",
	  "keypin=0 toast=Not_the_same screen=key-pin shows=New_PIN", 10, false },
	{ "K a set PIN is asked next time", "ok 7 4 " KP_ROW " ok 1 2 3 4 ok 1 2 3 4 ok long:back", "ok 7 4",
	  "screen=key-pin", 3, false },
	{ "K turning the PIN off", KP_IN " " KP_ROW " ok", "down long:ok", "keypin=0 toast=Key_PIN_off screen=group", 2, false },
	{ "K a press of OK doesn't turn the PIN off", KP_IN " " KP_ROW " ok", "down ok", "keypin=1 toast=Hold_OK screen=key-pin", 2, false },
	// A factory reset turns the PIN off and leaves the keys: the PIN first, also while unlocked, and it says so
	{ "K factory reset asks for the PIN", "keypin:1234 ok 7 up ok", "up up ok", "screen=key-pin kpopen=0", 3, false },
	{ "K factory reset asks for the PIN while unlocked", KP_IN " back up up up up ok", "up up ok", "screen=key-pin", 3, false },
	{ "K factory reset after the PIN says what goes", "keypin:1234 ok 7 up ok up up ok", "1 2 3 4 ok",
	  "screen=confirm shows=Reset_all_settings?", 5, false },
	{ "K factory reset: a wrong PIN doesn't open it", "keypin:1234 ok 7 up ok up up ok", "1 1 1 1 ok",
	  "screen=key-pin toast=Wrong_PIN", 5, false },
	{ "K changing the PIN", KP_IN " " KP_ROW " ok", "ok 5 6 7 8 9 ok 5 6 7 8 9 ok", "keypin=1 toast=Key_PIN_set", 13,
	  false },
	{ "K the changed PIN opens Privacy", KP_IN " " KP_ROW " ok ok 5 6 7 8 9 ok 5 6 7 8 9 ok long:back ok 7 4",
	  "5 6 7 8 9 ok", "screen=group kpopen=1", 6, false },
#if CONFIG_CHANNEL_EDIT && CONFIG_DMR_AES
	// The channel editor (key-pin.md 6): a channel of a kind talks in the clear once its tag is changed or goes, so
	// with a PIN set nothing of it is changed or saved before the PIN; nor is a key picked on a plain channel. The
	// right PIN comes back to the channel. A plain channel is edited and saved as ever
#define KP_AES	"keypin:1234 aeskeys chkind:3,aes ok 5 ok"
#define KP_ROW7	" down down down down down down down"
	{ "K an AES channel's row asks for the PIN", KP_AES, "ok", "screen=key-pin kpopen=0 writes=0", 1, false },
	{ "K the right PIN goes back to the AES channel", KP_AES " ok", "1 2 3 4 ok", "screen=channel kpopen=1", 5, false },
	{ "K an AES channel's Mode row asks for the PIN", KP_AES " down down", "ok", "screen=key-pin", 1, false },
	{ "K saving an AES channel asks for the PIN", KP_AES, "long:ok", "screen=key-pin writes=0", 1, false },
	{ "K an AES channel: Back leaves without the PIN", KP_AES, "back", "screen=channels kpopen=0", 1, false },
	{ "K a plain channel's AES key row asks for the PIN", "keypin:1234 aeskeys ok 5 ok" KP_ROW7, "ok",
	  "screen=key-pin writes=0", 1, false },
	{ "K with the PIN typed the AES key row steps", "keypin:1234 aeskeys ok 5 ok" KP_ROW7 " ok 1 2 3 4 ok", "ok",
	  "screen=channel focus=AES_key shows=3/0", 1, false },
	{ "K a plain channel is edited without the PIN", "keypin:1234 aeskeys ok 5 ok down down", "ok long:ok",
	  "screen=channel writes=1 toast=Saved_channel_3 kpopen=0", 2, true },
	{ "K no PIN set: an AES channel is edited at once", "aeskeys chkind:3,aes ok 5 ok down down", "ok",
	  "screen=channel focus=Mode", 1, false },
#if CONFIG_P25
	{ "K a P25 channel's row asks for the PIN", "keypin:1234 chkind:3,p25 ok 5 ok down down", "ok", "screen=key-pin", 1,
	  false },
#endif
#undef KP_AES
#undef KP_ROW7
#endif
#if CONFIG_DMR && CONFIG_DMR_PRIVACY
	// The quick menu's Privacy (key-pin.md 6): on is one key away; off, the weaker way, is Settings > Privacy's behind
	// the PIN, and Back on Home doesn't undo it
	{ "K no PIN set: Back on Home undoes privacy", "quick 6 back", "back", "privacy=0 toast=Changes_undone", 1, false },
	{ "K quick Privacy turns on without the PIN", "keypin:1234", "quick 6 back", "privacy=1 screen=home", 3, false },
	{ "K quick Privacy off goes to the PIN", "keypin:1234 quick 6 back", "quick 6", "privacy=1 screen=key-pin", 2, false },
	{ "K quick Privacy off: the PIN opens Privacy", "keypin:1234 quick 6 back quick 6", "1 2 3 4 ok",
	  "privacy=1 screen=group focus=Key_type kpopen=1", 5, false },
	{ "K Back on Home doesn't undo privacy", "keypin:1234 quick 6 back", "back", "privacy=1 screen=home", 1, false },
#endif
#if CONFIG_ZEROIZE
	{ "K the emergency wipe never waits for the PIN", "keypin:1234 wipecode:2468", "2 4 6 8 ctx ok", "screen=wipe wipes=1",
	  6, false },
	// Clear all keys left asking when the PIN locked again: OK asks for the PIN and clears nothing, Back still cancels
	{ "K Clear all keys asks again once locked", KP_IN " down down down down down down down down down ok wait:301000", "ok",
	  "screen=key-pin keyclears=0", 1, false },
	{ "K Clear all keys: Back cancels once locked", KP_IN " down down down down down down down down down ok wait:301000",
	  "back", "screen=group keyclears=0", 1, false },
	{ "K Clear all keys after the PIN again", KP_IN " down down down down down down down down down ok wait:301000 ok",
	  "1 2 3 4 ok long:ok", "screen=wipe keyclears=1", 6, false },
#endif
#undef KP_IN
#undef KP_ROW
#endif
