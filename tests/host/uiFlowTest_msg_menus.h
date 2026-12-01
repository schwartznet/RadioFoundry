// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Numbered message menus and New message flows. Included by uiFlowTest.c in place, inside the flows[] table;
// not a header of its own

	// A short menu's digits pick its rows: a message's actions (4 Delete, with or without Full message), the composer
	{ "7 a message's Delete by its number", "msg:9991234,Meet_at_the_north_lot wait:9000 ok 2 ok", "4",
	  "screen=messages toast=Message_deleted", 1, false },
	{ "7 a long message's Delete is 4 too", "msg:9991234," LONG_TEXT " wait:9000 ok 2 ok", "4",
	  "screen=messages toast=Message_deleted", 1, false },
	{ "6 a preset by its number", "", "5 6 3 ctx 3 2", "sent=1 txid=9991234 text=On_my_way", 6, false },
	// Messages > New message: whom to, then the composer; an empty inbox starts on it
	{ "7 an empty inbox offers New message", "", "ok 2", "screen=messages focus=New_message shows=No_messages_yet", 2,
	  false },
	{ "7 the newest message keeps the focus", "msg:9991234,Meet_at_the_north_lot wait:9000", "ok 2",
	  "focus=Q1ABC_Joe:_Meet shows=New_message", 2, false },
	{ "6 new message to a contact", "", "ok 2 ok 3 5 6 3 ok 1", "sent=1 txid=9991234 text=OK screen=home", 9, false },
	{ "6 new message to a typed ID", "", "ok 2 ok 3 9 9 9 7 7 7 7 ok 1", "sent=1 txid=9997777 text=OK", 13, false },
	{ "6 new message to the last caller", CALLER, "ok 2 ok 1 1", "sent=1 txid=9991234 text=OK", 5, false },
	{ "6 new message: Contact or ID lists the contacts", "ok 2 ok", "3", "screen=message-to shows=USA", 1,
	  false },
	{ "6 new message refused on an encrypted channel", "datadeny:none,data_encrypted", "ok 2 ok 3 5 6 3 ok",
	  "screen=message-to toast=Encrypted_channels_can't_send_text", 8, false },
	{ "7 deleting the last message focuses New message", "msg:9991234,Meet_at_the_north_lot wait:9000 ok 2 ok", "4",
	  "screen=messages focus=New_message", 1, false },
	{ "7 New message's hint has no reply", "msg:9991234,Meet_at_the_north_lot wait:9000 ok 2", "up",
	  "focus=New_message hides=reply", 1, false },
	{ "7 an empty inbox's hint has no reply", "", "ok 2", "focus=New_message hides=reply", 2, false },
	{ "7 a message's hint offers reply", "msg:9991234,Meet_at_the_north_lot wait:9000", "ok 2", "shows=#_reply", 2,
	  false },
	{ "6 new message: a long talk target keeps its number", "worst", "ok 2 ok", "shows=16776415", 3, false },
	{ "6 new message: no caller yet", "", "ok 2 ok 1", "screen=message-new toast=No_calls_heard_yet", 4, false },
	{ "6 new message: Back in the composer returns to Messages", "ok 2 ok 3 5 6 3 ok", "back",
	  "screen=messages focus=New_message", 1, false },
